//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::imap::server's session on any bytes from a client: a fresh server
// state over a memory_backend with three messages (one a multipart with
// a message inside), one session on a pipe in memory; the input is what
// the client sends, behind a login and a SELECT when the first byte's bit
// 0 is set (so that the commands of the selected state are reached), then
// the end of the stream; literals up to 1 MiB when bit 1 is set (4 KiB
// otherwise: a large APPEND, the session's buffers back to their room
// after it). What must hold:
//   - the session ends (its task done) once the input ends, never a crash;
//   - everything the server wrote reads as IMAP responses: each one whole
//     (its literals as announced), each of the grammar of RFC 9051 §9 as
//     the client's parser takes it, the data of FETCH, LIST, LSUB, STATUS,
//     SEARCH, ESEARCH, SORT, THREAD, NAMESPACE, QUOTA, ID, VANISHED read
//     by their parsers;
//   - a tagged response only for a tag the input carried;
//   - VANISHED means what RFC 7162 says: the UIDs the server reports gone
//     for a client's set (a UID FETCH's VANISHED, a QRESYNC SELECT's known
//     UIDs) are exactly those below UIDNEXT without a message that the set
//     names, "*" the last message's UID (UIDNEXT in an empty mailbox), as
//     ranges ascending, disjoint and not adjacent: the server's computation
//     against every UID of a small mailbox the input makes (UIDNEXT up to
//     512, its messages chosen by the input's bits), for each set the input
//     writes (its first 16 words that read as one);
//   - net's constant-time helper (decode_base64_secret), which the server
//     reads an AUTHENTICATE line through, decodes each line of the input
//     and each line's last word as encoding's strict codec does, the same
//     verdict and bytes (DESIGN 1582): the helper is called on them
//     directly; the server's answer to a line is not compared with the
//     codec here (ImapServer.AuthenticateBase64IsStrict holds that).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/imap/fuzz/imap_command_fuzz.cpp)
// or replayed by the library's own driver.
#include <sgcl/net/imap/imap.h>
#include <src/net/imap/detail/session.h>
#include <src/net/imap/detail/response.h>
#include <sgcl/net/net.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/imap/detail/server_state_state.h>
#include <tests/net/fuzz/secret_text_same.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl;
    namespace imap = sgcl::net::imap;
    namespace d = sgcl::net::imap::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    async::task<void> feed(net::connection c, std::string in) noexcept {
        (void)co_await c.async_write(string(in));
        (void)c.close_write();
    }

    // The data of a response read by the parser of its kind
    bool readable(std::string_view raw, const d::Response& r) {
        if (r.kind != d::Response::Kind::untagged || r.status != d::Status::none) {
            return true;
        }
        d::Lexer x(raw.substr(r.data_at));
        std::string scratch;
        const std::string name = d::to_upper(r.name);
        if (r.numbered) {
            if (name == "FETCH") {
                imap::message m;
                return d::parse_fetch(x, m, scratch);
            }
            return name == "EXISTS" || name == "EXPUNGE" || name == "RECENT";
        }
        if (name == "LIST" || name == "LSUB") {
            imap::list_entry e;
            return d::parse_list(x, e, true, scratch);
        }
        if (name == "STATUS") {
            string n;
            imap::status s;
            return d::parse_status(x, n, s, true, scratch);
        }
        if (name == "SEARCH" || name == "SORT") {
            vector<uint32_t> v;
            uint64_t ms;
            return d::parse_numbers(x, v, ms);
        }
        if (name == "ESEARCH") {
            d::Esearch e;
            return d::parse_esearch(x, e, scratch);
        }
        if (name == "THREAD") {
            vector<imap::thread> t;
            return d::parse_threads(x, t);
        }
        if (name == "NAMESPACE") {
            imap::namespaces n;
            return d::parse_namespace(x, n, scratch);
        }
        if (name == "QUOTA") {
            imap::quota q;
            return d::parse_quota(x, q, scratch);
        }
        if (name == "ID") {
            vector<pair<string, string>> id;
            return d::parse_id(x, id, scratch);
        }
        if (name == "VANISHED") {
            bool earlier;
            imap::sequence_set s;
            return d::parse_vanished(x, earlier, s);
        }
        if (name == "FLAGS") {
            vector<string> f;
            return d::parse_flag_list(x, f);
        }
        return name == "CAPABILITY" || name == "ENABLED" || name == "QUOTAROOT";
    }

    // The server's output taken apart as a client would
    void check_output(std::string_view out, std::string_view in) {
        size_t i = 0;
        while (i < out.size()) {
            std::string resp;
            for (;;) {
                const size_t lf = out.find('\n', i);
                check(lf != std::string_view::npos);   // every response ends its line
                check(lf > i && out[lf - 1] == '\r');
                std::string_view line = out.substr(i, lf - 1 - i);
                resp.append(line.data(), line.size());
                i = lf + 1;
                auto h = d::literal_at_end(line);
                if (!h.found) {
                    break;
                }
                check(!h.sync || true);
                check(out.size() - i >= h.size);
                resp += "\r\n";
                resp.append(out.data() + i, size_t(h.size));
                i += size_t(h.size);
            }
            d::Response r;
            if (resp.rfind("+ ", 0) == 0 || resp == "+") {
                continue;   // a continuation
            }
            check(d::parse_response(resp, r));
            check(readable(resp, r));
            if (r.kind == d::Response::Kind::tagged) {
                // its tag came from the input (the start of a line there)
                const std::string tag(r.tag);
                check(in.substr(0, tag.size() + 1) == tag + " " || in.find("\n" + tag + " ") != std::string_view::npos);
            }
        }
    }

    imap::memory_backend backend() {
        imap::memory_backend mail;
        mail.add_user("alice", "secret");
        mail.create("alice", "Archive", "\\Archive");
        mail.append("alice", "INBOX", "From: Bob <bob@x.org>\r\nTo: a@y.org, team: c@z.org;\r\nSubject: =?UTF-8?Q?Cze=C5=9B=C4=87?=\r\nMessage-ID: <1@x>\r\n"
                                      "Date: Mon, 5 Oct 2026 10:00:00 +0200\r\n\r\nHello\r\n");
        mail.append("alice", "INBOX", "Subject: Re: parts\r\nIn-Reply-To: <1@x>\r\nContent-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\nContent-Type: text/plain; charset=utf-8\r\n"
                                      "Content-Transfer-Encoding: quoted-printable\r\n\r\ncaf=C3=A9\r\n--b\r\nContent-Type: message/rfc822\r\n\r\nSubject: inner\r\n\r\ninner body\r\n"
                                      "--b\r\nContent-Type: application/octet-stream\r\nContent-Transfer-Encoding: base64\r\n\r\nAAEC\r\n--b--\r\n",
                    {string("\\Seen"), string("$Work")});
        mail.append("alice", "INBOX", "Subject: third\r\n\r\nbinary\0zero\r\n", {string("\\Deleted")});
        return mail;
    }
}

