//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Resumable uploads: the tus 1.0 protocol's examples walked (its text on
// disk), the IETF draft at interop version 6 (as tusd answers it: tusd run
// as a program), offsets that do not match, checksums (the spec's sha1 of
// "hello world"), the bounds, admit_upload, expiry on the manual clock, a
// sync per acknowledged append, a server started again on the same store;
// the client against this server through cuts and 503s, and against tusd
// (both protocols); this server checked by curl as the tus spec writes it;
// a store dropped with an expiry pending is garbage at once.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <tests/net/helper_process.h>
#include <tests/net/hook_throw.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/uploads.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/async/timer.h>
#include <sgcl/io/virtual_fs.h>
// the library's own (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/request_state.h>
#include <src/net/http/uploads_state.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/detail/wire_state.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    struct Got {
        int status;
        std::string body;
        http::headers fields;
        vector<pair<int, http::headers>> informational;

        std::string operator[](const char* name) const {
            return text(fields.get(name));
        }
    };

    Got call(const http::server& s, const char* method, const std::string& target, std::initializer_list<std::pair<const char*, std::string>> fields,
             const std::string& body = std::string()) {
        auto r = http::test_request(method, sgcl::string(target), sgcl::string(body));
        for (auto& f : fields) {
            r.headers().add(f.first, sgcl::string(f.second));
        }
        http::response_recorder rec;
        rec.serve(s, r);
        return {rec.status(), text(rec.body()), rec.headers(), rec.informational()};
    }

    std::string read_all(const io::fs& t, const std::string& name) {
        auto b = t.read_file(sgcl::string(name));
        return b ? std::string(reinterpret_cast<const char*>(b->data()), b->size()) : std::string("<none>");
    }

    // What on_complete told, read by the test after its request. The
    // library runs on_complete on a worker before the answer leaves (the
    // page's order, uploads.cpp: end_append before the answer's fields), so
    // a read after the answer came is ordered; but where the answer reaches
    // the test through another process (curl, then std::system's return) the
    // thread sanitizer sees no order between the worker's write and the
    // test's read and reports a race (the stage close, seed 64452): the
    // record goes through a lock, for every test of the file alike
    class Completed {
    public:
        void add(std::string id, std::string name, uint64_t size) {
            std::lock_guard g(_lock);
            _id = std::move(id);
            _name = std::move(name);
            _size = size;
            ++_count;
        }

        void reset() {
            std::lock_guard g(_lock);
            _id.clear();
            _name.clear();
            _size = 0;
            _count = 0;
        }

        int count() const {
            std::lock_guard g(_lock);
            return _count;
        }

        uint64_t size() const {
            std::lock_guard g(_lock);
            return _size;
        }

        std::string id() const {
            std::lock_guard g(_lock);
            return _id;
        }

        std::string name() const {
            std::lock_guard g(_lock);
            return _name;
        }

    private:
        mutable std::mutex _lock;
        std::string _id, _name;
        uint64_t _size = 0;
        int _count = 0;
    };

    http::server served(const http::uploads& up) {
        http::server s;
        s.route("/uploads/", up.serve());
        return s;
    }

    http::upload_options recording(Completed& done, http::upload_options o = {}) {
        o.on_complete = [&done](const sgcl::string& id, const sgcl::string& name, uint64_t size) {
            done.add(text(id), text(name), size);
        };
        return o;
    }

    std::string id_of(const std::string& location) {
        return location.substr(location.rfind('/') + 1);
    }

    const std::pair<const char*, std::string> Tus{"Tus-Resumable", "1.0.0"};
    const std::pair<const char*, std::string> Interop{"Upload-Draft-Interop-Version", "10"};   // draft-14's
    const std::pair<const char*, std::string> Interop6{"Upload-Draft-Interop-Version", "6"};   // tusd's
}

TEST(HttpUploadsTus_Tests, TheSpecsWalk) {
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done));
    auto s = served(up);
    // OPTIONS: the configuration, no Tus-Resumable needed
    auto o = call(s, "OPTIONS", "/uploads/", {});
    EXPECT_EQ(o.status, 204);
    EXPECT_EQ(o["Tus-Version"], "1.0.0");
    EXPECT_NE(o["Tus-Extension"].find("creation"), std::string::npos);
    EXPECT_NE(o["Tus-Extension"].find("termination"), std::string::npos);
    EXPECT_EQ(o["Tus-Checksum-Algorithm"], "sha1,sha256");
    EXPECT_EQ(o["Tus-Max-Size"], std::to_string(uint64_t(16) << 30));
    // creation of 100 bytes with metadata
    auto c = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "100"}, {"Upload-Metadata", "filename d29ybGRfZG9taW5hdGlvbl9wbGFuLnBkZg==,is_confidential"}});
    ASSERT_EQ(c.status, 201);
    EXPECT_EQ(c["Tus-Resumable"], "1.0.0");
    EXPECT_FALSE(c["Upload-Expires"].empty());
    const std::string loc = c["Location"];
    ASSERT_TRUE(loc.starts_with("/uploads/"));
    EXPECT_EQ(up.unfinished(), 1u);
    // HEAD: offset 0, the length, the metadata, no-store
    auto h = call(s, "HEAD", loc, {Tus});
    EXPECT_EQ(h.status, 200);
    EXPECT_EQ(h["Upload-Offset"], "0");
    EXPECT_EQ(h["Upload-Length"], "100");
    EXPECT_EQ(h["Upload-Metadata"], "filename d29ybGRfZG9taW5hdGlvbl9wbGFuLnBkZg==,is_confidential");
    EXPECT_EQ(h["Cache-Control"], "no-store");
    // 70 bytes, then the remaining 30, as the spec's example
    const std::string data = std::string(70, 'a') + std::string(30, 'b');
    auto p1 = call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, data.substr(0, 70));
    EXPECT_EQ(p1.status, 204);
    EXPECT_EQ(p1["Upload-Offset"], "70");
    EXPECT_EQ(call(s, "HEAD", loc, {Tus})["Upload-Offset"], "70");
    // an offset that is not the upload's: 409, nothing written
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "60"}}, "zz").status, 409);
    // the wrong type: 415
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "text/plain"}, {"Upload-Offset", "70"}}, "zz").status, 415);
    // past the length: 413, nothing kept
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "70"}}, std::string(31, 'c')).status, 413);
    EXPECT_EQ(call(s, "HEAD", loc, {Tus})["Upload-Offset"], "70");
    auto p2 = call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "70"}}, data.substr(70));
    EXPECT_EQ(p2.status, 204);
    EXPECT_EQ(p2["Upload-Offset"], "100");
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(done.size(), 100u);
    EXPECT_EQ(done.id(), id_of(loc));
    EXPECT_EQ(read_all(store, done.name()), data);
    EXPECT_EQ(up.unfinished(), 0u);
    // termination
    EXPECT_EQ(call(s, "DELETE", loc, {Tus}).status, 204);
    EXPECT_EQ(call(s, "HEAD", loc, {Tus}).status, 404);
    EXPECT_FALSE(store.exists(sgcl::string(id_of(loc))));
    // no Tus-Resumable, or another version: 412 with Tus-Version
    auto v = call(s, "POST", "/uploads/", {{"Upload-Length", "1"}});
    EXPECT_EQ(v.status, 412);
    EXPECT_EQ(v["Tus-Version"], "1.0.0");
    EXPECT_EQ(call(s, "POST", "/uploads/", {{"Tus-Resumable", "0.2.2"}, {"Upload-Length", "1"}}).status, 412);
    // names that are no upload's
    EXPECT_EQ(call(s, "HEAD", "/uploads/../x", {Tus}).status, 404);
    EXPECT_EQ(call(s, "HEAD", "/uploads/0123456789abcdef0123456789abcdeg", {Tus}).status, 404);
}

