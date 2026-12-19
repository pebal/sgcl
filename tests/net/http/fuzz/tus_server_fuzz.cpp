//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The resumable uploads' server (tus 1.0 and the IETF draft-14 at interop
// version 10, or 6) over a tree in memory, driven by a sequence of requests the
// input spells: creations of either protocol (a length or none), appends at
// the right offset or a wrong one with the input's bytes, HEADs, DELETEs,
// odd fields. A model keeps what each upload must hold. What must hold:
//   - never a crash; a response for every request;
//   - an append answered 204 (or a creation 201) moved the offset by the
//     bytes it sent, from the offset the model has; one at another offset
//     is 409 and changes nothing; offsets never go back;
//   - HEAD's Upload-Offset is the model's; a deleted upload is 404, and so
//     is an IETF one an append went past the known length of (draft-14
//     §8.2: refused, the upload deactivated);
//   - at the end each upload's file holds exactly the bytes acknowledged,
//     in order (the concatenation of the appends answered);
//   - at most max_uploads (8) complete uploads kept: past it the one that
//     completed first is given up (404, its file gone), as a deleted one.
// A DELETE between the two halves of one append's body is not spelled: a
// recorder serves one request to its end, so no request runs inside
// another (HttpUploads_Tests.DeleteDuringAnAppend covers it over a socket).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/tus_server_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/uploads.h>
#include <sgcl/io/virtual_fs.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    // the line of the failed check on stderr, then the trap
    void check_at(bool ok, int line) {
        if (!ok) {
            std::fprintf(stderr, "tus_server_fuzz: check at line %d failed\n", line);
            __builtin_trap();
        }
    }