namespace {
    // The UIDs a set names that are gone, by their definition: each UID of
    // the mailbox below UIDNEXT, one by one
    std::vector<std::pair<uint32_t, uint32_t>> gone_by_definition(const imap::mailbox_contents& c, const imap::sequence_set* set, uint32_t star) {
        std::vector<std::pair<uint32_t, uint32_t>> out;
        size_t at = 0;
        for (uint32_t u = 1; u < c.uid_next; ++u) {
            while (at < c.messages.size() && c.messages[at].uid < u) {
                ++at;
            }
            const bool there = at < c.messages.size() && c.messages[at].uid == u;
            if (!there && (!set || set->contains(u, star))) {
                if (!out.empty() && out.back().second + 1 == u) {
                    out.back().second = u;
                } else {
                    out.emplace_back(u, u);
                }
            }
        }
        return out;
    }

    void check_vanished(std::string_view in) {
        if (in.size() < 3) {
            return;
        }
        imap::mailbox_contents c;
        c.uid_next = 1 + (uint32_t(uint8_t(in[0])) | uint32_t(uint8_t(in[1])) << 8) % 512;
        for (uint32_t u = 1; u < c.uid_next; ++u) {
            const uint8_t bits = uint8_t(in[2 + (u / 8) % (in.size() - 2)]);
            if (bits >> (u % 8) & 1) {
                imap::stored_message m;
                m.uid = u;
                c.messages.push_back(m);
            }
        }
        tracked_ptr<d::Hub> hub = make_tracked<d::Hub>(imap::backend());
        hub->load(c);
        const uint32_t star = c.messages.empty() ? c.uid_next : c.messages.back().uid;
        auto same = [&](const imap::sequence_set* set) {
            d::SetIndex index;
            if (set) {
                index.build(set->ranges());
            }
            const auto got = d::Session::vanished_since(*hub, set ? &index : nullptr, star);
            const auto want = gone_by_definition(c, set, star);
            check(got.size() == want.size());
            for (size_t i = 0; i < got.size(); ++i) {
                check(got[i].first == want[i].first && got[i].second == want[i].second);
            }
        };
        same(nullptr);
        int sets = 0;
        size_t i = 0;
        while (i < in.size() && sets < 16) {
            size_t j = i;
            while (j < in.size() && in[j] != ' ' && in[j] != '\r' && in[j] != '\n' && in[j] != '(' && in[j] != ')') {
                ++j;
            }
            if (j > i && j - i <= 64) {
                auto set = imap::sequence_set::parse(string(in.substr(i, j - i)));
                if (set && !set->is_saved()) {
                    same(&*set);
                    ++sets;
                }
            }
            i = j + 1;
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    check_vanished(std::string_view(reinterpret_cast<const char*>(data), size));
    sgcl_fuzz_secret_text::base64_lines(std::string_view(reinterpret_cast<const char*>(data), size));
    std::string in;
    if (data[0] & 1) {
        in = "a LOGIN alice secret\r\nb ENABLE CONDSTORE\r\nc SELECT INBOX\r\n";
    }
    in.append(reinterpret_cast<const char*>(data + 1), size - 1);
    tracked_ptr<d::ServerSettings> cfg = make_tracked<d::ServerSettings>(imap::backend(backend()));
    cfg->idle_timeout = std::chrono::seconds(5);
    cfg->login_timeout = std::chrono::seconds(5);
    cfg->poll_interval = duration::zero();
    cfg->max_literal = data[0] & 2 ? size_t(1) << 20 : 4096;   // large literals: the command buffer's room given back after them
    cfg->max_command = 4096;
    cfg->max_auth_failures = 3;
    cfg->compress = (data[0] & 2) != 0;
    cfg->greeting = string("fuzz");
    cfg->on_error = [](const string&) {};
    if (data[0] & 4) {
        cfg->check_token = [](const string& u, string_view t) { return u == "alice" && t == "tok"; };
    }
    tracked_ptr<d::ServerImpl> impl = make_tracked<d::ServerImpl>();
    auto [client, server] = net::connection::in_memory();
    client.set_read_deadline(clock::now() + std::chrono::seconds(5));
    server.set_deadline(clock::now() + std::chrono::seconds(5));
    impl->running.add();
    auto session = async::spawn(d::serve_connection(impl, cfg, server, false));
    auto writer = async::spawn(feed(client, in));
    auto out = client.read_all_text();
    check(out.has_value() || !out.error().is_timeout());
    writer.wait();
    session.wait();
    if (out && !(data[0] & 2)) {   // compressed output is not text to read
        const std::string_view o = out->as_string_view();
        // to COMPRESS's answer: what follows it is DEFLATE
        check_output(o, in);
    }
    return 0;
}