TEST(HttpUploadsTus_Tests, CreationWithUploadDeferAndChecksums) {
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done));
    auto s = served(up);
    // creation with upload: "hello" of 100
    auto c = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "100"}, {"Content-Type", "application/offset+octet-stream"}}, "hello");
    EXPECT_EQ(c.status, 201);
    EXPECT_EQ(c["Upload-Offset"], "5");
    // a deferred length, set by a later PATCH once
    auto d = call(s, "POST", "/uploads/", {Tus, {"Upload-Defer-Length", "1"}});
    ASSERT_EQ(d.status, 201);
    EXPECT_EQ(call(s, "HEAD", d["Location"], {Tus})["Upload-Defer-Length"], "1");
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Defer-Length", "2"}}).status, 400);
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus}).status, 400);
    // the spec's checksum: sha1 of "hello world"
    auto u = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "11"}});
    const std::string loc = u["Location"];
    const auto ct = std::pair<const char*, std::string>{"Content-Type", "application/offset+octet-stream"};
    auto wrong = call(s, "PATCH", loc, {Tus, ct, {"Upload-Offset", "0"}, {"Upload-Checksum", "sha1 Kq5sNclPz7QV2+lfQIuc6R7oRu1="}}, "hello world");
    EXPECT_EQ(wrong.status, 460);
    EXPECT_EQ(call(s, "HEAD", loc, {Tus})["Upload-Offset"], "0");   // discarded
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, ct, {"Upload-Offset", "0"}, {"Upload-Checksum", "md5 XrY7u+Ae7tCTyyK7j1rNww=="}}, "hello world").status, 400);
    auto right = call(s, "PATCH", loc, {Tus, ct, {"Upload-Offset", "0"}, {"Upload-Checksum", "sha1 Kq5sNclPz7QV2+lfQIuc6R7oRu0="}}, "hello world");
    EXPECT_EQ(right.status, 204);
    EXPECT_EQ(right["Upload-Offset"], "11");
    EXPECT_EQ(read_all(store, id_of(loc)), "hello world");
    // sha256 (python3 -c 'import hashlib,base64;print(base64.b64encode(hashlib.sha256(b"abc").digest()).decode())')
    auto v = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "3"}});
    EXPECT_EQ(call(s, "PATCH", v["Location"], {Tus, ct, {"Upload-Offset", "0"}, {"Upload-Checksum", "sha256 ungWv48Bz+pBQUDeXa4iI7ADYaOWF3qctBD/YfIAFa0="}}, "abc")
                  .status,
              204);
    // an empty upload is whole at its creation
    done.reset();
    auto e = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "0"}});
    EXPECT_EQ(e.status, 201);
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(done.size(), 0u);
}

TEST(HttpUploadsIetf_Tests, TheDraftsWalk) {
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done, {.max_size = 1000}));
    auto s = served(up);
    // creation with the first 5 bytes: 104 first, then 201
    auto c = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}, {"Upload-Length", "11"}}, "hello");
    ASSERT_EQ(c.status, 201);
    ASSERT_EQ(c.informational.size(), 1u);
    EXPECT_EQ(c.informational[0].first, 104);
    const std::string loc = c["Location"];
    EXPECT_EQ(text(c.informational[0].second.get("Location")), loc);
    // max-age: the upload's seconds left, a second less as one passes. The
    // 104 goes before any byte came: an empty upload's expire_empty (600 s,
    // DESIGN 1002); the 201, after the 5 bytes, the whole expire (86400 s)
    const std::string lim = text(c.informational[0].second.get("Upload-Limit"));
    EXPECT_TRUE(lim == "max-size=1000, max-age=600" || lim == "max-size=1000, max-age=599") << lim;
    EXPECT_TRUE(c["Upload-Limit"] == "max-size=1000, max-age=86400" || c["Upload-Limit"] == "max-size=1000, max-age=86399") << c["Upload-Limit"];
    EXPECT_EQ(text(c.informational[0].second.get("Upload-Draft-Interop-Version")), "10");
    EXPECT_EQ(c["Upload-Offset"], "5");
    EXPECT_EQ(c["Upload-Complete"], "?0");
    // the offset
    auto h = call(s, "HEAD", loc, {Interop});
    EXPECT_EQ(h.status, 204);
    EXPECT_EQ(h["Upload-Offset"], "5");
    EXPECT_EQ(h["Upload-Complete"], "?0");
    EXPECT_EQ(h["Upload-Length"], "11");
    EXPECT_EQ(h["Cache-Control"], "no-store");
    // a mismatched offset: 409 with the problem of the draft
    const auto part = std::pair<const char*, std::string>{"Content-Type", "application/partial-upload"};
    auto bad = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "3"}, {"Upload-Complete", "?1"}}, " world");
    EXPECT_EQ(bad.status, 409);
    EXPECT_EQ(bad["Upload-Offset"], "5");      // §8.2: the correct offset
    EXPECT_EQ(bad["Upload-Complete"], "?0");
    auto pb = http::problem::parse(sgcl::string(bad.body));
    ASSERT_TRUE(pb);
    EXPECT_EQ(pb->type, "https://iana.org/assignments/http-problem-types#mismatching-upload-offset");
    EXPECT_EQ(pb->extensions["expected-offset"].as_int(0), 5);
    EXPECT_EQ(pb->extensions["provided-offset"].as_int(0), 3);
    EXPECT_EQ(call(s, "PATCH", loc, {Interop, {"Upload-Offset", "5"}, {"Upload-Complete", "?1"}}, " world").status, 415);
    EXPECT_EQ(call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "5"}}, " world").status, 400);
    // complete before the length: 400, nothing of it kept (the fuzz's
    // regression: the bytes were appended and the offset moved before)
    auto shorter = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "5"}, {"Upload-Complete", "?1"}}, " wor");
    EXPECT_EQ(shorter.status, 400);
    EXPECT_EQ(call(s, "HEAD", loc, {Interop})["Upload-Offset"], "5");
    EXPECT_EQ(read_all(store, id_of(loc)), "hello");
    // the rest, complete
    auto last = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "5"}, {"Upload-Complete", "?1"}}, " world");
    EXPECT_EQ(last.status, 204);
    EXPECT_EQ(last["Upload-Offset"], "11");
    EXPECT_EQ(last["Upload-Complete"], "?1");
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(read_all(store, done.name()), "hello world");
    // appending to a complete upload: 400, Upload-Complete: ?0 (§4.2.1)
    auto again = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "11"}, {"Upload-Complete", "?1"}}, "x");
    EXPECT_EQ(again.status, 400);
    EXPECT_EQ(again["Upload-Complete"], "?0");
    // the completing append again, empty (its answer lost): the final answer replayed (§8.2)
    auto replay = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "11"}, {"Upload-Complete", "?1"}}, "");
    EXPECT_EQ(replay.status, 204);
    EXPECT_EQ(replay["Upload-Complete"], "?1");
    // an upload whole in one request
    done.reset();
    auto one = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?1"}}, "all");
    EXPECT_EQ(one.status, 201);
    EXPECT_EQ(one["Upload-Complete"], "?1");
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(done.size(), 3u);
    // past max-size, another interop version, no Upload-Complete
    EXPECT_EQ(call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}, {"Upload-Length", "1001"}}).status, 413);
    EXPECT_EQ(call(s, "POST", "/uploads/", {{"Upload-Draft-Interop-Version", "5"}, {"Upload-Complete", "?0"}}).status, 400);
    EXPECT_EQ(call(s, "POST", "/uploads/", {{"Upload-Draft-Interop-Version", "5"}, {"Upload-Complete", "?0"}}).informational.size(), 0u);   // no 104 to another version
    EXPECT_EQ(call(s, "POST", "/uploads/", {Interop}).status, 400);
    // cancel
    auto x = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}});
    EXPECT_EQ(call(s, "DELETE", x["Location"], {Interop}).status, 204);
    EXPECT_EQ(call(s, "HEAD", x["Location"], {Interop}).status, 404);
}

TEST(HttpUploads_Tests, BoundsAndAdmission) {
    auto store = io::memory_fs();
    http::uploads up(store, {.max_size = 100,
                             .max_uploads = 3,
                             .admit_upload = [](const http::request& r, uint64_t size) {
                                 if (r.header("X-User") == "mallory") {
                                     return decision<void>::deny(sgcl::string("no"), 403);
                                 }
                                 return size > 50 ? decision<void>::deny(sgcl::string("over quota"), 413) : decision<void>::allow();
                             }});
    auto s = served(up);
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "101"}}).status, 413);
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "60"}}).status, 413);
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}, {"X-User", "mallory"}}).status, 403);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}}).status, 201);
    }
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}}).status, 503);
    EXPECT_EQ(call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}}).status, 503);
    EXPECT_EQ(up.unfinished(), 3u);
    // metadata past 4 KiB
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "1"}, {"Upload-Metadata", "k " + std::string(5000, 'a')}}).status, 400);
    // a deferred upload's appends bounded by max_size
    http::uploads up2(store, {.max_size = 8});
    auto s2 = served(up2);
    auto d = call(s2, "POST", "/uploads/", {Tus, {"Upload-Defer-Length", "1"}});
    EXPECT_EQ(call(s2, "PATCH", d["Location"], {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "123456789").status, 413);
}