#define check(x) check_at((x), __LINE__)

    struct Model {
        std::string location;
        std::string bytes;   // acknowledged
        bool ietf = false;
        bool deleted = false;
        bool complete = false;
        int64_t length = -1;
    };

    struct Reader {
        const uint8_t* p;
        size_t n;

        uint8_t byte() noexcept {
            if (!n) {
                return 0;
            }
            --n;
            return *p++;
        }

        std::string bytes(size_t k) {
            k = std::min(k, n);
            std::string s(reinterpret_cast<const char*>(p), k);
            p += k;
            n -= k;
            return s;
        }
    };

    struct Answer {
        int status;
        std::string offset;
        std::string location;
    };

    Answer send(const http::server& s, const char* method, const std::string& target, std::vector<std::pair<std::string, std::string>> fields,
                const std::string& body) {
        auto r = http::test_request(method, string(target), string(body));
        for (auto& f : fields) {
            r.headers().add(string(f.first), string(f.second));
        }
        http::response_recorder rec;
        rec.serve(s, r);
        return {rec.status(), std::string(rec.header("Upload-Offset").as_string_view()), std::string(rec.header("Location").as_string_view())};
    }

    int64_t count_of(const std::string& s) {
        if (s.empty() || s.size() > 18) {
            return -1;
        }
        int64_t n = 0;
        for (char c : s) {
            if (c < '0' || c > '9') {
                return -1;
            }
            n = n * 10 + (c - '0');
        }
        return n;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    auto store = io::memory_fs();
    http::uploads up(store, {.max_size = 4096, .max_uploads = 8});
    http::server s;
    s.route("/uploads/", up.serve());
    std::vector<Model> models;
    std::vector<size_t> completions;   // the models in the order they completed
    // a model whole: counted, the oldest complete one past the bound given up
    auto completed = [&](size_t i) {
        models[i].complete = true;
        completions.push_back(i);
        size_t kept = 0;
        for (size_t c : completions) {
            kept += !models[c].deleted;
        }
        for (size_t c : completions) {
            if (kept <= 8) {
                break;
            }
            if (!models[c].deleted) {
                models[c].deleted = true;
                --kept;
            }
        }
    };
    Reader in{data, size};
    const std::pair<std::string, std::string> tus{"Tus-Resumable", "1.0.0"};
    // draft-14's interop version or tusd's, the input's first byte choosing
    const std::pair<std::string, std::string> interop{"Upload-Draft-Interop-Version", (size && (data[0] & 1)) ? "6" : "10"};
    for (int step = 0; in.n && step < 200; ++step) {
        const uint8_t op = in.byte();
        const uint8_t arg = in.byte();
        Model* m = models.empty() ? nullptr : &models[arg % models.size()];
        switch (op % 7) {
            case 0:
            case 1: {   // a creation, perhaps with a first append
                const bool ietf = op % 7 == 1;
                const bool with_length = arg & 1;
                const int64_t length = with_length ? int64_t(in.byte()) * 17 : -1;
                const std::string first = (arg & 2) ? in.bytes(in.byte()) : std::string();
                std::vector<std::pair<std::string, std::string>> f;
                if (ietf) {
                    f = {interop, {"Upload-Complete", "?0"}};
                    if (with_length) {
                        f.push_back({"Upload-Length", std::to_string(length)});
                    }
                } else {
                    f = {tus};
                    f.push_back(with_length ? std::pair<std::string, std::string>{"Upload-Length", std::to_string(length)}
                                            : std::pair<std::string, std::string>{"Upload-Defer-Length", "1"});
                    if (!first.empty()) {
                        f.push_back({"Content-Type", "application/offset+octet-stream"});
                    }
                }
                auto a = send(s, "POST", "/uploads/", f, first);
                if (a.status != 201) {
                    break;
                }
                check(!a.location.empty());
                Model n;
                n.location = a.location;
                n.ietf = ietf;
                n.length = length;
                if (!a.offset.empty()) {
                    const int64_t got = count_of(a.offset);
                    check(got >= 0 && size_t(got) <= first.size());
                    n.bytes = first.substr(0, size_t(got));
                } else {
                    check(ietf || first.empty());
                }
                // tus: whole when the offset reaches the length; IETF: only by
                // Upload-Complete: ?1 (draft-14 §4.2), never sent at creation here
                const bool whole = !ietf && n.length >= 0 && int64_t(n.bytes.size()) == n.length;
                models.push_back(n);
                if (whole) {
                    completed(models.size() - 1);
                }
                break;
            }
            case 2:
            case 3: {   // an append
                if (!m) {
                    break;
                }
                const bool wrong = arg & 4;
                const bool last = arg & 8;
                const std::string chunk = in.bytes(in.byte());
                const int64_t at = int64_t(m->bytes.size()) + (wrong ? 1 + (arg >> 4) : 0);
                std::vector<std::pair<std::string, std::string>> f;
                if (m->ietf) {
                    f = {interop, {"Content-Type", "application/partial-upload"}, {"Upload-Offset", std::to_string(at)},
                         {"Upload-Complete", last ? "?1" : "?0"}};
                } else {
                    f = {tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", std::to_string(at)}};
                }
                auto a = send(s, "PATCH", m->location, f, chunk);
                if (m->deleted) {
                    check(a.status == 404);
                    break;
                }
                if (wrong) {
                    check(a.status == 409 || a.status == 400);
                    break;
                }
                if (m->ietf && m->length >= 0 && int64_t(m->bytes.size() + chunk.size()) > m->length && !m->complete) {
                    // past the known length: refused, the upload deactivated (draft-14 §8.2)
                    check(a.status == 400);
                    m->deleted = true;
                    break;
                }
                if (a.status == 204) {
                    const int64_t got = count_of(a.offset);
                    check(got == int64_t(m->bytes.size() + chunk.size()));
                    m->bytes += chunk;
                    if (!m->complete && ((m->ietf && last) || (!m->ietf && m->length >= 0 && got == m->length))) {
                        completed(size_t(m - models.data()));
                    }
                }
                break;
            }
            case 4: {   // HEAD
                if (!m) {
                    break;
                }
                auto a = send(s, "HEAD", m->location, {m->ietf ? interop : tus}, std::string());
                if (m->deleted) {
                    check(a.status == 404);
                } else {
                    check(a.status == 200 || a.status == 204);
                    check(count_of(a.offset) == int64_t(m->bytes.size()));
                }
                break;
            }
            case 5: {   // DELETE
                if (!m) {
                    break;
                }
                auto a = send(s, "DELETE", m->location, {m->ietf ? interop : tus}, std::string());
                check(a.status == (m->deleted ? 404 : 204));
                m->deleted = true;
                break;
            }
            case 6: {   // odd fields on the collection
                const std::string junk = in.bytes(arg % 64);
                (void)send(s, (arg & 1) ? "POST" : "OPTIONS", "/uploads/", {{"Tus-Resumable", junk}, {"Upload-Length", junk}, {"Upload-Draft-Interop-Version", junk}},
                           std::string());
                break;
            }
        }
    }
    for (auto& m : models) {
        const std::string id = m.location.substr(m.location.rfind('/') + 1);
        auto b = store.read_file(string(id));
        if (m.deleted) {
            check(!b);
        } else {
            check(b && std::string(reinterpret_cast<const char*>(b->data()), b->size()) == m.bytes);
        }
    }
    return 0;
}