// An empty storage is a mistake of the program, refused where it is made
// (RULES 4, DESIGN 781): on 63320a20d the constructor took it and every
// request met the empty fs afterwards
TEST(HttpUploads_Tests, AnEmptyStorageThrowsInvalidArgument) {
    try {
        http::uploads up(io::fs{}, {.max_size = 100});
        ADD_FAILURE() << "an empty fs was taken";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::http::uploads: an empty fs");
    }
    EXPECT_THROW((void)http::uploads(io::fs{}), std::invalid_argument);
}

TEST(HttpUploads_Tests, ExpiryOnTheManualClock) {
    async::manual_clock clock;
    clock.install();
    auto store = io::memory_fs();
    http::uploads up(store, {.expire = std::chrono::minutes(10)});
    auto s = served(up);
    auto c = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}});
    const std::string loc = c["Location"];
    EXPECT_TRUE(store.exists(sgcl::string(id_of(loc))));
    clock.advance(9min);
    // an append moves the expiry
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "12345").status, 204);
    clock.advance(9min);
    EXPECT_EQ(call(s, "HEAD", loc, {Tus}).status, 200);
    clock.advance(2min);
    EXPECT_EQ(call(s, "HEAD", loc, {Tus}).status, 404);
    EXPECT_FALSE(store.exists(sgcl::string(id_of(loc))));
    EXPECT_FALSE(store.exists(sgcl::string(id_of(loc) + ".info")));
    EXPECT_EQ(up.unfinished(), 0u);
}

// A store let go of with an expiry pending is garbage at the next
// collection, as its page says (the expiry's task ends when the collector
// frees the state after the last copy has gone), not at the expiry: the
// sweeper waits on the delay queue holding the state by a weak pointer
// alone. A sweeper that kept its run in its own frame (a build without
// optimization keeps every local of a coroutine there after its scope
// ends: the store's lock guard, the table's iterator, words into the
// state) held the state from its first run until the last pending expiry
// came (DESIGN 938)
TEST(HttpUploads_Tests, AStoreDroppedWithAnExpiryPendingIsGarbageAtOnce) {
    // the library's records, by name: they are defined in its .cpp
    auto live = [](std::string_view mangled) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (!s.buffers && std::string_view(s.type->name()) == mangled) {
                n += s.live_objects;
            }
        }
        return n;
    };
    const std::string_view State = "N4sgcl2v13net4http6detail12UploadsStateE";
    const std::string_view Record = "N4sgcl2v13net4http6detail6UploadE";
    async::manual_clock clock;
    clock.install();
    auto store = io::memory_fs();
    collector::force_collect(true);
    const size_t states = live(State), records = live(Record);
    std::string second;
    // the store made, used and dropped in a frame of its own, so that this
    // one keeps no word of it (RULES 7, counting objects)
    off_frame([&] {
        http::uploads up(store, {.expire = std::chrono::minutes(10)});
        auto s = served(up);
        // the first upload expires: the sweeper has run once (a frame that
        // keeps what a run touched keeps it from then on)
        const std::string first = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        clock.advance(11min);
        EXPECT_TRUE(test_wait::eventually([&] { return call(s, "HEAD", first, {Tus}).status == 404; }));   // 30 s a net, not a measure
        // the second's expiry pending when the store goes
        second = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        EXPECT_EQ(call(s, "HEAD", second, {Tus}).status, 200);
        // a copy holds the store: a collection keeps it
        collector::force_collect(true);
        EXPECT_EQ(live(State), states + 1);
        EXPECT_EQ(live(Record), records + 1);
    });
    // gone at the next collection, its expiry still pending (the clock
    // stands), looked for in real time up to the hang net (30 s), not a
    // measure: the first collection finds it unreachable; its destructor
    // closes the queue, and the sweeper ends
    const bool gone = test_wait::eventually([&] {
        collector::force_collect(true);
        return live(State) == states && live(Record) == records;
    });
    EXPECT_TRUE(gone) << live(State) - states << " store state(s) and " << live(Record) - records
                      << " upload record(s) alive after the store was dropped";
    // the pending expiry's time: nothing of the store comes back to life,
    // and no timer of the manual clock is left behind
    clock.advance(11min);
    collector::force_collect(true);
    EXPECT_EQ(live(State), states);
    EXPECT_EQ(live(Record), records);
    EXPECT_TRUE(store.exists(sgcl::string(id_of(second))));   // the store let go of, nobody removes the upload's files
}

TEST(HttpUploads_Tests, SyncedBeforeAcknowledgedAndAServerStartedAgain) {
    auto store = io::memory_fs();
    std::string loc;
    {
        http::uploads up(store);
        auto s = served(up);
        loc = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        const uint64_t before = http::detail::upload_syncs.load();
        for (int i = 0; i < 3; ++i) {
            auto p = call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", std::to_string(i * 2)}}, "ab");
            EXPECT_EQ(p.status, 204);
        }
        EXPECT_EQ(http::detail::upload_syncs.load() - before, 3u);   // one sync per acknowledged append
    }
    // another server on the store: the upload found, its offset the file's
    Completed done;
    http::uploads again(store, recording(done));
    auto s = served(again);
    auto h = call(s, "HEAD", loc, {Tus});
    EXPECT_EQ(h.status, 200);
    EXPECT_EQ(h["Upload-Offset"], "6");
    EXPECT_EQ(h["Upload-Length"], "10");
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "6"}}, "cdef").status, 204);
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(read_all(store, done.name()), "ababab" "cdef");
}

TEST(HttpUploadsIetf_Tests, Draft14Rules) {
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done, {.max_size = 1000}));
    auto s = served(up);
    const auto part = std::pair<const char*, std::string>{"Content-Type", "application/partial-upload"};
    // a creation answered 201 with Upload-Complete: ?0 and the limits (§6.2)
    auto c = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}, {"Upload-Length", "10"}}, "ab");
    ASSERT_EQ(c.status, 201);
    EXPECT_EQ(c["Upload-Complete"], "?0");
    EXPECT_TRUE(c["Upload-Limit"] == "max-size=1000, max-age=86400" || c["Upload-Limit"] == "max-size=1000, max-age=86399") << c["Upload-Limit"];
    const std::string loc = c["Location"];
    // offset retrieval by GET too (§7.2), no content
    auto g = call(s, "GET", loc, {Interop});
    EXPECT_EQ(g.status, 204);
    EXPECT_EQ(g["Upload-Offset"], "2");
    EXPECT_EQ(g["Upload-Length"], "10");
    EXPECT_EQ(g.body, "");
    // structured fields with parameters (RFC 9651 Items): the bare item read
    auto p = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "2;x=1"}, {"Upload-Complete", "?0;y"}}, "cd");
    EXPECT_EQ(p.status, 204);
    EXPECT_EQ(p["Upload-Offset"], "4");
    EXPECT_EQ(p["Upload-Complete"], "?0");
    // an sf-integer has at most 15 digits: more is no offset (400)
    EXPECT_EQ(call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "0000000000000004"}, {"Upload-Complete", "?0"}}, "e").status, 400);
    // Upload-Length on an append must stay the length (§4.3)
    auto changed = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "4"}, {"Upload-Complete", "?0"}, {"Upload-Length", "11"}}, "e");
    EXPECT_EQ(changed.status, 400);
    EXPECT_EQ(changed["Upload-Complete"], "?0");
    // past the length: refused and the upload deactivated (§8.2)
    auto past = call(s, "PATCH", loc, {Interop, part, {"Upload-Offset", "4"}, {"Upload-Complete", "?0"}}, "efghijk");
    EXPECT_EQ(past.status, 400);
    EXPECT_EQ(call(s, "HEAD", loc, {Interop}).status, 404);
    // a completing append past a known length: refused and deactivated too
    // (tus_server fuzz: it was answered as an inconsistent length, kept)
    auto two = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}, {"Upload-Length", "2"}});
    EXPECT_EQ(call(s, "PATCH", two["Location"], {Interop, part, {"Upload-Offset", "0"}, {"Upload-Complete", "?1"}}, "abc").status, 400);
    EXPECT_EQ(call(s, "HEAD", two["Location"], {Interop}).status, 404);
    // an Upload-Length that is no sf-integer is ignored (§4.3.1), not an error
    auto ignored = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}, {"Upload-Length", "ten"}});
    EXPECT_EQ(ignored.status, 201);
    EXPECT_EQ(call(s, "HEAD", ignored["Location"], {Interop})["Upload-Length"], "");
    // the length recorded by a later append's Upload-Length
    auto later = call(s, "PATCH", ignored["Location"], {Interop, part, {"Upload-Offset", "0"}, {"Upload-Complete", "?0"}, {"Upload-Length", "3"}}, "ab");
    EXPECT_EQ(later.status, 204);
    EXPECT_EQ(call(s, "HEAD", ignored["Location"], {Interop})["Upload-Length"], "3");
    // a creation by PUT or PATCH of the collection (§6.1: any method with content)
    EXPECT_EQ(call(s, "PUT", "/uploads/", {Interop, {"Upload-Complete", "?1"}}, "put").status, 201);
    EXPECT_EQ(call(s, "PATCH", "/uploads/", {Interop, {"Upload-Complete", "?0"}}, "pat").status, 201);
    // OPTIONS: the limits announce resumable uploads (§5.2)
    auto o = call(s, "OPTIONS", "/uploads/", {Interop});
    EXPECT_EQ(o.status, 204);
    EXPECT_EQ(o["Upload-Limit"], "max-size=1000, max-age=86400");
    EXPECT_EQ(call(s, "OPTIONS", "/uploads/", {})["Upload-Limit"], "max-size=1000, max-age=86400");   // the tus OPTIONS too
    // a limit violation carries the limits (§5.4)
    auto big = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}, {"Upload-Length", "1001"}});
    EXPECT_EQ(big.status, 413);
    EXPECT_EQ(big["Upload-Limit"], "max-size=1000, max-age=86400");
    EXPECT_EQ(big["Upload-Complete"], "?0");
}

TEST(HttpUploadsIetf_Tests, Interop6IsTusdsAndTheSame) {
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done));
    auto s = served(up);
    auto c = call(s, "POST", "/uploads/", {Interop6, {"Upload-Complete", "?0"}}, "hel");
    ASSERT_EQ(c.status, 201);
    ASSERT_EQ(c.informational.size(), 1u);
    EXPECT_EQ(text(c.informational[0].second.get("Upload-Draft-Interop-Version")), "6");
    EXPECT_EQ(c["Upload-Draft-Interop-Version"], "6");
    auto p = call(s, "PATCH", c["Location"], {Interop6, {"Content-Type", "application/partial-upload"}, {"Upload-Offset", "3"}, {"Upload-Complete", "?1"}}, "lo");
    EXPECT_EQ(p.status, 204);
    EXPECT_EQ(p["Upload-Complete"], "?1");
    EXPECT_EQ(read_all(store, done.name()), "hello");
}

TEST(HttpUploadsIetf_Tests, ACutAppendIsNoSuccess) {
    // a chunked body of 200 000 bytes whose reads fail past 100 000 (the
    // limit counts what was read: the read that passes it fails): what
    // came is kept, the answer is no 2xx (a 2xx says the whole content was
    // taken: §4.1.1) and carries the offset to resume from
    auto store = io::memory_fs();
    http::uploads up(store);
    auto s = served(up);
    std::string data;
    for (int i = 0; data.size() < 200000; ++i) {
        data += std::to_string(i) + ",";
    }
    data.resize(200000);
    auto c = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?0"}});
    auto r = http::test_request("PATCH", sgcl::string(c["Location"]));
    for (auto& f : std::initializer_list<std::pair<const char*, std::string>>{Interop, {"Content-Type", "application/partial-upload"},
                                                                              {"Upload-Offset", "0"}, {"Upload-Complete", "?1"},
                                                                              {"Transfer-Encoding", "chunked"}}) {
        r.headers().add(f.first, sgcl::string(f.second));
    }
    std::string wire_bytes;
    for (size_t at = 0; at < data.size(); at += 50000) {
        char head[16];
        std::snprintf(head, sizeof head, "%zx\r\n", std::min<size_t>(50000, data.size() - at));
        wire_bytes += head + data.substr(at, 50000) + "\r\n";
    }
    wire_bytes += "0\r\n\r\n";
    tracked_ptr wire = make_tracked<http::detail::Wire>(net::connection());
    wire->preload(wire_bytes);
    auto& ri = *http::detail::RequestAccess::impl(r);
    ri.body = make_tracked<http::detail::Body>(wire, http::detail::BodyFraming{http::detail::Framing::chunked, 0}, 100000, false);
    http::response_recorder rec;
    rec.serve(s, r);
    EXPECT_GE(rec.status(), 400);
    EXPECT_EQ(rec.header("Upload-Complete"), "?0");
    const std::string kept = read_all(store, id_of(c["Location"]));
    EXPECT_GT(kept.size(), 0u);
    EXPECT_LE(kept.size(), 100000u);
    EXPECT_EQ(text(rec.header("Upload-Offset")), std::to_string(kept.size()));
    EXPECT_EQ(kept, data.substr(0, kept.size()));
}

TEST(HttpUploads_Tests, SyncOffAcknowledgesUnsynced) {
    auto store = io::memory_fs();
    http::uploads up(store, {.sync = false});
    auto s = served(up);
    auto loc = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "4"}})["Location"];
    const uint64_t before = http::detail::upload_syncs.load();
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "abcd").status, 204);
    EXPECT_EQ(http::detail::upload_syncs.load(), before);   // nothing synced
    EXPECT_EQ(read_all(store, id_of(loc)), "abcd");
}

namespace {
    // A server whose PATCHes are cut: the n-th one's body read no further
    // than `at` bytes (its connection then closed), the m-th answered 503
    struct Cutting {
        std::atomic<int> patches{0};
        int cut_at_patch = 2;
        uint64_t cut_bytes = 3000;
        int busy_patch = 4;
    };

    http::server cutting(const http::uploads& up, Cutting& c) {
        http::server s;
        s.use([&c](http::request& r, http::response_writer& w) {
            if (r.method() == "PATCH") {
                const int n = ++c.patches;
                if (n == c.busy_patch) {
                    w.error(503);
                    return false;
                }
                if (n == c.cut_at_patch) {
                    http::detail::RequestAccess::impl(r)->body->lower_limit(c.cut_bytes);
                }
            }
            return true;
        });
        s.route("/uploads/", up.serve());
        return s;
    }

    io::reader bytes_reader(const std::string& data) {
        return io::reader(make_tracked<io::buffer>(sgcl::string(data)));
    }
}

TEST(HttpUploadClient_Tests, ResumesFromTheServersOffset) {
    std::string data;
    for (int i = 0; data.size() < 50000; ++i) {
        data += std::to_string(i * 7919) + ",";
    }
    for (bool tus : {false, true}) {
        auto store = io::memory_fs();
        Completed done;
        http::uploads up(store, recording(done));
        Cutting cut;
        http::test_server ts(cutting(up, cut));
        auto c = ts.client();
        http::upload_client_options o;
        o.chunk = 16384;
        o.prefer_tus = tus;
        o.retry.initial = std::chrono::milliseconds(1);
        auto url = http::upload(c, ts.url() + "/uploads/", bytes_reader(data), data.size(), o);
        ASSERT_TRUE(url) << url.error().message().as_string_view();
        EXPECT_EQ(done.count(), 1) << tus;
        EXPECT_EQ(read_all(store, done.name()), data) << tus;
        EXPECT_GE(cut.patches.load(), 6) << tus;   // 4 chunks, a cut one sent again, a 503 sent again
    }
}

TEST(HttpUploadClient_Tests, EmptyAndShortReaders) {
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done));
    http::test_server ts(served(up));
    auto c = ts.client();
    for (bool tus : {false, true}) {
        done.reset();
        auto url = http::upload(c, ts.url() + "/uploads/", bytes_reader(""), 0, {.prefer_tus = tus});
        ASSERT_TRUE(url);
        EXPECT_EQ(done.count(), 1);
        EXPECT_EQ(done.size(), 0u);
        auto shorter = http::upload(c, ts.url() + "/uploads/", bytes_reader("abc"), 10, {.prefer_tus = tus});
        EXPECT_FALSE(shorter);
    }
    // a server that is none: the creation's error
    http::server none;
    none.route("/", [](http::request, http::response_writer w) { w.error(404); });
    http::test_server ns(none);
    EXPECT_FALSE(http::upload(ns.client(), ns.url() + "/uploads/", bytes_reader("abc"), 3));
}

namespace {
    // the oracle's place, as the tree's other oracles (tests/compress/common.h)
    std::string tusd_path() {
        const char* home = std::getenv("HOME");
        return home ? std::string(home) + "/Programming/oracles/bin/tusd" : std::string();
    }

    int free_port() {
        auto l = net::tcp::listen("127.0.0.1:0");
        const int p = l ? l->local_endpoint().port() : 0;
        if (l) {
            (void)l->close();
        }
        return p;
    }
}

TEST(HttpUploadClient_Tests, AgainstTusd) {
    const std::string Tusd = tusd_path();
    if (Tusd.empty() || !std::filesystem::exists(Tusd)) {
        GTEST_SKIP() << "tusd (the tus reference server) is this test's oracle, not found at $HOME/Programming/oracles/bin/tusd";
    }
    sgcl_test::TempDir dir("sgcl-tusd");
    const int port = free_port();
    test_helpers::helper_process tusd(Tusd + " -host 127.0.0.1 -port " + std::to_string(port) + " -upload-dir '" + dir.str() +
                                   "' -enable-experimental-protocol 2>&1",
                                  test_helpers::ServeCap);
    ASSERT_TRUE(tusd);
    std::string line;
    while (tusd.read_line(line) && line.find("You can now upload") == std::string::npos) {
    }
    std::string data;
    for (int i = 0; data.size() < 100000; ++i) {
        data += std::to_string(i * 104729) + ";";
    }
    http::client c;
    for (bool tus : {false, true}) {
        http::upload_client_options o;
        o.chunk = 30000;
        o.prefer_tus = tus;
        auto url = http::upload(c, sgcl::string("http://127.0.0.1:" + std::to_string(port) + "/files/"), bytes_reader(data), data.size(), o);
        ASSERT_TRUE(url) << url.error().message().as_string_view() << " tus " << tus;
        // tusd keeps the upload as a file of its id
        std::ifstream in(dir / id_of(text(*url)), std::ios::binary);
        std::stringstream b;
        b << in.rdbuf();
        EXPECT_EQ(b.str(), data) << tus;
    }
}

TEST(HttpUploadsTus_Tests, CurlAsTheSpecWritesIt) {
    if (!std::filesystem::exists("/usr/bin/curl")) {
        GTEST_SKIP() << "curl is this test's client";
    }
    auto store = io::memory_fs();
    Completed done;
    http::uploads up(store, recording(done));
    http::test_server ts(served(up));
    sgcl_test::TempDir dir("sgcl-curl");
    const std::string base = text(ts.url());
    const std::string head = (dir / "head.txt").string();
    // the spec's creation, then its PATCH of the 11 bytes with the checksum
    // each curl under the query's cap (tests/net/capped_starts.h)
    ASSERT_EQ(test_helpers::status_of("/usr/bin/curl -s -o /dev/null -D '" + head + "' -X POST -H 'Tus-Resumable: 1.0.0' -H 'Upload-Length: 11' -H 'Content-Length: 0' " + base +
                                      "/uploads/"),
              0);
    std::ifstream h(head);
    std::string l, location;
    while (std::getline(h, l)) {
        if (l.rfind("Location: ", 0) == 0 || l.rfind("location: ", 0) == 0) {
            location = l.substr(10);
            while (!location.empty() && (location.back() == '\r' || location.back() == '\n')) {
                location.pop_back();
            }
        }
    }
    ASSERT_FALSE(location.empty());
    const std::string code = (dir / "code.txt").string();
    ASSERT_EQ(test_helpers::status_of("/usr/bin/curl -s -o /dev/null -w '%{http_code}' -X PATCH -H 'Tus-Resumable: 1.0.0' -H 'Upload-Offset: 0' "
                                      "-H 'Content-Type: application/offset+octet-stream' -H 'Upload-Checksum: sha1 Kq5sNclPz7QV2+lfQIuc6R7oRu0=' "
                                      "--data-binary 'hello world' " + base + location + " > '" + code + "'"),
              0);
    std::ifstream cf(code);
    std::string status;
    cf >> status;
    EXPECT_EQ(status, "204");
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(read_all(store, done.name()), "hello world");
}

// ---- FIX 2: the review's cases (c1-g4a-2026-10-19), each failing on 0668b9a03

namespace {
    // A raw connection's bytes up to the end of a response's head, after
    // the bytes already read (got)
    template<class C>
    std::string read_head(C& c, std::string got = {}) {
        char buf[4096];
        while (got.find("\r\n\r\n") == std::string::npos) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n || *n == 0) {
                break;
            }
            got.append(buf, *n);
        }
        return got;
    }

    size_t entries(const io::fs& store) {
        auto e = store.read_dir(".");
        return e ? e->size() : 0;
    }
}

// C1: a DELETE between the two halves of an append's body: the upload gone
// at once (204), the append answered no 2xx when its last bytes come, the
// count of unfinished uploads given back once, on_complete never called;
// the next creation taken (max_uploads 1)
TEST(HttpUploads_Tests, DeleteDuringAnAppend) {
    for (bool tus : {true, false}) {
        auto store = io::memory_fs();
        Completed done;
        http::upload_options o;
        o.max_uploads = 1;
        http::uploads up(store, recording(done, o));
        http::test_server ts(served(up));
        auto c = ts.client();
        auto create = [&] {
            http::request q("POST", ts.url() + "/uploads/");
            if (tus) {
                q.set_header("Tus-Resumable", "1.0.0");
                q.set_header("Upload-Length", "10");
            } else {
                q.set_header("Upload-Draft-Interop-Version", "10");
                q.set_header("Upload-Complete", "?0");
                q.set_header("Upload-Length", "10");
            }
            q.set_body(sgcl::string());
            auto res = c.send(q);
            return res ? std::pair<int, std::string>(res->status(), text(res->header("Location"))) : std::pair<int, std::string>(0, std::string());
        };
        auto [code, location] = create();
        ASSERT_EQ(code, 201) << tus;
        const std::string path = location.substr(location.find("/uploads/"));
        const std::string loc = text(ts.url()) + path;
        const std::string fields = tus ? "Tus-Resumable: 1.0.0\r\nContent-Type: application/offset+octet-stream\r\nUpload-Offset: 0\r\n"
                                       : "Upload-Draft-Interop-Version: 10\r\nContent-Type: application/partial-upload\r\nUpload-Offset: 0\r\n"
                                         "Upload-Complete: ?1\r\n";
        const std::string patch = "PATCH " + path + " HTTP/1.1\r\nHost: x\r\nContent-Length: 10\r\n" + fields + "\r\n12345";
        net::connection raw;
        auto start_append = [&] {
            raw = *net::tcp::connect(ts.endpoint());
            raw.set_read_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
            (void)raw.write(sgcl::string(patch));
        };
        start_append();
        // the append runs once a second one is answered 409 (a probe of
        // no bytes: taken as an empty append while the first has not begun).
        // A probe holds the upload's claim while it is answered: the raw
        // PATCH read in that moment is refused 409 as the second append,
        // and every later probe is an empty append again (the 30 s of 204
        // of the integration run of 2026-10-31, the trace of the claims:
        // the probe's taken, the raw one's refused). So after a probe
        // answered otherwise, the raw connection is looked at for 20 ms: an
        // answer there is that refusal, and the PATCH is sent again on a
        // connection of its own. A read gives what has arrived, maybe a
        // piece of the head ("HTTP/1.1 4"): the head is read whole (to its
        // empty line, under the 30 s net) before the status is looked at
        auto raw_refused = [&] {
            raw.set_read_deadline(sgcl::clock::now() + 20ms);
            char b[256];
            auto n = raw.read(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
            raw.set_read_deadline(sgcl::clock::now() + 30s);
            if (!n) {
                EXPECT_TRUE(n.error().is_timeout()) << n.error().message().as_string_view();
                return false;   // no answer: its append not begun yet, or running
            }
            const std::string got = read_head(raw, std::string(b, *n));
            EXPECT_NE(got.find("\r\n\r\n"), std::string::npos) << tus << " " << got;
            EXPECT_EQ(got.rfind("HTTP/1.1 409", 0), 0u) << tus << " " << got;
            (void)raw.close();
            return true;
        };
        int resent = 0;
        const auto until = std::chrono::steady_clock::now() + 30s;
        for (;;) {
            http::request p("PATCH", sgcl::string(loc));
            if (tus) {
                p.set_header("Tus-Resumable", "1.0.0");
                p.set_header("Content-Type", "application/offset+octet-stream");
            } else {
                p.set_header("Upload-Draft-Interop-Version", "10");
                p.set_header("Content-Type", "application/partial-upload");
                p.set_header("Upload-Complete", "?0");
            }
            p.set_header("Upload-Offset", "0");
            p.set_body(sgcl::string());
            auto res = c.send(p);
            ASSERT_TRUE(res) << res.error().message().as_string_view();
            if (res->status() == 409 || std::chrono::steady_clock::now() > until) {
                ASSERT_EQ(res->status(), 409) << tus;
                break;
            }
            if (raw_refused()) {
                ++resent;
                start_append();
            }
            std::this_thread::yield();
        }
        if (resent) {
            std::printf("DeleteDuringAnAppend (%s): the PATCH refused by a probe's claim, sent again %d times\n", tus ? "tus" : "ietf", resent);
        }
        http::request d("DELETE", sgcl::string(loc));
        if (tus) {
            d.set_header("Tus-Resumable", "1.0.0");
        } else {
            d.set_header("Upload-Draft-Interop-Version", "10");
        }
        auto del = c.send(d);
        ASSERT_TRUE(del);
        EXPECT_EQ(del->status(), 204) << tus;
        // FIX 3 (the re-review's R1): the upload is gone at once, its files
        // still the append's: a HEAD does not take it in again from them
        auto head = [&] {
            http::request h("HEAD", sgcl::string(loc));
            if (tus) {
                h.set_header("Tus-Resumable", "1.0.0");
            } else {
                h.set_header("Upload-Draft-Interop-Version", "10");
            }
            auto res = c.send(h);
            return res ? res->status() : 0;
        };
        EXPECT_EQ(head(), 404) << tus;
        EXPECT_EQ(up.unfinished(), 0u) << tus;
        (void)raw.write(sgcl::string("67890"));
        const std::string answer = read_head(raw);
        (void)raw.close();
        EXPECT_EQ(answer.rfind("HTTP/1.1 2", 0), std::string::npos) << tus << " " << answer;
        EXPECT_EQ(up.unfinished(), 0u) << tus;
        EXPECT_EQ(done.count(), 0) << tus;
        EXPECT_EQ(entries(store), 0u) << tus;   // the file and its record gone
        EXPECT_EQ(head(), 404) << tus;
        EXPECT_EQ(create().first, 201) << tus;
    }
}

// C2: uploads whole at their creation (tus Upload-Length: 0, the IETF's
// Upload-Complete: ?1 of no content) and whole ones the program left in
// the storage: at most max_uploads complete ones kept (each <id> and
// <id>.info), the oldest given up as the bound passes; HEAD of a kept one
// answers, of one given up 404
TEST(HttpUploads_Tests, CompletedUploadsAreBounded) {
    auto store = io::memory_fs();
    http::upload_options o;
    o.max_uploads = 3;
    http::uploads up(store, o);
    auto s = served(up);
    auto first = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "3"}});
    EXPECT_EQ(call(s, "PATCH", first["Location"], {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "abc").status, 204);
    EXPECT_EQ(call(s, "HEAD", first["Location"], {Tus}).status, 200);
    std::string last;
    for (int i = 0; i < 1000; ++i) {
        EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "0"}}).status, 201);
        auto c = call(s, "POST", "/uploads/", {Interop, {"Upload-Complete", "?1"}});
        EXPECT_EQ(c.status, 201);
        last = c["Location"];
    }
    EXPECT_LE(entries(store), 2u * 3u);   // 3 complete ones, a file and a record each
    EXPECT_EQ(up.unfinished(), 0u);
    EXPECT_EQ(call(s, "HEAD", first["Location"], {Tus}).status, 404);
    auto h = call(s, "HEAD", last, {Interop});
    EXPECT_EQ(h.status, 204);
    EXPECT_EQ(h["Upload-Complete"], "?1");
    // the unfinished ones are bounded apart: 3 of them beside the complete
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "5"}}).status, 201);
    }
    EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "5"}}).status, 503);
    EXPECT_LE(entries(store), 2u * 6u);
}

// What an unfinished upload costs: n creations, each kept in the table (its
// entry, id, the expiry's key) and the storage (memory_fs: the file and its
// record). The managed meter counts what was allocated (no collection
// between): per upload the request's own objects too (garbage not taken
// yet), and its client's key and count (DESIGN 1002). Measured in Debug
// once: 3344 B an upload in all; bound 4096
TEST(HttpUploads_Tests, MemoryPerUploadMemoryLinear) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    auto gen = [](size_t n) {
        return n;
    };
    EXPECT_MEMORY_LINEAR(gen,
                         [](size_t n) {
                             auto store = io::memory_fs();
                             http::uploads up(store);
                             auto s = served(up);
                             for (size_t i = 0; i < n; ++i) {
                                 (void)call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}});
                             }
                             return up.unfinished();
                         },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 4096, .allocated_per_unit = 4096});
}

// L1: a server started again takes the offset its record acknowledged, the
// file cut back to it: bytes past it (written, never acknowledged: a crash
// before the answer) are not taken for the client's
TEST(HttpUploads_Tests, AServerStartedAgainTakesTheAcknowledgedOffset) {
    auto store = io::memory_fs();
    std::string loc;
    {
        http::uploads up(store);
        auto s = served(up);
        loc = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "abcd").status, 204);
    }
    const std::string tail = "abcdXYZ";   // 3 bytes no answer acknowledged
    ASSERT_TRUE(store.write_file(sgcl::string(id_of(loc)), sgcl::string(tail)));
    Completed done;
    http::uploads again(store, recording(done));
    auto s = served(again);
    auto h = call(s, "HEAD", loc, {Tus});
    EXPECT_EQ(h.status, 200);
    EXPECT_EQ(h["Upload-Offset"], "4");
    EXPECT_EQ(read_all(store, id_of(loc)), "abcd");
    EXPECT_EQ(call(s, "PATCH", loc, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "4"}}, "efghij").status, 204);
    EXPECT_EQ(done.count(), 1);
    EXPECT_EQ(read_all(store, done.name()), "abcdefghij");
}

namespace {
    // A server of resumable uploads that lies about the offset: the
    // creation 201; the first PATCH answered with `first` (none: what it
    // took), the second 503 when `busy`, the later ones with `lie`; a HEAD
    // with `head`. Past 10 PATCHes a 400 (the old client looped)
    struct Liar {
        std::atomic<int> patches{0};
        optional<uint64_t> first;
        bool busy = false;
        uint64_t lie = 0;
        uint64_t head = 0;
    };

    http::server liar(Liar& l) {
        http::server s;
        s.route("/up/", [&l](http::request r, http::response_writer w) -> async::task<> {
            auto body = co_await r.async_bytes();
            const bool tus = !r.header("Tus-Resumable").empty();
            if (tus) {
                w.set_header("Tus-Resumable", "1.0.0");
            } else {
                w.set_header("Upload-Draft-Interop-Version", "10");
            }
            if (r.method() == "POST") {
                w.set_header("Location", "/up/1");
                w.set_status(201);
                co_return;
            }
            if (r.method() == "HEAD") {
                w.set_header("Upload-Offset", sgcl::string(std::to_string(l.head)));
                w.set_status(tus ? 200 : 204);
                co_return;
            }
            const int n = ++l.patches;
            if (n > 10) {
                w.error(400);
                co_return;
            }
            if (n == 2 && l.busy) {
                w.error(503);
                co_return;
            }
            const uint64_t at = std::stoull(text(r.header("Upload-Offset")));
            const uint64_t answer = n == 1 ? l.first.value_or(at + (body ? body->size() : 0)) : l.lie;
            w.set_header("Upload-Offset", sgcl::string(std::to_string(answer)));
            if (!tus) {
                w.set_header("Upload-Complete", "?0");
            }
            w.set_status(204);
        });
        return s;
    }
}

// C3: every offset the server sends checked: a 2xx's never behind the
// offset it gave before nor past the bytes sent (tus 1.0 and the IETF: the
// offset and what was received and stored), a HEAD's never behind it
// either: the error, at once (no read outside the chunk, no exception); a
// 2xx that stored nothing tried again within the retry policy, no loop
TEST(HttpUploadClient_Tests, AServersOffsetIsChecked) {
    std::string data(50000, 'x');
    for (bool tus : {false, true}) {
        // a 2xx with an offset behind, past the size
        for (uint64_t lie : {uint64_t(0), uint64_t(1) << 40}) {
            Liar l;
            l.lie = lie;
            http::test_server ts(liar(l));
            http::upload_client_options o;
            o.chunk = 16384;
            o.prefer_tus = tus;
            o.retry.initial = std::chrono::milliseconds(1);
            auto url = http::upload(ts.client(), ts.url() + "/up/", bytes_reader(data), data.size(), o);
            EXPECT_FALSE(url) << tus << " " << lie;
            EXPECT_EQ(l.patches.load(), 2) << tus << " " << lie;
        }
        // unmoved, the HEAD's offset the same: the policy's 5 attempts
        Liar l;
        l.lie = 16384;
        l.head = 16384;
        http::test_server ts(liar(l));
        http::upload_client_options o;
        o.chunk = 16384;
        o.prefer_tus = tus;
        o.retry.initial = std::chrono::milliseconds(1);
        auto url = http::upload(ts.client(), ts.url() + "/up/", bytes_reader(data), data.size(), o);
        EXPECT_FALSE(url) << tus;
        EXPECT_EQ(l.patches.load(), 1 + 5) << tus;   // the first taken, then 5 attempts of the second
    }
    // IETF: a part taken (8192 of 16384), the next append 503, the HEAD's
    // offset behind the 8192 the server had acknowledged
    Liar l;
    l.first = 8192;
    l.busy = true;
    l.head = 4096;
    http::test_server ts(liar(l));
    http::upload_client_options o;
    o.chunk = 16384;
    o.retry.initial = std::chrono::milliseconds(1);
    auto url = http::upload(ts.client(), ts.url() + "/up/", bytes_reader(data), data.size(), o);
    EXPECT_FALSE(url);
    EXPECT_EQ(l.patches.load(), 2);
}

// --- the module review's C2 and C5 (DESIGN 1002) ------------------------------------------------

namespace {
    // A tus creation of an empty upload (Upload-Length 1, no byte) from a
    // client: its address, and the user an authentication middleware let
    // in (none: empty)
    int create_as(const http::server& s, const char* address, const char* user = "") {
        auto r = http::test_request("POST", "/uploads/");
        r.headers().add("Tus-Resumable", "1.0.0");
        r.headers().add("Upload-Length", "1");
        auto& impl = http::detail::RequestAccess::impl(r);
        impl->remote = net::endpoint(string_view(address));
        if (*user) {
            impl->attach(&http::detail::AuthUserKey, make_tracked<string>(std::string_view(user)));
        }
        http::response_recorder rec;
        rec.serve(s, r);
        return rec.status();
    }
}

// One client filled max_uploads alone and locked every other client out
// for the expiry (the module review's probe p5: 10000 creations in 0.05 s,
// then 503 for everyone). Now a client holds at most its share, a tenth of
// max_uploads by default (1000 of 10000): its own next creation is 503,
// another client's 201. On 00ffad52c the 1001st creation of the one
// client was 201 (the share did not exist)
TEST(HttpUploads_Tests, AClientPastItsShareIsRefusedWhileAnotherCreates) {
    http::uploads up(io::memory_fs(), {.sync = false});
    auto s = served(up);
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(create_as(s, "10.0.0.1:5000"), 201) << i;
    }
    EXPECT_EQ(create_as(s, "10.0.0.1:5001"), 503);   // the same address, another port: the same client
    EXPECT_EQ(create_as(s, "10.0.0.2:5000"), 201);
    EXPECT_EQ(up.unfinished(), 1001u);
}

// The share at its edges: 0 counts as 1; a share at or past max_uploads
// leaves the global bound alone to refuse
TEST(HttpUploads_Tests, TheShareAtItsEdges) {
    {
        http::uploads up(io::memory_fs(), {.max_uploads = 5, .sync = false, .max_uploads_per_client = 0});
        auto s = served(up);
        EXPECT_EQ(create_as(s, "10.0.0.1:1"), 201);
        EXPECT_EQ(create_as(s, "10.0.0.1:1"), 503);
        EXPECT_EQ(create_as(s, "10.0.0.2:1"), 201);
        EXPECT_EQ(up.unfinished(), 2u);
    }
    for (size_t share : {size_t(5), size_t(6), size_t(1) << 40}) {
        http::uploads up(io::memory_fs(), {.max_uploads = 5, .sync = false, .max_uploads_per_client = share});
        auto s = served(up);
        for (int i = 0; i < 5; ++i) {
            EXPECT_EQ(create_as(s, "10.0.0.1:1"), 201) << share;
        }
        EXPECT_EQ(create_as(s, "10.0.0.1:1"), 503) << share;
        EXPECT_EQ(create_as(s, "10.0.0.2:1"), 503) << share;   // the table full
        EXPECT_EQ(up.unfinished(), 5u) << share;
    }
}

// The client is the user an authentication middleware let in, over the
// address: two users behind one address have a share each, one user over
// two addresses one share
TEST(HttpUploads_Tests, TheClientIsTheAuthenticatedUserOverTheAddress) {
    http::uploads up(io::memory_fs(), {.sync = false, .max_uploads_per_client = 2});
    auto s = served(up);
    EXPECT_EQ(create_as(s, "10.0.0.1:1", "ann"), 201);
    EXPECT_EQ(create_as(s, "10.0.0.2:1", "ann"), 201);
    EXPECT_EQ(create_as(s, "10.0.0.3:1", "ann"), 503);
    EXPECT_EQ(create_as(s, "10.0.0.1:1", "bob"), 201);
    EXPECT_EQ(create_as(s, "10.0.0.1:1", "bob"), 201);
    EXPECT_EQ(create_as(s, "10.0.0.1:1", "bob"), 503);
    EXPECT_EQ(create_as(s, "10.0.0.1:1"), 201);   // the address itself, a client of its own
    EXPECT_EQ(create_as(s, "10.0.0.1:1"), 201);
    EXPECT_EQ(create_as(s, "10.0.0.1:1"), 503);
    EXPECT_EQ(up.unfinished(), 6u);
}

// An empty creation held a slot for the whole expiry (24 h). Now an
// unfinished upload with no byte goes after expire_empty (10 minutes by
// default), its slot and its client's share given back; one with a byte
// keeps the full expiry. On 00ffad52c the empty one was still there
TEST(HttpUploads_Tests, AnEmptyUploadExpiresAfterItsIdleTime) {
    async::manual_clock clock;
    clock.install();
    {
        auto store = io::memory_fs();
        http::uploads up(store, {.sync = false, .max_uploads_per_client = 2});
        auto s = served(up);
        const std::string empty = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        const std::string started = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        ASSERT_FALSE(empty.empty());
        EXPECT_EQ(call(s, "PATCH", started, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "ab").status, 204);
        EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}}).status, 503);   // the client's share
        clock.advance(11min);
        EXPECT_TRUE(test_wait::eventually([&] { return up.unfinished() == 1; }));
        EXPECT_EQ(call(s, "HEAD", empty, {Tus}).status, 404);
        EXPECT_FALSE(store.exists(sgcl::string(id_of(empty))));
        EXPECT_EQ(call(s, "HEAD", started, {Tus}).status, 200);
        EXPECT_EQ(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}}).status, 201);   // the share given back
    }
    {
        // zero: the full expiry for an empty one too
        http::uploads up(io::memory_fs(), {.sync = false, .expire_empty = duration::zero()});
        auto s = served(up);
        const std::string empty = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        clock.advance(11min);
        EXPECT_EQ(call(s, "HEAD", empty, {Tus}).status, 200);
    }
    // at `expire` and past it: `expire`, neither longer nor never
    for (const duration given : {duration(30min), duration(1h)}) {
        http::uploads up(io::memory_fs(), {.expire = 30min, .sync = false, .expire_empty = given});
        auto s = served(up);
        const std::string empty = call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"];
        ASSERT_FALSE(empty.empty());
        clock.advance(29min);
        EXPECT_EQ(call(s, "HEAD", empty, {Tus}).status, 200) << (given == duration(30min) ? "at expire" : "past expire");
        clock.advance(2min);
        EXPECT_TRUE(test_wait::eventually([&] { return up.unfinished() == 0; })) << (given == duration(30min) ? "at expire" : "past expire");
        EXPECT_EQ(call(s, "HEAD", empty, {Tus}).status, 404) << (given == duration(30min) ? "at expire" : "past expire");
    }
    clock.uninstall();
}

// An on_complete that threw left the upload claimed for good: a DELETE
// answered 204 and left the data file behind, a HEAD 404 (the module
// review's probe p4; on 00ffad52c the file was still there). Now the claim
// is let go of on every way out: the throw goes on to the server's recovery
// and the upload stays usable. The three paths: the creation with its
// body, an append that completes, and a tus creation of Upload-Length: 0,
// complete at once
TEST(HttpUploads_Tests, AThrowingOnCompleteLeavesTheUploadUsable) {
    for (const int path : {0, 1, 2}) {
        const bool creation = path != 1;
        auto store = io::memory_fs();
        std::atomic<int> calls{0};
        http::uploads up(store, {.sync = false,
                                 .on_complete = [&calls](const string&, const string&, uint64_t) {
                                     ++calls;
                                     throw std::runtime_error("the program's store is down");
                                 }});
        auto s = served(up);
        std::string id;
        if (creation) {
            auto r = path == 0 ? http::test_request("POST", "/uploads/", sgcl::string("hello")) : http::test_request("POST", "/uploads/");
            r.headers().add("Tus-Resumable", "1.0.0");
            r.headers().add("Upload-Length", path == 0 ? "5" : "0");
            if (path == 0) {
                r.headers().add("Content-Type", "application/offset+octet-stream");
            }
            http::response_recorder rec;
            EXPECT_THROW(rec.serve(s, r), std::runtime_error);
            if (auto list = store.read_dir(".")) {
                for (auto& e : *list) {
                    if (e.name.size() == 32 || (e.name.size() == 37 && e.name.as_string_view().ends_with(".info"))) {
                        id = text(e.name).substr(0, 32);   // a zero-length upload may have its record alone
                    }
                }
            }
        } else {
            id = id_of(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "5"}})["Location"]);
            auto r = http::test_request("PATCH", sgcl::string("/uploads/" + id), sgcl::string("hello"));
            r.headers().add("Tus-Resumable", "1.0.0");
            r.headers().add("Upload-Offset", "0");
            r.headers().add("Content-Type", "application/offset+octet-stream");
            http::response_recorder rec;
            EXPECT_THROW(rec.serve(s, r), std::runtime_error);
        }
        ASSERT_EQ(id.size(), 32u) << path;
        EXPECT_EQ(calls.load(), 1) << path;
        EXPECT_EQ(up.unfinished(), 0u) << path;   // complete: counted with the complete ones
        EXPECT_EQ(call(s, "HEAD", "/uploads/" + id, {Tus}).status, 200) << path;   // usable: not claimed
        EXPECT_EQ(call(s, "DELETE", "/uploads/" + id, {Tus}).status, 204) << path;
        EXPECT_FALSE(store.exists(sgcl::string(id))) << path;
        EXPECT_FALSE(store.exists(sgcl::string(id + ".info"))) << path;
        EXPECT_EQ(call(s, "HEAD", "/uploads/" + id, {Tus}).status, 404) << path;
    }
}

namespace {
    // A store of the program's over a memory store whose remove throws while
    // `armed` counts down, a std::exception and an int in turn
    struct FragileStore {
        using families = sgcl::families<io::family::file_system>;
        io::fs inner;
        sgcl::tracked_ptr<std::atomic<int>> armed;

        sgcl::expected<io::file_info, io::error> stat(std::string_view n) const {
            return inner.stat(n);
        }

        sgcl::expected<vector<io::directory_entry>, io::error> read_dir(std::string_view n) const {
            return inner.read_dir(n);
        }

        sgcl::expected<vector<sgcl::byte>, io::error> read_file(std::string_view n) const {
            return inner.read_file(n);
        }

        sgcl::expected<void, io::error> write_file(std::string_view n, const slice<const sgcl::byte>& d) const {
            return inner.write_file(n, d);
        }

        sgcl::expected<io::fs_file, io::error> open_file(const sgcl::string& n, const io::open_mode& m) const {
            return inner.open_file(n, m);
        }

        sgcl::expected<void, io::error> remove(std::string_view n) const {
            const int left = armed->fetch_sub(1);
            if (left > 0) {
                hook_throw::raise(left % 2 == 0 ? hook_throw::kind::standard : hook_throw::kind::other);
            }
            return inner.remove(n);
        }
    };
}

// The expiry's sweep over a store of the program's whose remove throws, both
// kinds: the throw is told to on_error once a removal (the upload's id
// named), that upload's other removal and the other upload's go on, the
// sweep ends with both uploads out of the table (the other one's requests
// 404), and the server serves on; on_unhandled hears nothing. Before, the
// exception left the sweep for on_unhandled, whose default handler ends the
// process (DESIGN 1244)
TEST(HttpUploads_Tests, AThrowingStoreRemoveIsToldAndTheSweepGoesOn) {
    hook_throw::CountUnhandled unhandled;
    sgcl::tracked_ptr log = make_tracked<hook_throw::Log>();
    async::manual_clock clock;
    clock.install();
    auto inner = io::memory_fs();
    sgcl::tracked_ptr armed = make_tracked<std::atomic<int>>(0);
    io::fs store(FragileStore{inner, armed});
    http::upload_options o;
    o.expire = std::chrono::minutes(10);
    o.sync = false;
    hook_throw::tell_into(o, log);
    http::uploads up(store, o);
    auto s = served(up);
    const std::string a = id_of(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"]);
    const std::string b = id_of(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "10"}})["Location"]);
    ASSERT_EQ(a.size(), 32u);
    ASSERT_EQ(b.size(), 32u);
    armed->store(2);   // the first upload's two removals throw
    clock.advance(11min);
    ASSERT_TRUE(test_wait::eventually([&] { return up.unfinished() == 0 && log->size() == 2; }));
    const std::string first = log->at(0).find(a) != std::string::npos ? a : b;
    const std::string other = first == a ? b : a;
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_EQ(log->at(i).find("the storage's remove of the upload " + first + " threw"), 0u) << log->at(i);
    }
    EXPECT_TRUE(inner.exists(sgcl::string(first)));   // what threw stays
    EXPECT_TRUE(inner.exists(sgcl::string(first + ".info")));
    EXPECT_FALSE(inner.exists(sgcl::string(other)));   // the other upload's removal went on
    EXPECT_FALSE(inner.exists(sgcl::string(other + ".info")));
    EXPECT_EQ(call(s, "HEAD", "/uploads/" + other, {Tus}).status, 404);
    // the upload whose files the store kept reads back from its record, as
    // after any removal the store failed (a server started again on a store)
    EXPECT_EQ(call(s, "HEAD", "/uploads/" + first, {Tus}).status, 200);
    const std::string c = id_of(call(s, "POST", "/uploads/", {Tus, {"Upload-Length", "5"}})["Location"]);
    EXPECT_EQ(call(s, "PATCH", "/uploads/" + c, {Tus, {"Content-Type", "application/offset+octet-stream"}, {"Upload-Offset", "0"}}, "hello").status, 204);
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}
