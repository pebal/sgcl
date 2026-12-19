//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::imap against input chosen to hurt it (DESIGN 540, the audit's
// net-imap findings, package P9): the server's whole command and its
// literals before the login, LIST patterns of many wildcards, THREAD over
// References thousands deep, FETCH BINARY of an unknown encoding behind
// pipelined commands, MULTIAPPEND all or nothing, number sets of many
// ranges, long search strings, many HEADER.FIELDS, the pending lists of a
// silent session, the keywords of a large mailbox, the hub's key,
// OAUTHBEARER's authorization identity; the Maildir backend's user names,
// sizes after a resync and a lock that cannot be taken; the client against
// a scripted server: a cleartext PREAUTH, sets of billions of numbers, a
// THREAD chain of 100 000, a response of endless empty literals, FETCH
// responses out of order, raw text with CR or LF; last, a SCRAM exchange
// cut after the client-first (the review of DESIGN 770, F2), which reads
// the test hook of scram_end that its fix adds.
//
// Every test here uses only what the code before the repair has, and fails
// on it; the ones whose comment says so end that process (the defect is a
// crash or a hang: run them alone there, --gtest_filter). Three are guards
// of answers the repair keeps, which the old code gave too:
// PasswordsCompared and SequenceSetExpandMakesEachNumberOnce (slower or not
// in constant time there) and CommandThatThrowsAnswersNoAndGoesOn (the
// per-command catch, from 94a5bb3b7). The tests of the reviews' findings
// fail on the first P9 commits (46c1391d), some of them only there (their
// comments say which); those of the final review (a backend throwing in
// IDLE, in a MULTIAPPEND or after a STORE, LIST's patterns and names, the
// keywords of a command) fail on the code before it. The tests of the
// helpers the repair added are in hardening_helpers.cpp.
#include <tests/net/imap/helpers.h>
#include <src/net/imap/client_state.h>
#include <src/net/imap/detail/session.h>
#include <tests/common/eventually.h>
#include <tests/common/linearity.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/imap/detail/server_state_state.h>
#include <tests/net/scram_end_probe.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
using namespace sgcl_test::imap;
namespace imap = sgcl::net::imap;
namespace d = sgcl::net::imap::detail;

namespace {
    // Whether f returns within the time: run on a thread of its own and,
    // when it does not, left behind (detached) so that the test fails
    // instead of hanging. f owns what it reads (copies, shared state in a
    // managed object) and holds no handle
    bool finishes_within(sgcl::function<void()> f, std::chrono::milliseconds limit) {
        struct Shared {
            std::mutex m;
            std::condition_variable cv;
            bool done = false;
        };
        tracked_ptr shared = make_tracked<Shared>();   // the test's and the thread's, which may be left behind
        sgcl::thread t([shared, f = std::move(f)] {   // sgcl::thread: its closure in a managed node
            f();
            std::lock_guard<std::mutex> g(shared->m);
            shared->done = true;
            shared->cv.notify_all();
        });
        std::unique_lock<std::mutex> g(shared->m);
        const bool done = shared->cv.wait_for(g, limit, [&] { return shared->done; });
        g.unlock();
        if (done) {
            t.join();
        } else {
            t.detach();
        }
        return done;
    }

    // A scripted IMAP server of one connection: the greeting, then each
    // command line answered by what `answer` gives for its tag and text
    // ("" closes the connection); LOGOUT answered by itself
    using Answer = sgcl::function<std::string(const std::string& tag, const std::string& text)>;   // its closure may hold a tracked_ptr

    async::task<> scripted(net::listener l, std::string greeting, Answer answer) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        std::string out = greeting;
        std::string buf;
        sgcl::vector<byte> tmp(16384);   // an async read keeps its buffer: a managed one
        for (;;) {
            if (!out.empty() && !co_await c->async_write(out)) {   // the text copied for the write
                break;
            }
            size_t eol;
            bool closed = false;
            while ((eol = buf.find("\r\n")) == std::string::npos) {
                auto r = co_await c->async_read(tmp.as_slice());
                if (!r || *r == 0) {
                    closed = true;
                    break;
                }
                buf.append(reinterpret_cast<const char*>(tmp.data()), *r);
            }
            if (closed) {
                break;
            }
            const std::string line = buf.substr(0, eol);
            buf.erase(0, eol + 2);
            const size_t sp = line.find(' ');
            const std::string tag = line.substr(0, sp);
            const std::string rest = sp == std::string::npos ? std::string() : line.substr(sp + 1);
            if (rest.rfind("LOGOUT", 0) == 0) {
                out = "* BYE bye\r\n" + tag + " OK LOGOUT done\r\n";
                (void)co_await c->async_write(out);
                break;
            }
            out = answer(tag, rest);
            if (out.empty()) {
                break;
            }
        }
        (void)co_await c->async_close();
    }

    // A listener and its scripted server, for as long as the object lives
    // (on the test's stack)
    struct Scripted {
        net::listener listener;
        async::task<> task;

        Scripted(std::string greeting, Answer answer) {
            listener = net::tcp::listen("127.0.0.1:0").value();
            task = async::spawn(scripted(listener, std::move(greeting), std::move(answer)));
        }

        ~Scripted() {
            (void)listener.close();
            task.wait();
        }

        sgcl::string address() const {
            return listener.local_endpoint().to_string();
        }
    };

    // SELECT INBOX answered: five messages, UIDs below 6
    std::string select_answer(const std::string& tag) {
        return "* 5 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 6] n\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
    }

    imap::client::options none_options() {
        imap::client::options o;
        o.security = imap::security::none;
        o.timeout = 30s;   // a net (RULES, tests under load), not a measure
        return o;
    }

    imap::client::options plain() {
        imap::client::options o = none_options();
        o.user = "alice";
        o.password = "secret";
        return o;
    }

    bool is_invalid_argument(const io::error& e) {
        return e.code() == std::errc::invalid_argument;
    }

    // The code of an expected's error, an empty code for a value
    template<class E>
    error_code code_of(const E& r) {
        return r ? error_code() : r.error().code();
    }

    std::string repeat(const std::string& s, size_t n) {
        std::string out;
        out.reserve(s.size() * n);
        for (size_t i = 0; i < n; ++i) {
            out += s;
        }
        return out;
    }

    // The user check_token was last given (the server's tasks write it)
    std::mutex token_mutex;
    std::string token_user;

    void set_token_user(std::string u) {
        std::lock_guard<std::mutex> g(token_mutex);
        token_user = std::move(u);
    }

    std::string last_token_user() {
        std::lock_guard<std::mutex> g(token_mutex);
        return token_user;
    }

    // A fetch of n messages, their FETCH responses in descending order,
    // each message's items in two responses: the messages fetched
    size_t descending_fetch(size_t n) {
        Scripted s("* OK [CAPABILITY IMAP4rev1] hi\r\n", [n](const std::string& tag, const std::string& t) -> std::string {
            if (t.rfind("SELECT", 0) == 0) {
                return "* " + std::to_string(n) + " EXISTS\r\n* OK [UIDNEXT " + std::to_string(n + 1) + "] n\r\n" + tag + " OK [READ-WRITE] done\r\n";
            }
            if (t.rfind("UID FETCH", 0) == 0) {
                std::string r;
                for (size_t i = n; i >= 1; --i) {
                    r += "* " + std::to_string(i) + " FETCH (UID " + std::to_string(i) + " FLAGS (\\Seen))\r\n";
                }
                for (size_t i = n; i >= 1; --i) {
                    r += "* " + std::to_string(i) + " FETCH (UID " + std::to_string(i) + " RFC822.SIZE " + std::to_string(i * 10) + ")\r\n";
                }
                return r + tag + " OK done\r\n";
            }
            return tag + " OK done\r\n";
        });
        auto c = imap::client::connect(s.address(), none_options());
        EXPECT_TRUE(c);
        if (!c) {
            return 0;
        }
        if (!c->select("INBOX")) {
            (void)c->close();
            return 0;
        }
        imap::fetch_options f;
        f.flags = true;
        f.size = true;
        auto got = c->fetch(imap::sequence_set(1, imap::last), f);
        (void)c->close();
        EXPECT_TRUE(got);
        if (!got) {
            return 0;
        }
        EXPECT_EQ(got->size(), n);
        for (const auto& m : *got) {
            EXPECT_EQ(m.size, uint64_t(m.uid) * 10);
            EXPECT_EQ(m.flags.size(), 1u);
        }
        return got->size();
    }

    // A memory_backend that can hold up the next open of the mailbox "X"
    // (after it has read it, until `go`) and refuse an append after a
    // second's pause: the races of the server review (an open against a
    // DELETE, MULTIAPPEND against a refresh). The gate is shared with the
    // test; the backend has no watcher, and a revision when Revisions. Every
    // wait on it, the backend's and the test's, is for a step that comes:
    // its 30 s is a net (RULES, tests under load), not a measure
    struct Gate {
        std::mutex m;
        std::condition_variable cv;
        bool hold_open = false;    // the next open of "X" waits for go
        bool opening = false;      // that open has read the mailbox and waits
        bool go = false;
        int fail_append = 0;       // the append to refuse (1: the next), 0: none
        bool hold_refusal = false; // the refusal waits for refuse (else a second)
        bool refuse = false;
        bool hold_append = false;  // the next append, once made, waits for release
        bool release = false;
        bool hold_remove = false;  // the next remove waits for release, before it removes
        bool removing = false;     // that remove waits
        int throw_on_list = 0;        // mailboxes() throws (a backend's defect): 1 a std::exception, 2 another type
        int lists = 0;                // the mailboxes() calls made
        int throw_on_list_from = 0;   // mailboxes() throws a std::exception from this call on (1: the next), 0: never
        std::string noselect;         // a name mailboxes() lists as \Noselect too
        int remove_errno = 0;         // remove fails with the backend's own error (io::error of this errno), 0: as the mail does
        bool remove_first = false;    // ... after removing the mailbox (a folder gone, something left over)
        int throw_on_revision = 0;    // revision() throws, as throw_on_list
        int throw_on_append = 0;      // the append to throw on (1: the next), before it appends
        bool throw_after_store = false;  // the next store stores, then throws
        bool hold_store = false;   // the next store waits for release, before it stores
        bool storing = false;      // that store waits
        bool hold_validity = false;  // the next uid_validity of "X", once read, waits for release
        bool validity_read = false;  // that read waits
        bool strip_validity = false; // the appends' results give no UIDVALIDITY (a backend that gives none)
        bool fail_validity = false;  // the next uid_validity of "X" refused
        int appended = 0;          // the appends made
    };

    // A result's UIDVALIDITY taken out (a template: the field is new, and
    // this file compiles against the code before it too)
    template<class Result>
    void strip_uid_validity(Result& r) {
        if constexpr (requires { r.uid_validity; }) {
            r.uid_validity = 0;
        }
    }

    // Copy: the backend's copy (memory_backend's) forwarded, else none (the
    // read and append of imap::backend). Check: the expunge that
    // takes a UIDVALIDITY, else only the one without (a backend that
    // checks none)
    template<bool Revisions = true, bool Copy = true, bool Check = true>
    struct GatedMail {
        using families = sgcl::families<net::family::imap_backend>;   // DESIGN 783: a store of the program's declares the family
        net::imap::memory_backend mail;
        tracked_ptr<Gate> gate;   // the test's, shared with the server's copies of the backend

        bool authenticate(sgcl::string_view u, sgcl::string_view p) const {
            return mail.authenticate(u, p);
        }
        auto mailboxes(sgcl::string_view u) const {
            int fail = 0;
            std::string noselect;
            {
                std::lock_guard<std::mutex> g(gate->m);
                fail = gate->throw_on_list;
                ++gate->lists;
                if (gate->throw_on_list_from && gate->lists >= gate->throw_on_list_from) {
                    fail = 1;
                }
                noselect = gate->noselect;
            }
            if (fail == 1) {
                throw std::runtime_error("the backend broke");
            }
            if (fail == 2) {
                throw 42;   // not a std::exception: past the command's own catch
            }
            auto list = mail.mailboxes(u);
            if (list && !noselect.empty()) {
                net::imap::list_entry e;
                e.name = sgcl::string(noselect);
                e.attributes.push_back(sgcl::string("\\Noselect"));
                list->push_back(e);
            }
            return list;
        }
        auto create(sgcl::string_view u, const sgcl::string& n, const sgcl::string& special_use) const {
            return mail.create(u, n, special_use);
        }
        auto remove(sgcl::string_view u, sgcl::string_view n) const {
            {
                std::unique_lock<std::mutex> g(gate->m);
                if (gate->hold_remove) {
                    gate->hold_remove = false;
                    gate->removing = true;
                    gate->cv.notify_all();
                    gate->cv.wait_for(g, 30s, [&] { return gate->release; });
                }
            }
            int own = 0;
            bool first = false;
            {
                std::lock_guard<std::mutex> g(gate->m);
                own = gate->remove_errno;
                first = gate->remove_first;
            }
            if (own) {
                if (first) {
                    (void)mail.remove(u, n);
                }
                return decltype(mail.remove(u, n))(sgcl::unexpected(io::error(sgcl::error_code(own, std::system_category()), "delete", sgcl::string(n))));
            }
            return mail.remove(u, n);
        }
        auto rename(sgcl::string_view u, sgcl::string_view from, const sgcl::string& to) const {
            return mail.rename(u, from, to);
        }
        auto subscribe(sgcl::string_view u, const sgcl::string& n, bool on) const {
            return mail.subscribe(u, n, on);
        }
        auto open(sgcl::string_view u, sgcl::string_view n) const {
            auto c = mail.open(u, n);
            std::unique_lock<std::mutex> g(gate->m);
            if (gate->hold_open && n == "X") {
                gate->hold_open = false;
                gate->opening = true;
                gate->cv.notify_all();
                gate->cv.wait_for(g, 30s, [&] { return gate->go; });
            }
            return c;
        }
        uint64_t revision(sgcl::string_view u, sgcl::string_view n) const
            requires Revisions
        {
            int fail = 0;
            {
                std::lock_guard<std::mutex> g(gate->m);
                fail = gate->throw_on_revision;
            }
            if (fail == 1) {
                throw std::runtime_error("the backend broke");
            }
            if (fail == 2) {
                throw 42;
            }
            return mail.revision(u, n);
        }
        auto uid_validity(sgcl::string_view u, sgcl::string_view n) const {
            auto v = mail.uid_validity(u, n);
            std::unique_lock<std::mutex> g(gate->m);
            if (gate->fail_validity && n == "X") {
                gate->fail_validity = false;
                v = sgcl::unexpected(d::imap_error(imap::errc::cannot, "uid_validity", sgcl::string(n)));
            }
            if (gate->hold_validity && n == "X") {
                gate->hold_validity = false;
                gate->validity_read = true;
                gate->cv.notify_all();
                gate->cv.wait_for(g, 30s, [&] { return gate->release; });
            }
            return v;
        }
        auto read(sgcl::string_view u, sgcl::string_view n, uint32_t uid) const {
            return mail.read(u, n, uid);
        }
        sgcl::expected<net::imap::stored_message, io::error> append(sgcl::string_view u, sgcl::string_view n, const sgcl::string& message,
                                                                    const sgcl::vector<sgcl::string>& flags, const time::datetime& date) const {
            bool refuse = false, held = false, broke = false;
            {
                std::unique_lock<std::mutex> g(gate->m);
                broke = gate->throw_on_append > 0 && --gate->throw_on_append == 0;
            }
            if (broke) {
                throw std::runtime_error("the backend broke");
            }
            {
                std::unique_lock<std::mutex> g(gate->m);
                refuse = gate->fail_append > 0 && --gate->fail_append == 0;
                held = refuse && gate->hold_refusal;
                if (held) {
                    gate->cv.wait_for(g, 30s, [&] { return gate->refuse; });
                }
            }
            if (refuse) {
                if (!held) {
                    std::this_thread::sleep_for(1s);   // an idling session's poll (200 ms) reads the first one meanwhile
                }
                return sgcl::unexpected(d::imap_error(imap::errc::cannot, "append", sgcl::string(n)));
            }
            auto r = mail.append(u, n, message, flags, date);
            std::unique_lock<std::mutex> g(gate->m);
            if (r && gate->strip_validity) {
                strip_uid_validity(*r);
            }
            ++gate->appended;
            gate->cv.notify_all();
            if (gate->hold_append) {
                gate->hold_append = false;
                gate->cv.wait_for(g, 30s, [&] { return gate->release; });
            }
            return r;
        }
        void hold_store() const {
            std::unique_lock<std::mutex> g(gate->m);
            if (gate->hold_store) {
                gate->hold_store = false;
                gate->storing = true;
                gate->cv.notify_all();
                gate->cv.wait_for(g, 30s, [&] { return gate->release; });
            }
        }
        // a store made, then a throw (a backend that broke after its change)
        template<class Result>
        Result after_store(Result r) const {
            bool broke = false;
            {
                std::lock_guard<std::mutex> g(gate->m);
                broke = gate->throw_after_store;
                gate->throw_after_store = false;
            }
            if (broke) {
                throw std::runtime_error("the backend broke after storing");
            }
            return r;
        }
        auto store(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<net::imap::flag_update>& changes) const {
            hold_store();
            return after_store(mail.store(u, n, changes));
        }
        // the UIDVALIDITY the server asks for passed on where the backend
        // takes one (a template, as expunge below)
        template<class Mail = net::imap::memory_backend>
        auto store(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<net::imap::flag_update>& changes, uint32_t uid_validity) const {
            hold_store();
            const Mail& m = mail;
            if constexpr (requires { m.store(u, n, changes, uid_validity); }) {
                return after_store(m.store(u, n, changes, uid_validity));
            } else {
                (void)uid_validity;
                return after_store(m.store(u, n, changes));
            }
        }
        auto copy(sgcl::string_view u, sgcl::string_view from, const sgcl::vector<uint32_t>& uids, sgcl::string_view to) const
            requires Copy
        {
            return mail.copy(u, from, uids, to);
        }
        template<class Mail = net::imap::memory_backend>
        auto copy(sgcl::string_view u, sgcl::string_view from, const sgcl::vector<uint32_t>& uids, sgcl::string_view to, uint32_t uid_validity) const
            requires Copy
        {
            const Mail& m = mail;
            if constexpr (requires { m.copy(u, from, uids, to, uid_validity); }) {
                return m.copy(u, from, uids, to, uid_validity);
            } else {
                (void)uid_validity;
                return m.copy(u, from, uids, to);
            }
        }
        auto expunge(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<uint32_t>& uids) const {
            return mail.expunge(u, n, uids);
        }
        // the UIDVALIDITY the server asks for passed on where the backend
        // takes one (a template, so that it compiles against a backend
        // without it too: the branch not taken is not instantiated)
        template<class Mail = net::imap::memory_backend>
        auto expunge(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<uint32_t>& uids, uint32_t uid_validity) const
            requires Check
        {
            const Mail& m = mail;
            if constexpr (requires { m.expunge(u, n, uids, uid_validity); }) {
                return m.expunge(u, n, uids, uid_validity);
            } else {
                (void)uid_validity;
                return m.expunge(u, n, uids);
            }
        }
    };
}

// --- the server ----------------------------------------------------------------

// net-imap 1: before the login a command of lines that each end in an
// empty literal grew without an end
TEST(ImapHardening, ServerCapsAWholeCommandBeforeLogin) {
    Server s(standard_mail());
    Raw c(s.port);
    c.line();
    const std::string chunk = std::string(60000, 'x') + "{0+}\r\n";
    c.send("A1 LOGIN x{0+}\r\n");
    // 240 KB at most, past twice max_command_bytes: sent a chunk at a time
    // and stopped at the BYE (a close with our bytes unread may reset the
    // connection, and a reset may drop the BYE not yet read)
    std::string r = "<timeout>";
    for (int i = 0; i < 4 && r == "<timeout>"; ++i) {
        c.send(chunk);
        r = c.line(100ms);
    }
    if (r == "<timeout>") {
        r = c.line();
    }
    EXPECT_TRUE(contains(r, "* BYE [TOOBIG]")) << r;
    EXPECT_EQ(c.line(), "<eof>");
}

// net-imap 1: a literal before the login could be 64 MB
TEST(ImapHardening, ServerLiteralBeforeLoginIsAtMostACommandLine) {
    Server s(standard_mail());
    Raw c(s.port);
    c.line();
    c.send("A1 LOGIN alice {100000}\r\n");   // synchronizing: no "+" for it
    std::string r = c.line();
    EXPECT_TRUE(contains(r, "A1 BAD [TOOBIG]")) << r;
    // logged in, the same literal is taken (64 MiB by default)
    std::string ok = c.cmd("A2", "LOGIN alice secret");
    ASSERT_TRUE(contains(ok, "A2 OK")) << ok;
    c.send("A3 APPEND INBOX {100000}\r\n");
    r = c.line();
    EXPECT_TRUE(contains(r, "+ ")) << r;
    c.send(std::string(100000, 'm') + "\r\n");
    r = c.until("A3");
    EXPECT_TRUE(contains(r, "A3 OK")) << r;
}

// From the server review: with max_literal_bytes below max_command_bytes,
// a client not logged in was let send a larger literal than one logged in
// (the first P9 commits; the code before P9 passes)
TEST(ImapHardening, ServerLiteralBeforeLoginIsAtMostTheLiteralLimit) {
    Server s(standard_mail(), false, [](imap::server& srv) { srv.max_literal_bytes = 100; });
    Raw c(s.port);
    c.line();
    c.send("A1 LOGIN alice {200}\r\n");   // within max_command_bytes, past max_literal_bytes
    std::string r = c.line();
    EXPECT_TRUE(contains(r, "A1 BAD [TOOBIG]")) << r;
}

TEST(ImapHardening, ServerCapsAWholeCommandAfterLogin) {
    Server s(standard_mail(), false, [](imap::server& srv) { srv.max_literal_bytes = size_t(1) << 20; });
    Raw c(s.port);
    c.login();
    const std::string chunk = std::string(60000, 'x') + "{0+}\r\n";
    c.send("A2 SEARCH TEXT {0+}\r\n");
    // 1.2 MB of lines at most, past max_literal + max_command: a chunk at a
    // time, stopped at the BYE (as above)
    std::string r = "<timeout>";
    for (int i = 0; i < 20 && r == "<timeout>"; ++i) {
        c.send(chunk);
        r = c.line(100ms);
    }
    if (r == "<timeout>") {
        r = c.line();
    }
    EXPECT_TRUE(contains(r, "* BYE [TOOBIG]")) << r;
}

// group (h): a server's connections had no limit by default
TEST(ImapHardening, ServerDefaultConnectionLimit) {
    imap::server srv;
    EXPECT_EQ(srv.max_connections, 1000u);
}

// net-imap 3: a recursion at each wildcard tried every split (exponential
// in the wildcards) and gave up past 64 of them
TEST(ImapHardening, ListPatternMatchesWithoutBacktracking) {
    // 65 "%" each before a "/": the old matcher gave up past 64 wildcards
    EXPECT_TRUE(d::Session::pattern_match(repeat("%/", 65), std::string(65, '/')));
    EXPECT_TRUE(d::Session::pattern_match("*", ""));
    EXPECT_TRUE(d::Session::pattern_match("%", "INBOX"));
    EXPECT_FALSE(d::Session::pattern_match("%", "a/b"));
    EXPECT_TRUE(d::Session::pattern_match("a/%", "a/b"));
    EXPECT_FALSE(d::Session::pattern_match("a/%", "a/b/c"));
    EXPECT_TRUE(d::Session::pattern_match("a/*", "a/b/c"));
    EXPECT_TRUE(d::Session::pattern_match("*c", "a/b/c"));
    EXPECT_TRUE(d::Session::pattern_match("%*%", "a/b"));
    EXPECT_FALSE(d::Session::pattern_match("abc", "ab"));
    EXPECT_FALSE(d::Session::pattern_match("ab", "abc"));
    EXPECT_TRUE(d::Session::pattern_match("a%c", "abbbc"));
    EXPECT_FALSE(d::Session::pattern_match("a%c", "ab/bc"));
    EXPECT_TRUE(d::Session::pattern_match("", ""));
    EXPECT_FALSE(d::Session::pattern_match("", "a"));
    // a name of 1000 characters, patterns of 60 wildcards: the backtracking
    // matcher's work is exponential in the wildcards (it never ends here),
    // the matcher's linear; the limit is a net (RULES, tests under
    // load) that only the exponential one reaches, not a measure
    struct Result {
        bool spread = true;
        bool run = true;
    };
    tracked_ptr result = make_tracked<Result>();
    const bool done = finishes_within(
        [result, name = std::string(1000, 'a'), spread = repeat("a%", 60) + "z", run = repeat("%*", 30) + "z"] {
            result->spread = d::Session::pattern_match(spread, name);
            result->run = d::Session::pattern_match(run, name);
        },
        std::chrono::duration_cast<std::chrono::milliseconds>(test_wait::hang_net()));
    ASSERT_TRUE(done) << "LIST pattern matching did not finish";
    EXPECT_FALSE(result->spread);
    EXPECT_FALSE(result->run);
    EXPECT_TRUE(d::Session::pattern_match(repeat("a%", 60), std::string(1000, 'a')));
}

// net-imap 6: prune, build and the writing of THREAD went down the tree by
// recursion, cut off at 5000 levels: the deeper messages were left out
TEST(ImapHardening, ThreadReferencesThousandsDeep) {
    // six messages, each one's References a chain of 1000 ids hanging under
    // the message before: a tree about 6000 deep
    std::vector<d::SortInfo> infos(6);
    for (size_t i = 0; i < infos.size(); ++i) {
        infos[i].message_id = "<m" + std::to_string(i) + "@x>";
        if (i) {
            infos[i].references.push_back("<m" + std::to_string(i - 1) + "@x>");
        }
        for (int k = 0; k < 999; ++k) {
            infos[i].references.push_back("<r" + std::to_string(i) + "-" + std::to_string(k) + "@x>");
        }
    }
    std::vector<d::SortItem> items;
    for (size_t i = 0; i < infos.size(); ++i) {
        items.push_back(d::SortItem{uint32_t(i + 1), uint32_t(101 + i), 0, d::DateTime{}, &infos[i]});
    }
    auto roots = d::thread_references(items);
    std::string out;
    for (const auto& r : roots) {
        d::put_thread(out, *r, items, true);
    }
    EXPECT_EQ(out, "(101 102 103 104 105 106)");
}

TEST(ImapHardening, ThreadWrittenWholeAtAnyDepth) {
    // a comb 10 000 deep: each node a message with a leaf and the next node
    const size_t depth = 10000;
    std::vector<d::SortInfo> infos(2 * depth);
    std::vector<d::SortItem> items;
    for (size_t i = 0; i < infos.size(); ++i) {
        items.push_back(d::SortItem{uint32_t(i + 1), uint32_t(i + 1), 0, d::DateTime{}, &infos[i]});
    }
    auto root = std::make_unique<d::ThreadNode>();
    d::ThreadNode* cur = root.get();
    for (size_t i = 0; i < depth; ++i) {
        cur->item = int(2 * i);
        auto leaf = std::make_unique<d::ThreadNode>();
        leaf->item = int(2 * i + 1);
        cur->children.push_back(std::move(leaf));
        if (i + 1 < depth) {
            auto next = std::make_unique<d::ThreadNode>();
            d::ThreadNode* n = next.get();
            cur->children.push_back(std::move(next));
            cur = n;
        }
    }
    std::string out;
    d::put_thread(out, *root, items, true);
    size_t numbers = 0, open = 0, close = 0;
    bool in_number = false;
    for (char ch : out) {
        open += ch == '(';
        close += ch == ')';
        const bool digit = ch >= '0' && ch <= '9';
        numbers += digit && !in_number;
        in_number = digit;
    }
    EXPECT_EQ(numbers, 2 * depth);   // every message written
    EXPECT_EQ(open, close);
    EXPECT_EQ(out.substr(0, 9), "(1 (2)(3 ");
}

// A tree taken apart with no recursion: 200 000 deep on a thread of 512 KB
// of stack (the recursive destructor before the repair ends the process)
TEST(ImapHardening, ThreadNodeEndsOnASmallStack) {
    bool done = false;
    std::thread t([&done] {
        auto root = std::make_unique<d::ThreadNode>();
        d::ThreadNode* cur = root.get();
        for (int i = 0; i < 200000; ++i) {
            auto next = std::make_unique<d::ThreadNode>();
            d::ThreadNode* n = next.get();
            cur->children.push_back(std::move(next));
            cur = n;
        }
        root.reset();
        done = true;
    });
    t.join();
    EXPECT_TRUE(done);
}

namespace {
    // THREAD=REFERENCES over infos (seq i + 1, uid 101 + i), every thread
    // written with UIDs
    std::string thread_of(const std::vector<d::SortInfo>& infos) {
        std::vector<d::SortItem> items;
        for (size_t i = 0; i < infos.size(); ++i) {
            items.push_back(d::SortItem{uint32_t(i + 1), uint32_t(101 + i), 0, d::DateTime{}, &infos[i]});
        }
        auto roots = d::thread_references(items);
        std::string out;
        for (const auto& r : roots) {
            d::put_thread(out, *r, items, true);
        }
        return out;
    }

    d::SortInfo thread_info(std::string id, std::vector<std::string> refs, std::string subject, bool reply, int64_t sent) {
        d::SortInfo info;
        info.message_id = std::move(id);
        info.references = std::move(refs);
        info.subject = std::move(subject);
        info.reply = reply;
        info.sent.unix_seconds = sent;
        return info;
    }
}

// Two root dummies of one base subject merged (RFC 5256 §3 (E)): the
// children of the second moved into the first left it holding empty
// pointers, which the iterative ~ThreadNode of the first P9 commits read
// (the process ends there; the code before P9 passes)
TEST(ImapHardening, ThreadMergesTwoDummiesOfOneSubject) {
    std::vector<d::SortInfo> infos;
    infos.push_back(thread_info("<m0@x>", {"<x@x>"}, "s", true, 1));
    infos.push_back(thread_info("<m1@x>", {"<x@x>"}, "s", true, 2));
    infos.push_back(thread_info("<m2@x>", {"<y@x>"}, "s", true, 3));
    infos.push_back(thread_info("<m3@x>", {"<y@x>"}, "s", true, 4));
    EXPECT_EQ(thread_of(infos), "((101)(102)(103)(104))");
}

// A reply dated before its original, with no References between them: the
// original (not a reply) holds the subject and was placed at the reply's
// turn, then read again through its moved-out pointer at its own (the
// process ends there, before P9 as well)
TEST(ImapHardening, ThreadReplyBeforeItsOriginal) {
    std::vector<d::SortInfo> infos;
    infos.push_back(thread_info("<a@x>", {}, "s", true, 1));
    infos.push_back(thread_info("<b@x>", {}, "s", false, 2));
    EXPECT_EQ(thread_of(infos), "(102 101)");
}

// The loop check before each link walked from the parent up to its root
// (the first P9 commits), or down the child's subtree (before P9): a chain
// of n dummies moved, one container at a time, under the end of another
// chain n deep costs n each way, n² in all
TEST(ImapHardening, ThreadLinksAreNotQuadratic) {
    // chain B: b1 .. bn above message mb; chain A: a1 .. an above ma; then
    // n messages, the k-th taking a_k's id and replying to bn
    auto mail = [](size_t n) {
        std::vector<d::SortInfo> infos;
        std::vector<std::string> b, a;
        for (size_t k = 1; k <= n; ++k) {
            b.push_back("<b" + std::to_string(k) + "@x>");
            a.push_back("<a" + std::to_string(k) + "@x>");
        }
        infos.push_back(thread_info("<mb@x>", b, "", false, 0));
        infos.push_back(thread_info("<ma@x>", a, "", false, 0));
        for (size_t k = 1; k <= n; ++k) {
            infos.push_back(thread_info(a[k - 1], {b.back()}, "", false, 0));
        }
        return infos;
    };
    // what it makes: bn holds mb, a1 .. a(n-1) and an above ma
    EXPECT_EQ(thread_of(mail(2)), "((101)(103)(104 102))");
    EXPECT_LINEAR([&](size_t n) { return mail(n); },
                  [](const std::vector<d::SortInfo>& infos) { return thread_of(infos).size(); },
                  linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
    // and the plain chain: each message's References the one before and
    // 999 ids more, the tree as deep as the mail
    EXPECT_LINEAR(
        [](size_t n) {
            std::vector<d::SortInfo> infos(n / 1000 + 1);
            for (size_t i = 0; i < infos.size(); ++i) {
                infos[i].message_id = "<m" + std::to_string(i) + "@x>";
                if (i) {
                    infos[i].references.push_back("<m" + std::to_string(i - 1) + "@x>");
                }
                for (int k = 0; k < 999; ++k) {
                    infos[i].references.push_back("<r" + std::to_string(i) + "-" + std::to_string(k) + "@x>");
                }
            }
            return infos;
        },
        [](const std::vector<d::SortInfo>& infos) { return thread_of(infos).size(); },
        linearity::Options{.n = 16000, .max_n = size_t(1) << 20});
}

// net-imap 6 through the server: a worker's stack is 512 KB (the recursion
// before the repair ends the process there)
TEST(ImapHardening, ServerThreadOfDeepReferences) {
    auto mail = standard_mail();
    for (int i = 0; i < 6; ++i) {
        std::string refs = i ? "<m" + std::to_string(i - 1) + "@x>" : std::string();
        for (int k = 0; k < 999; ++k) {
            refs += " <r" + std::to_string(i) + "-" + std::to_string(k) + "@x>";
        }
        mail.append("alice", "INBOX", sgcl::string("Message-ID: <m" + std::to_string(i) + "@x>\r\nReferences: " + refs + "\r\nSubject: deep\r\n\r\nx\r\n"));
    }
    Server s(mail);
    Raw c(s.port);
    c.login();
    c.cmd("A2", "SELECT INBOX");
    const std::string r = c.cmd("A3", "UID THREAD REFERENCES UTF-8 ALL");
    EXPECT_TRUE(contains(r, "* THREAD (1 2 3 4 5 6)")) << r.substr(0, 300);
    EXPECT_TRUE(contains(r, "A3 OK")) << r.substr(0, 300);
}

// net-imap 7: an unknown transfer encoding erased the answers before it
TEST(ImapHardening, FetchBinaryUnknownEncodingKeepsWhatCameBefore) {
    auto mail = standard_mail();
    mail.append("alice", "INBOX", "Subject: plain\r\n\r\nhello\r\n");
    mail.append("alice", "INBOX", "Subject: odd\r\nContent-Transfer-Encoding: x-uue\r\n\r\nbegin 644 x\r\n");
    Server s(mail);
    Raw c(s.port);
    c.login();
    c.cmd("A2", "SELECT INBOX");
    c.send("A3 NOOP\r\nA4 FETCH 1:2 BINARY[1]\r\n");   // pipelined: one write for both answers
    const std::string r = c.until("A4");
    EXPECT_TRUE(contains(r, "A3 OK")) << r;
    EXPECT_TRUE(contains(r, "* 1 FETCH (")) << r;
    EXPECT_FALSE(contains(r, "* 2 FETCH (")) << r;
    EXPECT_TRUE(contains(r, "A4 NO [UNKNOWN-CTE]")) << r;
    EXPECT_TRUE(contains(c.cmd("A5", "NOOP"), "A5 OK"));   // the connection goes on
}

// net-imap 10: a MULTIAPPEND whose second message failed kept the first
TEST(ImapHardening, MultiappendIsAllOrNothing) {
    auto mail = standard_mail();
    mail.set_quota("alice", 0, 1);
    Server s(mail);
    Raw c(s.port);
    c.login();
    c.send("A2 APPEND INBOX {1+}\r\na {1+}\r\nb\r\n");
    std::string r = c.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO [OVERQUOTA]")) << r;
    r = c.cmd("A3", "STATUS INBOX (MESSAGES)");
    EXPECT_TRUE(contains(r, "(MESSAGES 0)")) << r;
    // one message alone fits
    c.send("A4 APPEND INBOX {1+}\r\na\r\n");
    r = c.until("A4");
    EXPECT_TRUE(contains(r, "A4 OK")) << r;
    r = c.cmd("A5", "STATUS INBOX (MESSAGES)");
    EXPECT_TRUE(contains(r, "(MESSAGES 1)")) << r;
}

// From the server review: hub_of reads the backend outside the server's
// lock (P9), and a DELETE and CREATE landing in that window left the
// session a hub of the mailbox that was gone (the first P9 commits: two
// messages shown where the new mailbox has one). It needs two workers (the
// held open keeps one)
TEST(ImapHardening, ServerOpenOvertakenByADeleteReadsAgain) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    ASSERT_TRUE(mail.append("alice", "X", message("two")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    Raw a(s.port);
    a.login();
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_open = true;
    }
    a.send("A2 SELECT X\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->opening; }));
    }
    // the mailbox read by A's open: given a message (kept for A's hub, the
    // mailbox having none), deleted, made again with one message: the
    // message given before the read A makes again is not that mailbox's
    // (the fix-ups of 396ebb50f showed it, a phantom UID 3)
    Raw b(s.port);
    b.login();
    b.send("B1 APPEND X {1+}\r\nz\r\n");
    std::string r = b.until("B1");
    EXPECT_TRUE(contains(r, "B1 OK")) << r;
    r = b.cmd("B2", "DELETE X");
    EXPECT_TRUE(contains(r, "B2 OK")) << r;
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("new")));
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->go = true;
        gate->cv.notify_all();
    }
    r = a.until("A2");
    EXPECT_TRUE(contains(r, "* 1 EXISTS")) << r;
    EXPECT_FALSE(contains(r, "* 2 EXISTS")) << r;
    EXPECT_TRUE(contains(r, "A2 OK")) << r;
}

// Residual race 1 of P9 (the owner's ruling 2026-10-10): an APPEND whose
// message went into X, X deleted and made again before the APPEND told the
// hub: the hub of the new X was told of a message it does not have (a
// phantom UID 2, and an APPENDUID naming the new X). It needs two workers
// (the held append keeps one). On the old code the phantom stays because
// the old X's revision before the append and the new X's after it are
// equal here (one message each way), so the hub was settled, not read
// again: keep the mailboxes' sizes as they are
TEST(ImapHardening, AppendOvertakenByADeleteAndCreateTellsNoHub) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_append = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\nz\r\n");   // into the old X, then held
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    Raw b(s.port);
    b.login();
    std::string r = b.cmd("B2", "DELETE X");
    EXPECT_TRUE(contains(r, "B2 OK")) << r;
    r = b.cmd("B3", "CREATE X");
    EXPECT_TRUE(contains(r, "B3 OK")) << r;
    ASSERT_TRUE(mail.append("alice", "X", message("new")));   // UID 1 of the new X
    Raw c(s.port);
    c.login();
    r = c.cmd("C2", "SELECT X");
    EXPECT_TRUE(contains(r, "* 1 EXISTS")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 OK")) << r;            // it took effect before the DELETE
    EXPECT_FALSE(contains(r, "APPENDUID")) << r;       // no UIDVALIDITY names the mailbox written into
    r = c.cmd("C3", "NOOP");
    EXPECT_FALSE(contains(r, "* 2 EXISTS")) << r;
    r = c.cmd("C4", "UID SEARCH ALL");
    EXPECT_TRUE(contains(r, "* SEARCH 1\n")) << r;
}

// From the review of the race-1 follow-up: a CREATE of a name that failed
// (it exists) moved the name's generation all the same, and a MULTIAPPEND
// running then stopped half-way, NO [UNAVAILABLE], its first message left
// in. It needs two workers (the held append keeps one)
TEST(ImapHardening, MultiappendNotStoppedByAFailedCreate) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_append = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    Raw b(s.port);
    b.login();
    std::string r = b.cmd("B2", "CREATE X");
    EXPECT_TRUE(contains(r, "B2 NO")) << r;   // it exists
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 OK")) << r;
    EXPECT_TRUE(contains(r, "APPENDUID")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 2u);
}

// From the review of the race-1 follow-up: a STORE of a session with the
// mailbox selected, while a DELETE of it runs, went to the backend by the
// name (a CREATE right after would have had it change the new mailbox);
// now it waits for no backend and answers NO [UNAVAILABLE]. It needs two
// workers (the held remove keeps one)
TEST(ImapHardening, SelectedWritesWaitOutADelete) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_remove = true;
    }
    Raw b(s.port);
    b.login();
    b.send("B2 DELETE X\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->removing; }));
    }
    r = a.cmd("A3", "STORE 1 +FLAGS (\\Flagged)");
    EXPECT_TRUE(contains(r, "A3 NO [UNAVAILABLE]")) << r;
    // a MOVE copies nothing it could not then expunge
    r = a.cmd("A5", "MOVE 1 INBOX");
    EXPECT_FALSE(contains(r, "A3 OK")) << r;   // one answer to the STORE (a second would be read here)
    EXPECT_TRUE(contains(r, "A5 NO [UNAVAILABLE]")) << r;
    auto inbox = mail.open("alice", "INBOX");
    ASSERT_TRUE(inbox);
    EXPECT_EQ(inbox->messages.size(), 0u);
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    r = b.until("B2");
    EXPECT_TRUE(contains(r, "B2 OK")) << r;
    r = a.cmd("A4", "FETCH 1 FLAGS");
    EXPECT_TRUE(contains(r, "* BYE [NONEXISTENT]")) << r;
    EXPECT_FALSE(contains(r, "A3 OK")) << r;   // one answer to the STORE
    EXPECT_FALSE(contains(r, "A5 OK")) << r;   // and to the MOVE
}

// Residual race 2 of P9 (the owner's ruling 2026-10-10): a change from
// outside the server (here a delivery with no watcher to tell the server)
// landing between the revision the server read before a STORE and the
// backend's store was settled over: the hub took the backend's revision
// after the store as its own and never read the delivery. The backend now
// gives the revision just before and just after its change. It needs two
// workers (the held store keeps one)
TEST(ImapHardening, StoreNextToAnOutsideChangeMissesNothing) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "* 1 EXISTS")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_store = true;
    }
    a.send("A3 STORE 1 +FLAGS (\\Seen)\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->storing; }));
    }
    ASSERT_TRUE(mail.append("alice", "X", message("outside")));   // no watcher: only the revision says it came
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    r = a.until("A3");
    EXPECT_TRUE(contains(r, "A3 OK")) << r;
    r += a.cmd("A4", "NOOP");
    EXPECT_TRUE(contains(r, "* 2 EXISTS")) << r;
}

// The rollback window of P9 (the owner's ruling 2026-10-10): a MULTIAPPEND
// refused half-way expunges what it appended by the name; when another
// program deleted and made the mailbox again meanwhile (the server does not
// know), that took the new mailbox's messages of those UIDs. The backend's
// expunge now checks the UIDVALIDITY the server read before the appends.
// It needs two workers (the held refusal keeps one)
TEST(ImapHardening, MultiappendRollbackSparesAMailboxMadeAgain) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));   // UID 1; the MULTIAPPEND's first is UID 2
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->fail_append = 2;
        gate->hold_refusal = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    // another program: X deleted and made again, two messages in it (UIDs 1, 2)
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("new1")));
    ASSERT_TRUE(mail.append("alice", "X", message("new2")));
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->refuse = true;
        gate->cv.notify_all();
    }
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 2u);   // UID 2 of the new X not taken
}

// The expunge the server makes for a selected mailbox names the hub's
// UIDVALIDITY: a source made again by another program keeps its messages,
// the MOVE ends with BYE and gives no COPYUID of UIDs that were not its
// (f9ede2c4a wrote one). GatedMail: a backend without a watcher, so that
// the server does not see the change (memory_backend's watcher would kill
// the hub first). The copy names the source's UIDVALIDITY too: the target
// gets nothing (before, a copy of the new mailbox's message of that UID)
TEST(ImapHardening, MoveFromAMailboxMadeAgainTakesNothing) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    // another program: X deleted and made again, a message of its own as UID 1
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs")));
    r = a.cmd("A3", "MOVE 1 INBOX");
    EXPECT_TRUE(contains(r, "* BYE [NONEXISTENT]")) << r;
    EXPECT_FALSE(contains(r, "COPYUID")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 1u);   // its message not expunged
    auto inbox = mail.open("alice", "INBOX");
    ASSERT_TRUE(inbox);
    EXPECT_EQ(inbox->messages.size(), 0u);   // and not copied
}

// The owner's item 2026-10-10: a STORE of a session whose selected mailbox
// another program deleted and made again (the server does not know: no
// watcher) went to the backend by the name and flagged the new mailbox's
// message of that UID \Deleted, which the next EXPUNGE of anyone took. The
// store names the hub's UIDVALIDITY: refused, the session ends (BYE)
TEST(ImapHardening, StoreIntoAMailboxMadeAgainChangesNothing) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs")));   // UID 1 of the new X
    r = a.cmd("A3", "STORE 1 +FLAGS (\\Deleted)");
    EXPECT_TRUE(contains(r, "* BYE [NONEXISTENT]")) << r;
    EXPECT_FALSE(contains(r, "A3 OK")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    ASSERT_EQ(x->messages.size(), 1u);
    for (const auto& f : x->messages[0].flags) {
        EXPECT_FALSE(f == sgcl::string("\\Deleted"));   // the new X's message left as it was
    }
}

// The same for a COPY: it read the source by its name and copied the new
// mailbox's message of that UID. The copy names the source's UIDVALIDITY,
// through the backend's copy and through the server's own read and append
// (a backend without copy, checked against its open)
TEST(ImapHardening, CopyFromAMailboxMadeAgainCopiesNothing) {
    auto run = [](auto backend, imap::memory_backend mail) {
        Server s(imap::backend(std::move(backend)));   // a store of the test's as a temporary (DESIGN 783)
        Raw a(s.port);
        a.login();
        std::string r = a.cmd("A2", "SELECT X");
        ASSERT_TRUE(contains(r, "A2 OK")) << r;
        ASSERT_TRUE(mail.remove("alice", "X"));
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.append("alice", "X", message("theirs")));
        r = a.cmd("A3", "COPY 1 INBOX");
        EXPECT_TRUE(contains(r, "* BYE [NONEXISTENT]")) << r;
        EXPECT_FALSE(contains(r, "COPYUID")) << r;
        EXPECT_FALSE(contains(r, "A3 OK")) << r;
        auto inbox = mail.open("alice", "INBOX");
        ASSERT_TRUE(inbox);
        EXPECT_EQ(inbox->messages.size(), 0u);
    };
    {
        auto mail = standard_mail();
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.append("alice", "X", message("one")));
        run(GatedMail<true, true>{mail, make_tracked<Gate>()}, mail);
    }
    {
        auto mail = standard_mail();
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.append("alice", "X", message("one")));
        run(GatedMail<true, false>{mail, make_tracked<Gate>()}, mail);
    }
}

// A MULTIAPPEND whose mailbox another program deleted and made again
// between two of its appends: the first message went into the old
// mailbox, the second into the new one, and the answer was OK with an
// APPENDUID naming the new one for both. The backend's results carry the
// UIDVALIDITY each went into: as when the server's own DELETE comes
// between two appends, the APPEND stops, NO [UNAVAILABLE], the new mailbox
// holding none of it (its message taken out again; the first stays where
// it went). The held append keeps a worker; the test changes the backend
// itself
TEST(ImapHardening, MultiappendAcrossAMailboxMadeAgain) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_append = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO [UNAVAILABLE]")) << r;
    EXPECT_FALSE(contains(r, "APPENDUID")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 0u);   // the second message not left in the new X
}

// The same with a backend whose expunge checks no UIDVALIDITY: each
// mailbox's messages taken out by the name would take the old mailbox's
// UIDs from the new one (here its UID 2, a message of another program's);
// only the group of the UIDVALIDITY the name has now is taken out
TEST(ImapHardening, MultiappendAcrossAMailboxMadeAgainWithoutTheCheck) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));   // UID 1; the APPEND's first is UID 2
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<true, true, false>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_append = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs1")));   // UIDs 1 and 2 of the new X; the APPEND's second is UID 3
    ASSERT_TRUE(mail.append("alice", "X", message("theirs2")));
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO [UNAVAILABLE]")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    ASSERT_EQ(x->messages.size(), 2u);
    EXPECT_EQ(x->messages[0].uid, 1u);
    EXPECT_EQ(x->messages[1].uid, 2u);   // theirs2 kept, the APPEND's UID 3 taken out
}

// A MULTIAPPEND refused half-way, with a backend whose expunge checks no
// UIDVALIDITY, its mailbox made again by another program after its first
// message: the rollback expunged that message's UID by the name, from the
// new mailbox (here its UID 2, another program's message). The server now
// reads the UIDVALIDITY the name has and leaves the new mailbox alone. The
// held refusal keeps a worker; the test changes the backend itself
TEST(ImapHardening, MultiappendRollbackWithoutTheCheckSparesAMailboxMadeAgain) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));   // UID 1; the APPEND's first is UID 2
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<true, true, false>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->fail_append = 2;
        gate->hold_refusal = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs1")));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs2")));   // UID 2 of the new X
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->refuse = true;
        gate->cv.notify_all();
    }
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 2u);   // theirs2 not taken
}

// The same with a backend that gives no UIDVALIDITY in its appends'
// results either: the server read none before the first append for a
// backend whose expunge checks none (3a81659ae^), so the rollback expunged
// by the name. It now reads it for every MULTIAPPEND
TEST(ImapHardening, MultiappendRollbackWithoutAnyUidValiditySparesAMailboxMadeAgain) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));   // UID 1; the APPEND's first is UID 2
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<true, true, false>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->fail_append = 2;
        gate->hold_refusal = true;
        gate->strip_validity = true;
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs1")));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs2")));   // UID 2 of the new X
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->refuse = true;
        gate->cv.notify_all();
    }
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 2u);   // theirs2 not taken
}

// And when no UIDVALIDITY of the messages appended is known at all (the
// read before the first append refused, the results giving none): the
// rollback expunged by the name, a backend without the check through its
// expunge (3a81659ae), one with it through its expunge of 0, "any"
// (b6151d8eb); it now takes nothing out
TEST(ImapHardening, MultiappendRollbackOfUnknownUidValidityTakesNothing) {
    auto run = [](auto make, const char* kind) {
        auto mail = standard_mail();
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.append("alice", "X", message("one")));   // UID 1; the APPEND's first is UID 2
        tracked_ptr gate = make_tracked<Gate>();
        Server s(make(mail, gate));
        {
            std::lock_guard<std::mutex> g(gate->m);
            gate->fail_append = 2;
            gate->hold_refusal = true;
            gate->strip_validity = true;
            gate->fail_validity = true;
        }
        Raw a(s.port);
        a.login();
        a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
        {
            std::unique_lock<std::mutex> g(gate->m);
            ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; })) << kind;
        }
        ASSERT_TRUE(mail.remove("alice", "X"));
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.append("alice", "X", message("theirs1")));
        ASSERT_TRUE(mail.append("alice", "X", message("theirs2")));   // UID 2 of the new X
        {
            std::lock_guard<std::mutex> g(gate->m);
            gate->refuse = true;
            gate->cv.notify_all();
        }
        std::string r = a.until("A2");
        EXPECT_TRUE(contains(r, "A2 NO")) << kind << r;
        auto x = mail.open("alice", "X");
        ASSERT_TRUE(x);
        EXPECT_EQ(x->messages.size(), 2u) << kind;   // theirs2 not taken
    };
    run([](imap::memory_backend m, tracked_ptr<Gate> g) { return GatedMail<true, true, false>{m, g}; }, "without the check: ");
    run([](imap::memory_backend m, tracked_ptr<Gate> g) { return GatedMail<true, true, true>{m, g}; }, "with the check: ");
}

// A COPY or a MOVE through the server's own read and append (a backend
// without a copy) whose target another program deleted and made again
// between two of its appends: the copies went into two mailboxes and the
// answer was OK (a MOVE took the source's messages). Now NO [UNAVAILABLE],
// the new target holds none of them and a MOVE takes nothing from its
// source. The held append keeps a worker; the test changes the backend
// itself
TEST(ImapHardening, CopyAcrossATargetMadeAgain) {
    for (const bool move : {false, true}) {
        auto mail = standard_mail();
        ASSERT_TRUE(mail.create("alice", "S", ""));
        ASSERT_TRUE(mail.append("alice", "S", message("one")));
        ASSERT_TRUE(mail.append("alice", "S", message("two")));
        ASSERT_TRUE(mail.create("alice", "X", ""));
        tracked_ptr gate = make_tracked<Gate>();
        Server s(GatedMail<true, false>{mail, gate});
        Raw a(s.port);
        a.login();
        std::string r = a.cmd("A2", "SELECT S");
        ASSERT_TRUE(contains(r, "A2 OK")) << r;
        {
            std::lock_guard<std::mutex> g(gate->m);
            gate->hold_append = true;
        }
        a.send(move ? "A3 MOVE 1:2 X\r\n" : "A3 COPY 1:2 X\r\n");
        {
            std::unique_lock<std::mutex> g(gate->m);
            ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
        }
        ASSERT_TRUE(mail.remove("alice", "X"));
        ASSERT_TRUE(mail.create("alice", "X", ""));
        {
            std::lock_guard<std::mutex> g(gate->m);
            gate->release = true;
            gate->cv.notify_all();
        }
        r = a.until("A3");
        EXPECT_TRUE(contains(r, "A3 NO [UNAVAILABLE]")) << (move ? "MOVE " : "COPY ") << r;
        EXPECT_FALSE(contains(r, "COPYUID")) << r;
        auto x = mail.open("alice", "X");
        ASSERT_TRUE(x);
        EXPECT_EQ(x->messages.size(), 0u) << (move ? "MOVE" : "COPY");
        auto source = mail.open("alice", "S");
        ASSERT_TRUE(source);
        EXPECT_EQ(source->messages.size(), 2u) << (move ? "MOVE" : "COPY");
    }
}

// A COPY through the server's own read and append (a backend without a
// copy) whose second append is refused: the first copy stayed in the
// target, though the COPY answered NO (RFC 9051: the target restored)
TEST(ImapHardening, CopyByAppendsRefusedHalfWayLeavesNoCopy) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "S", ""));
    ASSERT_TRUE(mail.append("alice", "S", message("one")));
    ASSERT_TRUE(mail.append("alice", "S", message("two")));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<true, false>{mail, gate});
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT S");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->fail_append = 2;
        gate->hold_refusal = true;
        gate->refuse = true;   // refused at once
    }
    r = a.cmd("A3", "COPY 1:2 X");
    EXPECT_TRUE(contains(r, "A3 NO")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 0u);
}

// The rollback's own window: the UIDVALIDITY the server reads before the
// first append, the mailbox made again (by another program) right after
// that read, every message then appended into the new one and the last
// refused: the rollback named the old UIDVALIDITY, was refused, and left
// the new mailbox the messages appended before the refused one. Each
// result's UIDVALIDITY is expunged against now. The held read keeps a
// worker; the test changes the backend itself
TEST(ImapHardening, MultiappendRollbackAfterAMailboxMadeAgainBeforeIt) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->hold_validity = true;
        gate->fail_append = 2;
        gate->hold_refusal = true;
        gate->refuse = true;   // refused at once
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->validity_read; }));
    }
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("theirs")));   // UID 1 of the new X; the APPEND's first is UID 2
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->release = true;
        gate->cv.notify_all();
    }
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 1u);   // "theirs" alone: the APPEND's first taken out again
}

// A backend's std::exception in a command is that command's NO [SERVERBUG]:
// the session goes on (a guard of the per-command catch)
TEST(ImapHardening, CommandThatThrowsAnswersNoAndGoesOn) {
    auto mail = standard_mail();
    tracked_ptr gate = make_tracked<Gate>();
    gate->throw_on_list = 1;
    Server s(GatedMail<>{mail, gate}, false, [](imap::server& srv) { srv.on_error = [](const sgcl::string&) {}; });
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "LIST \"\" *");
    EXPECT_TRUE(contains(r, "A2 NO [SERVERBUG]")) << r;
    r = a.cmd("A3", "NOOP");
    EXPECT_TRUE(contains(r, "A3 OK")) << r;
}

// A session that ends on an exception no command catches (here a backend
// throwing what is not a std::exception; a std::out_of_range in
// read_command, outside every command, found it) answers BYE and closes
// its connection: the client sees the end, not a hang (the session's
// coroutine ended on the exception and nothing closed the connection). On
// the code before, the client waits out its 30 s and the server's close then
// waits for the stuck session: run it alone there
TEST(ImapHardening, SessionThatThrowsClosesItsConnection) {
    auto mail = standard_mail();
    tracked_ptr gate = make_tracked<Gate>();
    gate->throw_on_list = 2;
    Server s(GatedMail<>{mail, gate}, false, [](imap::server& srv) { srv.on_error = [](const sgcl::string&) {}; });
    Raw a(s.port);
    a.login();
    const auto start = std::chrono::steady_clock::now();
    a.send("A2 LIST \"\" *\r\n");
    std::string r = a.until("A2");
    EXPECT_TRUE(contains(r, "* BYE [SERVERBUG]")) << r;
    EXPECT_TRUE(contains(r, "<eof>")) << r;   // closed, not a timeout: the signal
    EXPECT_FALSE(contains(r, "<timeout>")) << r;
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
    // the server goes on: another connection is served
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->throw_on_list = 0;
    }
    Raw b(s.port);
    b.login();
    r = b.cmd("B2", "NOOP");
    EXPECT_TRUE(contains(r, "B2 OK")) << r;
}

// From the final review: LIST found each name, and each parent a name
// implies, by a pass over the names before it (quadratic in the
// mailboxes); now through a hash map
TEST(ImapHardening, ListOfManyMailboxesIsLinear) {
    EXPECT_LINEAR(
        [](size_t n) {
            auto mail = standard_mail();
            for (size_t i = 0; i < n; ++i) {
                (void)mail.create("alice", sgcl::string("m" + std::to_string(i) + "/c"), "");
            }
            return mail;
        },
        [](const imap::memory_backend& mail) {
            Server s(mail);
            Raw a(s.port);
            a.login();
            return a.cmd("A2", "LIST \"\" *").size();
        },
        linearity::Options{.n = 500, .min_seconds = 0.03, .max_n = size_t(1) << 15});
}

// From the final review: LIST-EXTENDED's patterns had no bound (a command
// of millions of them, each decoded again for each name and matched
// against every name); more than 100 is BAD [LIMIT], and a pattern given
// many times answers each name once
TEST(ImapHardening, ListPatternsBounded) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    Server s(mail);
    Raw a(s.port);
    a.login();
    auto patterns = [](size_t n) {
        std::string p = "(";
        for (size_t i = 0; i < n; ++i) {
            p += i ? " X" : "X";
        }
        return p + ")";
    };
    std::string r = a.cmd("A2", "LIST \"\" " + patterns(101));
    EXPECT_TRUE(contains(r, "A2 BAD [LIMIT]")) << r;
    r = a.cmd("A3", "LIST \"\" " + patterns(100));
    EXPECT_TRUE(contains(r, "A3 OK")) << r;
    size_t lines = 0;
    for (size_t at = r.find("* LIST"); at != std::string::npos; at = r.find("* LIST", at + 1)) {
        ++lines;
    }
    EXPECT_EQ(lines, 1u) << r;
}

// From the final review: the keywords of one STORE or APPEND had no bound,
// and each was merged into each message against every keyword it had
// (k^2 under the hub's mutex; memory_backend kept them all). More than 128
// distinct ones (whatever their case) is NO [LIMIT] before any change, and
// memory_backend keeps at most 128 on a message
TEST(ImapHardening, KeywordsOfACommandBounded) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    Server s(mail);
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    auto keywords = [](size_t from, size_t n) {
        std::string k = "(";
        for (size_t i = from; i < from + n; ++i) {
            k += (i == from ? "k" : " k") + std::to_string(i);
        }
        return k + ")";
    };
    r = a.cmd("A3", "STORE 1 +FLAGS.SILENT " + keywords(0, 129));
    EXPECT_TRUE(contains(r, "A3 NO [LIMIT]")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    ASSERT_EQ(x->messages.size(), 1u);
    EXPECT_TRUE(x->messages[0].flags.empty());   // nothing stored
    // one keyword in two cases counted once
    r = a.cmd("A4", "STORE 1 +FLAGS.SILENT (k0 K0 k0 k1)");
    EXPECT_TRUE(contains(r, "A4 OK")) << r;
    x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages[0].flags.size(), 2u);
    // 128 in one command; memory_backend refuses a message past 128
    r = a.cmd("A5", "STORE 1 FLAGS.SILENT " + keywords(0, 128));
    EXPECT_TRUE(contains(r, "A5 OK")) << r;
    r = a.cmd("A6", "STORE 1 +FLAGS.SILENT (extra)");
    EXPECT_TRUE(contains(r, "A6 NO [LIMIT]")) << r;
    r = a.cmd("A7", "STORE 1 -FLAGS.SILENT " + keywords(0, 64));
    EXPECT_TRUE(contains(r, "A7 OK")) << r;
    x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages[0].flags.size(), 64u);
    // an APPEND's message the same
    const std::string text = "Subject: k\r\n\r\nk\r\n";
    r = a.cmd("A8", "APPEND X " + keywords(0, 129) + " {" + std::to_string(text.size()) + "+}\r\n" + text);
    EXPECT_TRUE(contains(r, "A8 NO [LIMIT]")) << r;
    x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 1u);
}

// From the final review: the keywords of a message were made distinct each
// against each (normal_flags, under memory_backend's one mutex). No operation
// counter reaches normal_flags, so the time is measured: the old pairwise
// distinctness makes t(4n)/t(n) 16, a linear one 4 to ~6.5 when other
// programs share the machine's caches; 10 tells the two apart
TEST(ImapHardening, NormalFlagsIsLinear) {
    EXPECT_LINEAR(
        [](size_t n) {
            sgcl::vector<sgcl::string> flags;
            for (size_t i = 0; i < n; ++i) {
                flags.push_back(sgcl::string("k" + std::to_string(i)));
            }
            return flags;
        },
        [](const sgcl::vector<sgcl::string>& flags) { return d::normal_flags(flags).size(); },
        linearity::Options{.n = 1000, .max_ratio = 10, .max_n = size_t(1) << 18});
}

// From the final review: an APPEND whose backend threw on a message of a
// MULTIAPPEND left those appended before it in the mailbox (the command's
// catch answered NO [SERVERBUG], so a retry doubled them, and no hub was
// told of them); the exception is now the refusal of that message: the
// rollback runs and the answer is NO [SERVERBUG]
TEST(ImapHardening, MultiappendThatThrowsRollsBack) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate}, false, [](imap::server& srv) { srv.on_error = [](const sgcl::string&) {}; });
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->throw_on_append = 2;   // the second message
    }
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "APPEND X {1+}\r\na {1+}\r\nb {1+}\r\nc");
    EXPECT_TRUE(contains(r, "A2 NO [SERVERBUG]")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 1u);   // the first one taken out again
    r = a.cmd("A3", "SELECT X");
    EXPECT_TRUE(contains(r, "* 1 EXISTS")) << r;
}

// From the final review: a STORE whose backend threw after it stored left
// the hub with the old flags (no session was told; without revisions none
// ever would be). The hub reads the mailbox again; the answer is NO
// [SERVERBUG]
TEST(ImapHardening, StoreThatThrowsReadsTheMailboxAgain) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<false>{mail, gate}, false, [](imap::server& srv) { srv.on_error = [](const sgcl::string&) {}; });
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    Raw b(s.port);
    b.login();
    r = b.cmd("B2", "SELECT X");
    ASSERT_TRUE(contains(r, "B2 OK")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->throw_after_store = true;
    }
    r = a.cmd("A3", "STORE 1 +FLAGS (\\Flagged)");
    EXPECT_TRUE(contains(r, "A3 NO [SERVERBUG]")) << r;
    r = a.cmd("A4", "FETCH 1 FLAGS");
    EXPECT_TRUE(contains(r, "\\Flagged")) << r;
    r = b.cmd("B3", "NOOP");
    EXPECT_TRUE(contains(r, "\\Flagged")) << r;   // told of the change
}

namespace {
    std::atomic<int> idle_reports{0};   // the on_error calls of IdlePollThatThrowsClosesItsConnection's server
}

// From the final review: an IDLE's poll and its announcements run as
// detached tasks; a backend that threw there (here its revision, read by
// the poll) ended the process (the runtime's unhandled exception:
// std::terminate), where the same exception in a command is that command's
// NO [SERVERBUG]. The failure is the session's alone: reported, BYE
// [SERVERBUG], the connection closed; the server goes on. On the code
// before, the process ends: run it alone there
TEST(ImapHardening, IdlePollThatThrowsClosesItsConnection) {
    for (int mode : {1, 2}) {
        auto mail = standard_mail();
        ASSERT_TRUE(mail.create("alice", "X", ""));
        tracked_ptr gate = make_tracked<Gate>();
        idle_reports.store(0);
        Server s(GatedMail<>{mail, gate}, false, [](imap::server& srv) {
            srv.poll_interval = 50ms;
            srv.on_error = [](const sgcl::string&) { idle_reports.fetch_add(1); };
        });
        Raw a(s.port);
        a.login();
        std::string r = a.cmd("A2", "SELECT X");
        ASSERT_TRUE(contains(r, "A2 OK")) << r;
        a.send("A3 IDLE\r\n");
        r = a.line();
        ASSERT_EQ(r.rfind("+", 0), 0u) << r;
        {
            std::lock_guard<std::mutex> g(gate->m);
            gate->throw_on_revision = mode;
        }
        r = a.until("A3");
        EXPECT_TRUE(contains(r, "* BYE [SERVERBUG]")) << mode << ": " << r;
        EXPECT_TRUE(contains(r, "<eof>")) << mode << ": " << r;
        EXPECT_GE(idle_reports.load(), 1) << mode;
        {
            std::lock_guard<std::mutex> g(gate->m);
            gate->throw_on_revision = 0;
        }
        Raw b(s.port);
        b.login();
        r = b.cmd("B2", "NOOP");
        EXPECT_TRUE(contains(r, "B2 OK")) << mode << ": " << r;
    }
}

// From the review of the race-1 fix: a session whose selected mailbox was
// deleted kept acting on the name: its EXPUNGE took UID 1 of the mailbox
// made again under it (a message that session never saw)
TEST(ImapHardening, DeadSelectionActsOnNothing) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    Server s(mail);
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "SELECT X");
    ASSERT_TRUE(contains(r, "A2 OK")) << r;
    r = a.cmd("A3", "STORE 1 +FLAGS.SILENT (\\Deleted)");
    ASSERT_TRUE(contains(r, "A3 OK")) << r;
    Raw b(s.port);
    b.login();
    r = b.cmd("B2", "DELETE X");
    EXPECT_TRUE(contains(r, "B2 OK")) << r;
    r = b.cmd("B3", "CREATE X");
    EXPECT_TRUE(contains(r, "B3 OK")) << r;
    ASSERT_TRUE(mail.append("alice", "X", message("new")));   // UID 1 of the new X
    r = a.cmd("A4", "EXPUNGE");
    EXPECT_TRUE(contains(r, "* BYE [NONEXISTENT]")) << r;
    auto x = mail.open("alice", "X");
    ASSERT_TRUE(x);
    EXPECT_EQ(x->messages.size(), 1u);   // the new X's message stays
}

// From the server review: a MULTIAPPEND rolled back left the messages
// appended before the refused one in the views that had read them through
// a refresh meanwhile (an idling session's poll; the first P9 commits, and
// the code before P9 kept them in the mailbox too). It needs two workers
// (an append holds one for a second); it may pass on the old code when the
// poll falls between the rollback and DONE (a few milliseconds)
TEST(ImapHardening, MultiappendRolledBackLeavesNoMessageInAView) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<>{mail, gate});
    Raw c(s.port);
    c.login();
    std::string r = c.cmd("C2", "SELECT X");
    ASSERT_TRUE(contains(r, "C2 OK")) << r;
    c.send("C3 IDLE\r\n");
    r = c.line();
    ASSERT_EQ(r.rfind("+", 0), 0u) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->fail_append = 2;   // the second message refused, a second after the first went in
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    c.send("DONE\r\n");
    r = c.until("C3");
    EXPECT_TRUE(contains(r, "C3 OK")) << r;
    r = c.cmd("C4", "SEARCH ALL");
    EXPECT_TRUE(contains(r, "* SEARCH 1\n")) << r;
    EXPECT_FALSE(contains(r, "* SEARCH 1 2")) << r;
}

// From the review of the fixes: on a backend without revisions the hub
// never reads the mailbox again, so a session that selected it between the
// first append of a MULTIAPPEND and the refused one kept the message the
// rollback took out (the hub was not told). It needs two workers (the held
// append keeps one)
TEST(ImapHardening, MultiappendRolledBackWithoutRevisions) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", message("one")));
    tracked_ptr gate = make_tracked<Gate>();
    Server s(GatedMail<false>{mail, gate});
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->fail_append = 2;
        gate->hold_refusal = true;   // refused once B has selected
    }
    Raw a(s.port);
    a.login();
    a.send("A2 APPEND X {1+}\r\na {1+}\r\nb\r\n");
    {
        std::unique_lock<std::mutex> g(gate->m);
        ASSERT_TRUE(gate->cv.wait_for(g, 30s, [&] { return gate->appended == 1; }));
    }
    Raw b(s.port);   // selects X while the second append waits to be refused
    b.login();
    std::string r = b.cmd("B2", "SELECT X");
    EXPECT_TRUE(contains(r, "* 2 EXISTS")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->refuse = true;
        gate->cv.notify_all();
    }
    r = a.until("A2");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    r = b.cmd("B3", "NOOP");
    EXPECT_TRUE(contains(r, "* 2 EXPUNGE")) << r;
    r = b.cmd("B4", "SEARCH ALL");
    EXPECT_TRUE(contains(r, "* SEARCH 1\n")) << r;
}

// net-imap 14a: each message was tested against each range of a set
TEST(ImapHardening, SetMembershipIsNotRangesTimesMessages) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string keys = "UID ";
            for (size_t i = 0; i < n; ++i) {
                if (i) {
                    keys += ',';
                }
                keys += std::to_string(2 * i + 1);
            }
            return keys;
        },
        [](const std::string& keys) {
            d::SearchKey root;
            d::SearchParse sp;
            d::Lexer x(keys);
            std::string scratch;
            if (!d::parse_search_keys(x, root, sp, scratch, 0)) {
                return size_t(0);
            }
            const size_t n = size_t(std::count(keys.begin(), keys.end(), ',')) + 1;
            size_t hits = 0;
            for (size_t i = 1; i <= 2 * n; ++i) {
                d::SearchMessage m;
                m.seq = uint32_t(i);
                m.uid = uint32_t(i);
                m.largest_seq = m.largest_uid = uint32_t(2 * n);
                std::unique_ptr<d::SearchText> text;
                hits += d::judge(root, m, text);
            }
            return hits;
        },
        linearity::Options{.n = 1000, .max_n = size_t(1) << 16});   // a set has at most 100 000 ranges
}

// net-imap 14b: the substring search was O(text · needle)
TEST(ImapHardening, SubstringSearchIsLinear) {
    EXPECT_LINEAR([](size_t n) { return std::string(n, 'a'); },
                  [](const std::string& text) {
                      d::Needle needle(std::string(text.size() / 2, 'a') + "b");
                      return needle.in(text);
                  },
                  linearity::Options{.n = 4096});
}

// A periodic needle (period 2) that its text matches up to its last byte
// in every window: the two-way search keeps the matched prefix across a
// move by the period, a plain scan would read each window to the end
TEST(ImapHardening, PeriodicSubstringSearchIsLinear) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string text;
            for (size_t i = 0; i < n / 2; ++i) {
                text += "ab";
            }
            return text;
        },
        [](const std::string& text) {
            d::Needle needle(text.substr(0, text.size() / 2) + "b");
            return needle.in(text);
        },
        linearity::Options{.n = 4096});
}

// net-imap 14c: each header line against each name asked for
TEST(ImapHardening, HeaderFieldsLookupIsLinear) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string message;
            for (size_t i = 0; i < n; ++i) {
                message += "X-F" + std::to_string(i) + ": v\r\n";
            }
            return message + "\r\nbody\r\n";
        },
        [](const std::string& message) {
            d::Structure st(message);
            d::Section sec;
            sec.text = d::Section::Text::header_fields;
            const size_t n = size_t(std::count(message.begin(), message.end(), ':'));
            for (size_t i = 0; i < n; i += 2) {
                sec.fields.emplace_back("X-F" + std::to_string(i));
            }
            std::string out;
            d::section_bytes(message, st.root, sec, out);
            return out.size();
        },
        linearity::Options{.n = 1000, .max_n = size_t(1) << 16});
    // the answer itself: the lines named, in their order, in any case
    const std::string message = "From: a\r\nTo: b\r\nSubject: s\r\nX-A: 1\r\n\r\nbody\r\n";
    d::Structure st(message);
    for (size_t names : {size_t(2), size_t(40)}) {   // a scan, and the table past 16
        d::Section sec;
        sec.text = d::Section::Text::header_fields;
        sec.fields = {"subject", "FROM"};
        for (size_t i = 2; i < names; ++i) {
            sec.fields.emplace_back("X-None-" + std::to_string(i));
        }
        std::string out;
        ASSERT_TRUE(d::section_bytes(message, st.root, sec, out));
        EXPECT_EQ(out, "From: a\r\nSubject: s\r\n\r\n");
        sec.text = d::Section::Text::header_fields_not;
        out.clear();
        ASSERT_TRUE(d::section_bytes(message, st.root, sec, out));
        EXPECT_EQ(out, "To: b\r\nX-A: 1\r\n\r\n");
    }
}

// net-imap 14d: every STORE read every message's keywords against every
// keyword known
TEST(ImapHardening, KeywordsTakenFromTheChangedMessagesOnly) {
    EXPECT_LINEAR(
        [](size_t n) {
            tracked_ptr<d::Hub> h = make_tracked<d::Hub>(imap::backend());
            imap::mailbox_contents c;
            for (size_t i = 0; i < n; ++i) {
                imap::stored_message m;
                m.uid = uint32_t(i + 1);
                m.flags = {sgcl::string("k" + std::to_string(i))};
                c.messages.push_back(m);
            }
            h->load(c);
            return h;
        },
        [](const tracked_ptr<d::Hub>& h) {
            vector<function<void()>> wakes;
            h->changed({1}, nullptr, wakes);   // one message's flags changed
            return h->keywords.size();
        },
        linearity::Options{.n = 256, .max_n = size_t(1) << 15});
    // a keyword is announced once, whatever its case
    tracked_ptr<d::Hub> h = make_tracked<d::Hub>(imap::backend());
    imap::mailbox_contents c;
    imap::stored_message m;
    m.uid = 1;
    m.flags = {sgcl::string("$Work")};
    c.messages.push_back(m);
    h->load(c);
    EXPECT_EQ(h->keywords.size(), 1u);
    vector<function<void()>> wakes;
    imap::stored_message n2;
    n2.uid = 2;
    n2.flags = {sgcl::string("$WORK"), sgcl::string("$Home")};
    h->added(n2, wakes);
    ASSERT_EQ(h->keywords.size(), 2u);
    EXPECT_EQ(h->keywords[1], "$Home");
}

// net-imap 14e: a silent session's lists grew with every change of another
TEST(ImapHardening, SilentSessionsPendingListsStayBounded) {
    tracked_ptr<d::Hub> h = make_tracked<d::Hub>(imap::backend());
    imap::mailbox_contents c;
    for (uint32_t i = 1; i <= 1000; ++i) {
        imap::stored_message m;
        m.uid = i;
        c.messages.push_back(m);
    }
    h->load(c);
    tracked_ptr<d::View> v = make_tracked<d::View>();
    for (uint32_t i = 1; i <= 1000; ++i) {
        v->uids.push_back(i);
    }
    h->views.push_back(v);
    std::vector<uint32_t> all(1000);
    for (uint32_t i = 0; i < 1000; ++i) {
        all[i] = i + 1;
    }
    vector<function<void()>> wakes;
    for (int round = 0; round < 100; ++round) {   // STORE 1:* by another session, 100 times
        h->changed(all, nullptr, wakes);
    }
    EXPECT_LE(v->changed_uids.size(), size_t(4100));
    // appended and expunged again, 10 000 times: none of it is left to tell
    for (uint32_t i = 0; i < 10000; ++i) {
        imap::stored_message m;
        m.uid = 2000 + i;
        h->added(m, wakes);
        h->removed({2000 + i}, 1, nullptr, wakes);
    }
    EXPECT_LE(v->new_uids.size(), size_t(4100));
    EXPECT_LE(v->gone_uids.size(), size_t(4100));
    // what is still to tell is kept
    h->changed({5}, nullptr, wakes);
    h->removed({7}, 1, nullptr, wakes);
    EXPECT_NE(std::find(v->changed_uids.begin(), v->changed_uids.end(), 5u), v->changed_uids.end());
    EXPECT_NE(std::find(v->gone_uids.begin(), v->gone_uids.end(), 7u), v->gone_uids.end());
}

// net-imap 19: the hub's key "user\nmailbox" could be read two ways
TEST(ImapHardening, HubKeyIsNotAmbiguous) {
    EXPECT_NE(d::ServerImpl::key(sgcl::string("bob\nfoo"), sgcl::string("INBOX")), d::ServerImpl::key(sgcl::string("bob"), sgcl::string("foo\nINBOX")));
    EXPECT_EQ(d::ServerImpl::key(sgcl::string("bob"), sgcl::string("INBOX")), d::ServerImpl::key(sgcl::string("bob"), sgcl::string("INBOX")));
}

// net-imap 17: the authorization identity of OAUTHBEARER is a saslname
TEST(ImapHardening, OauthbearerAuthorizationIdentityEscaped) {
    set_token_user("");
    Server s(standard_mail(), false, [](imap::server& srv) {
        srv.check_token = [](const sgcl::string& user, sgcl::string_view token) {
            set_token_user(std::string(user.as_string_view()));
            return token == "tok";
        };
    });
    imap::client::options o = none_options();
    o.user = "a,b=c@x";
    o.token = "tok";
    o.mechanism = imap::mechanism::oauthbearer;
    auto c = imap::client::connect(sgcl::string(s.address()), o);
    ASSERT_TRUE(c) << text(c.error().message());
    EXPECT_EQ(last_token_user(), "a,b=c@x");
    // the server: "=" not followed by 2C or 3D refused; XOAUTH2's user=
    // not taken inside OAUTHBEARER
    Raw raw(s.port);
    raw.line();
    std::string r = raw.cmd("A1", "AUTHENTICATE OAUTHBEARER " + d::sasl_base64(std::string("n,a=bad=XX,\x01" "auth=Bearer tok\x01\x01")));
    EXPECT_TRUE(contains(r, "A1 BAD")) << r;
    set_token_user("");
    r = raw.cmd("A2", "AUTHENTICATE OAUTHBEARER " + d::sasl_base64(std::string("n,a=alice,\x01" "user=bob\x01" "auth=Bearer tok\x01\x01")));
    EXPECT_TRUE(contains(r, "A2 OK")) << r;
    EXPECT_EQ(last_token_user(), "alice");
}

// --- the Maildir backend ---------------------------------------------------------

// net-imap 8: a user's name was a path ("../x") everywhere but four methods
TEST(ImapHardening, MaildirRefusesUserNamesThatAreNotDirectories) {
    const std::string dir = scratch_dir("md-users");
    const std::string root = dir + "/root";
    const std::string outside = dir + "/x";
    for (const char* sub : {"/cur", "/new", "/tmp"}) {
        std::filesystem::create_directories(outside + sub);
    }
    {
        imap::maildir_backend md{sgcl::string(root)};
        const sgcl::string bad("../x");
        const error_code cannot = imap::errc::cannot;
        EXPECT_EQ(code_of(md.open(bad, "INBOX")), cannot);
        EXPECT_EQ(code_of(md.read(bad, "INBOX", 1)), cannot);
        EXPECT_EQ(code_of(md.append(bad, "INBOX", "Subject: x\r\n\r\nx\r\n")), cannot);
        EXPECT_EQ(code_of(md.store(bad, "INBOX", {})), cannot);
        EXPECT_EQ(code_of(md.expunge(bad, "INBOX", {})), cannot);
        EXPECT_EQ(code_of(md.copy(bad, "INBOX", {1}, "INBOX")), cannot);
        EXPECT_EQ(code_of(md.remove(bad, "Box")), cannot);
        EXPECT_EQ(code_of(md.rename(bad, "Box", "Other")), cannot);
        EXPECT_EQ(code_of(md.subscribe(bad, "INBOX", true)), cannot);
        EXPECT_EQ(code_of(md.uid_validity(bad, "INBOX")), cannot);
        EXPECT_TRUE(md.path(bad, "INBOX").empty());
        for (const char* name : {"", ".", "..", ".hidden", "a/b", "a\\b", "a\nb"}) {
            EXPECT_EQ(code_of(md.open(sgcl::string(name), "INBOX")), cannot) << name;
        }
        EXPECT_TRUE(md.open("alice", "INBOX"));   // a name that is one: its INBOX made
    }
    // nothing was written outside the root
    EXPECT_TRUE(std::filesystem::is_empty(outside + "/cur"));
    EXPECT_TRUE(std::filesystem::is_empty(outside + "/new"));
    EXPECT_FALSE(std::filesystem::exists(outside + "/sgcl-uidlist"));
    EXPECT_FALSE(std::filesystem::exists(outside + "/subscriptions"));
    std::filesystem::remove_all(dir);
}

// From the Maildir review: the backend took any mailbox name ("" is the
// user's own directory, INBOX again under another name; "/x" a directory
// of the backend's own), and the first P9 commits answered a STORE or an
// EXPUNGE of a folder that is not there with the lock's error
TEST(ImapHardening, MaildirRefusesMailboxNamesThatAreNotFolders) {
    const std::string dir = scratch_dir("md-names");
    {
        imap::maildir_backend md{sgcl::string(dir)};
        ASSERT_TRUE(md.add_user("alice", "secret"));
        ASSERT_TRUE(md.append("alice", "INBOX", "Subject: x\r\n\r\nx\r\n"));
        const error_code nonexistent = imap::errc::nonexistent;
        for (const char* name : {"", "/x", "a//b", "a/", "a\nb", "a\x7f"}) {
            const sgcl::string n(name);
            EXPECT_EQ(code_of(md.open("alice", n)), nonexistent) << name;
            EXPECT_EQ(code_of(md.read("alice", n, 1)), nonexistent) << name;
            EXPECT_EQ(code_of(md.append("alice", n, "Subject: y\r\n\r\ny\r\n")), nonexistent) << name;
            EXPECT_EQ(code_of(md.store("alice", n, {})), nonexistent) << name;
            EXPECT_EQ(code_of(md.expunge("alice", n, {1})), nonexistent) << name;
            EXPECT_EQ(code_of(md.uid_validity("alice", n)), nonexistent) << name;
            EXPECT_EQ(md.revision("alice", n), 0u) << name;
        }
        // a folder that is not there: no such mailbox, not the lock's error
        EXPECT_EQ(code_of(md.store("alice", "Gone", {})), nonexistent);
        EXPECT_EQ(code_of(md.expunge("alice", "Gone", {1})), nonexistent);
        auto inbox = md.open("alice", "INBOX");
        ASSERT_TRUE(inbox);
        EXPECT_EQ(inbox->messages.size(), 1u);
    }
    std::filesystem::remove_all(dir);
}

// net-imap 9: a message from outside (LF line ends, ",S=" its own size)
// had its CRLF size until the next sync, then the size in its name
TEST(ImapHardening, MaildirSizesStayTheSizeSent) {
    const std::string dir = scratch_dir("md-sizes");
    const std::string lf = "From: mta@example.com\nSubject: lf\n\nline one\nline two\n";
    {
        imap::maildir_backend a{sgcl::string(dir)};
        ASSERT_TRUE(a.add_user("alice"));
        std::ofstream(dir + "/alice/new/1700000000.M1P1.host,S=" + std::to_string(lf.size()), std::ios::binary) << lf;
        auto first = a.open("alice", "INBOX");
        ASSERT_TRUE(first);
        ASSERT_EQ(first->messages.size(), 1u);
        const uint32_t uid = first->messages[0].uid;
        auto body = a.read("alice", "INBOX", uid);
        ASSERT_TRUE(body);
        const uint64_t sent = body->size();
        EXPECT_EQ(sent, lf.size() + 5);   // five LFs sent as CRLF
        EXPECT_EQ(first->messages[0].size, sent);
        ASSERT_TRUE(a.store("alice", "INBOX", {imap::flag_update{uid, {sgcl::string("\\Seen")}}}));
        // another handle (another process): the folder read from its list
        imap::maildir_backend b{sgcl::string(dir)};
        auto again = b.open("alice", "INBOX");
        ASSERT_TRUE(again);
        ASSERT_EQ(again->messages.size(), 1u);
        EXPECT_EQ(again->messages[0].size, sent);
        auto third = a.open("alice", "INBOX");
        ASSERT_TRUE(third);
        EXPECT_EQ(third->messages[0].size, sent);
        // a message appended here carries its size in its name
        auto added = b.append("alice", "INBOX", "Subject: crlf\n\nbody\n");
        ASSERT_TRUE(added);
        imap::maildir_backend c{sgcl::string(dir)};
        auto fresh = c.open("alice", "INBOX");
        ASSERT_TRUE(fresh);
        ASSERT_EQ(fresh->messages.size(), 2u);
        auto second = c.read("alice", "INBOX", added->uid);
        ASSERT_TRUE(second);
        EXPECT_EQ(fresh->messages[1].size, second->size());
    }
    std::filesystem::remove_all(dir);
}

// net-imap 15: a lock that could not be taken was not looked at
TEST(ImapHardening, MaildirWritesNothingWithoutItsLock) {
    const std::string dir = scratch_dir("md-lock");
    {
        imap::maildir_backend a{sgcl::string(dir)};
        ASSERT_TRUE(a.add_user("alice"));
        auto first = a.append("alice", "INBOX", "Subject: one\r\n\r\nx\r\n");
        ASSERT_TRUE(first);
        const std::string lock = dir + "/alice/sgcl-uidlist.lock";
        std::filesystem::remove(lock);
        std::filesystem::create_directory(lock);   // a directory: the lock file does not open
        const std::string list_before = slurp(dir + "/alice/sgcl-uidlist");
        imap::maildir_backend b{sgcl::string(dir)};
        EXPECT_FALSE(b.append("alice", "INBOX", "Subject: two\r\n\r\nx\r\n"));
        EXPECT_FALSE(b.store("alice", "INBOX", {imap::flag_update{first->uid, {sgcl::string("\\Seen")}}}));
        EXPECT_FALSE(b.expunge("alice", "INBOX", {first->uid}));
        EXPECT_EQ(slurp(dir + "/alice/sgcl-uidlist"), list_before);
        size_t files = 0;
        for (const auto& e : std::filesystem::directory_iterator(dir + "/alice/cur")) {
            (void)e;
            ++files;
        }
        EXPECT_EQ(files, 1u);
        // a folder as its list has it is still read
        auto open = b.open("alice", "INBOX");
        ASSERT_TRUE(open) << text(open.error().message());
        EXPECT_EQ(open->messages.size(), 1u);
        EXPECT_TRUE(b.read("alice", "INBOX", first->uid));
        // a delivery from outside waits for the lock
        std::ofstream(dir + "/alice/new/1700000001.M2P2.host", std::ios::binary) << "Subject: mta\n\nx\n";
        imap::maildir_backend c{sgcl::string(dir)};
        EXPECT_FALSE(c.open("alice", "INBOX"));
    }
    std::filesystem::remove_all(dir);
}

// net-imap 16: the passwords are compared in constant time; the answers
// stay what they were (a guard: passes on the old code too)
TEST(ImapHardening, PasswordsCompared) {
    imap::memory_backend m;
    m.add_user("alice", "secret");
    const std::string dir = scratch_dir("md-pass");
    {
        imap::maildir_backend md{sgcl::string(dir)};
        ASSERT_TRUE(md.add_user("alice", "secret"));
        for (const char* p : {"secret", "secreT", "secre", "secrets", "", "x"}) {
            const bool right = std::string(p) == "secret";
            EXPECT_EQ(m.authenticate("alice", p), right) << p;
            EXPECT_EQ(md.authenticate("alice", p), right) << p;
        }
        EXPECT_FALSE(m.authenticate("bob", "secret"));
        EXPECT_FALSE(md.authenticate("bob", "secret"));
    }
    std::filesystem::remove_all(dir);
}

// --- the client against a scripted server --------------------------------------------

// net-imap 2: a cleartext PREAUTH skipped the STARTTLS required
TEST(ImapHardening, ClientRefusesCleartextPreauth) {
    const std::string greeting = "* PREAUTH [CAPABILITY IMAP4rev2 STARTTLS] logged in\r\n";
    for (imap::security level : {imap::security::starttls, imap::security::automatic}) {
        Scripted s(greeting, [](const std::string& tag, const std::string&) { return tag + " OK done\r\n"; });
        imap::client::options o;
        o.security = level;
        o.timeout = 30s;   // a net (RULES, tests under load), not a measure
        auto c = imap::client::connect(s.address(), o);
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error().code(), imap::errc::starttls_unavailable);
    }
    // security::none takes it: the program asked for no TLS
    Scripted s(greeting, [](const std::string& tag, const std::string&) { return tag + " OK done\r\n"; });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    (void)c->close();
}

// net-imap 4: MODIFIED and ESEARCH sets were expanded however large (the
// code before the repair ends the process here)
TEST(ImapHardening, ClientRefusesSetsPastTheMailbox) {
    Scripted s("* OK [CAPABILITY IMAP4rev1 CONDSTORE] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return select_answer(tag);
        }
        if (t.rfind("UID STORE 1:2 ", 0) == 0) {
            return tag + " OK [MODIFIED 1:2] done\r\n";   // a set the mailbox can hold, of UIDs the command named
        }
        if (t.rfind("UID STORE", 0) == 0) {
            return tag + " OK [MODIFIED 1:4294967294] done\r\n";
        }
        if (t.rfind("UID SEARCH", 0) == 0) {
            return "* ESEARCH (TAG \"" + tag + "\") UID ALL 1:4294967295\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto fine = c->store(imap::sequence_set(1, 2), imap::store_mode::add, {sgcl::string("\\Seen")}, 5);
    ASSERT_TRUE(fine) << text(fine.error().message());
    EXPECT_EQ(fine->size(), 2u);
    auto modified = c->store(imap::sequence_set(1, 5), imap::store_mode::add, {sgcl::string("\\Seen")}, 5);
    ASSERT_FALSE(modified);
    EXPECT_EQ(modified.error().code(), imap::errc::malformed_response);
    auto found = c->search(sgcl::string("ALL"));
    (void)c->close();
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error().code(), imap::errc::malformed_response);
}

// From the client review: the bound was made of UIDNEXT and EXISTS, which
// the server sends as well: a UIDNEXT of four billion let MODIFIED and
// ESEARCH ALL through (the first P9 commits end the process here, as the
// code before P9 does)
TEST(ImapHardening, ClientSetBoundNotRaisedByTheServer) {
    Scripted s("* OK [CAPABILITY IMAP4rev1 CONDSTORE] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 5 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 4294967295] n\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID STORE", 0) == 0) {
            return tag + " OK [MODIFIED 1:4294967294] done\r\n";   // the request named three
        }
        if (t.rfind("UID SEARCH", 0) == 0) {
            return "* ESEARCH (TAG \"" + tag + "\") UID ALL 1:4294967294\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto modified = c->store(imap::sequence_set(1, 3), imap::store_mode::add, {sgcl::string("\\Seen")}, 5);
    ASSERT_FALSE(modified);
    EXPECT_EQ(modified.error().code(), imap::errc::malformed_response);
    auto found = c->search(sgcl::string("ALL"));
    (void)c->close();
    ASSERT_FALSE(found);
    EXPECT_EQ(found.error().code(), imap::errc::malformed_response);
}

// fix-imap-m M3: a MODIFIED of a UID STORE of "*" was held only to the
// server's EXISTS, as a COPYUID was before later-net L3: UIDNEXT 101 told
// before EXISTS 100 000 (every message below it), "1:*" can name 100 UIDs.
// A MODIFIED of 1:100 is the answer, one of 1:101 more than can exist; a
// UID the command did not name (11 for "1:10") is no answer either. Fails
// on the old code: B and C taken
TEST(ImapHardening, ModifiedHeldToTheUidsThatCanExist) {
    Scripted s("* OK [CAPABILITY IMAP4rev1 CONDSTORE] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 101] n\r\n* 100000 EXISTS\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID STORE 1:* (UNCHANGEDSINCE 5) +FLAGS.SILENT (A)", 0) == 0) {
            return tag + " OK [MODIFIED 1:100] done\r\n";
        }
        if (t.rfind("UID STORE 1:* (UNCHANGEDSINCE 5) +FLAGS.SILENT (B)", 0) == 0) {
            return tag + " OK [MODIFIED 1:101] done\r\n";
        }
        if (t.rfind("UID STORE 1:10 ", 0) == 0) {
            return tag + " OK [MODIFIED 3,11] done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    const imap::sequence_set all = imap::sequence_set::all();
    auto a = c->store(all, imap::store_mode::add, {sgcl::string("A")}, 5);
    auto b = c->store(all, imap::store_mode::add, {sgcl::string("B")}, 5);
    auto named = c->store(imap::sequence_set(1, 10), imap::store_mode::add, {sgcl::string("C")}, 5);
    (void)c->close();
    ASSERT_TRUE(a) << text(a.error().message());
    EXPECT_EQ(a->size(), 100u);
    EXPECT_FALSE(b);
    if (!b) {
        EXPECT_EQ(b.error().code(), imap::errc::malformed_response);
    }
    EXPECT_FALSE(named);
    if (!named) {
        EXPECT_EQ(named.error().code(), imap::errc::malformed_response);
    }
}

// From the client review: an ESEARCH goes to every search in flight, and
// one of another search (its TAG) was taken in as this one's
TEST(ImapHardening, ClientSearchTakesItsOwnEsearchOnly) {
    Scripted s("* OK [CAPABILITY IMAP4rev2] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return select_answer(tag);
        }
        if (t.rfind("UID SEARCH", 0) == 0) {
            return "* ESEARCH (TAG \"Z9\") UID ALL 1:3\r\n* ESEARCH (TAG \"" + tag + "\") UID ALL 4\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto found = c->search(sgcl::string("ALL"));
    (void)c->close();
    ASSERT_TRUE(found) << text(found.error().message());
    ASSERT_EQ(found->size(), 1u);
    EXPECT_EQ((*found)[0], 4u);
}

// fix-p1r1 P1 (fix-imap-m review): an ESEARCH without a (TAG "...")
// correlator was still taken as the answer to the client's search and
// count. RFC 4731 and RFC 9051 §7.3.4: a client matches an ESEARCH to its
// command by the TAG correlator, so one without it is not this command's
// result. The script answers each search and count with one ESEARCH of its
// own tag and others without a tag (and of tag Z9); only the own one counts:
// the search with UIDs 1:3 untagged and 4 tagged gives {4} (the old code
// {1, 2, 3, 4}), the count of 2 tagged before 5 untagged gives 2 (the old
// code 5, the last ESEARCH read).
// fix-reports-net S1: a search or count answered only without a TAG gave
// nothing (an empty search, a count of 0) and no error. A search's answer
// is required (a SEARCH, RFC 3501 §6.4.4; with RETURN one ESEARCH of its
// TAG, RFC 4731 §3.1), so one that ended OK without it is the server's
// fault: malformed_response (fix-p1r1's code: an empty search and a count
// of 0; before it {1, 2, 3} and 5)
TEST(ImapHardening, ClientSearchAndCountIgnoreEsearchWithoutTag) {
    Scripted s("* OK [CAPABILITY IMAP4rev2] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return select_answer(tag);
        }
        if (t.rfind("UID SEARCH RETURN (COUNT) UNSEEN", 0) == 0) {
            return "* ESEARCH UID COUNT 5\r\n* ESEARCH (TAG \"Z9\") UID COUNT 3\r\n" + tag + " OK done\r\n";
        }
        if (t.rfind("UID SEARCH RETURN (COUNT)", 0) == 0) {
            return "* ESEARCH (TAG \"" + tag + "\") UID COUNT 2\r\n* ESEARCH UID COUNT 5\r\n* ESEARCH (TAG \"Z9\") UID COUNT 3\r\n" + tag + " OK done\r\n";
        }
        if (t.rfind("UID SEARCH UNSEEN", 0) == 0 || t.rfind("UID SEARCH RETURN (ALL) UNSEEN", 0) == 0) {
            return "* ESEARCH UID ALL 1:3\r\n" + tag + " OK done\r\n";
        }
        if (t.rfind("UID SEARCH", 0) == 0) {
            return "* ESEARCH UID ALL 1:3\r\n* ESEARCH (TAG \"" + tag + "\") UID ALL 4\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto found = c->search(sgcl::string("ALL"));
    auto none = c->search(sgcl::string("UNSEEN"));
    auto n = c->count();
    auto unanswered = c->count(imap::criteria::unseen());
    (void)c->close();
    ASSERT_TRUE(found) << text(found.error().message());
    ASSERT_EQ(found->size(), 1u);
    EXPECT_EQ((*found)[0], 4u);
    EXPECT_FALSE(none) << (none ? none->size() : 0) << " UIDs from a search answered only without its TAG";
    if (!none) {
        EXPECT_EQ(none.error().code(), imap::errc::malformed_response);
    }
    ASSERT_TRUE(n) << text(n.error().message());
    EXPECT_EQ(*n, 2u);
    EXPECT_FALSE(unanswered) << "a count of " << (unanswered ? *unanswered : 0) << " from one answered only without its TAG";
    if (!unanswered) {
        EXPECT_EQ(unanswered.error().code(), imap::errc::malformed_response);
    }
}

// Review net-io L1: a server that sends no UIDNEXT at SELECT (RFC 3501
// §6.3.1 requires it; older servers omit it) made the UID ceiling EXISTS,
// so a sound answer of sparse UIDs (4 messages, UIDs 5000 to 5003) was
// refused as malformed; the count bound (EXISTS) still refuses a set of
// more UIDs than the mailbox holds
TEST(ImapHardening, ClientSearchWithoutUidnextTakesSparseUids) {
    Scripted s("* OK [CAPABILITY IMAP4rev2] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 4 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID SEARCH UNSEEN", 0) == 0 || t.rfind("UID SEARCH RETURN (ALL) UNSEEN", 0) == 0) {
            return "* ESEARCH (TAG \"" + tag + "\") UID ALL 5000:5010\r\n" + tag + " OK done\r\n";
        }
        if (t.rfind("UID SEARCH", 0) == 0) {
            return "* ESEARCH (TAG \"" + tag + "\") UID ALL 5000:5003\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto found = c->search(sgcl::string("ALL"));
    auto many = c->search(sgcl::string("UNSEEN"));
    (void)c->close();
    ASSERT_TRUE(found) << text(found.error().message());
    ASSERT_EQ(found->size(), 4u);
    for (uint32_t i = 0; i < 4; ++i) {
        EXPECT_EQ((*found)[i], 5000u + i);
    }
    ASSERT_FALSE(many);
    EXPECT_EQ(many.error().code(), imap::errc::malformed_response);
}

// fix-imap-m M4: an ESEARCH's UIDs were held to a ceiling of UIDNEXT - 1 +
// EXISTS, as if the messages come since had the next UIDs in a row; they
// may skip (RFC 9051 §2.3.1.1: UIDs ascend, UIDNEXT the least the next can
// be). UIDNEXT 101 and EXISTS 100: nothing came, so no UID at or past 101
// can exist (A: "ALL 101" refused, the old ceiling 200 took it); one
// message comes (EXISTS 101), UID 500: "ALL 1:100,500" is 101 UIDs (B, the
// old ceiling 201 refused it); "ALL 500:501" names two past UIDNEXT for
// the one come (C, refused). Fails on the old code: A and B
TEST(ImapHardening, EsearchTakesNewUidsThatSkip) {
    Scripted s("* OK [CAPABILITY IMAP4rev2] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 100 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 101] n\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("NOOP", 0) == 0) {
            return "* 101 EXISTS\r\n" + tag + " OK done\r\n";
        }
        // the keys at the end, whether RETURN (ALL) comes before them or not
        static const std::pair<std::string_view, const char*> answers[] = {
            {" FLAGGED", "101"},
            {" UNSEEN", "500:501"},
            {" SEEN", "1:100,500"},
        };
        for (auto& [keys, set] : answers) {
            if (t.rfind("UID SEARCH", 0) == 0 && std::string_view(t).ends_with(keys)) {
                return "* ESEARCH (TAG \"" + tag + "\") UID ALL " + std::string(set) + "\r\n" + tag + " OK done\r\n";
            }
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto a = c->search(sgcl::string("FLAGGED"));
    ASSERT_TRUE(c->noop());   // one message comes
    auto b = c->search(sgcl::string("SEEN"));
    auto more = c->search(sgcl::string("UNSEEN"));
    (void)c->close();
    EXPECT_FALSE(a);
    if (!a) {
        EXPECT_EQ(a.error().code(), imap::errc::malformed_response);
    }
    ASSERT_TRUE(b) << text(b.error().message());
    ASSERT_EQ(b->size(), 101u);
    EXPECT_EQ(b->back(), 500u);
    ASSERT_FALSE(more);
    EXPECT_EQ(more.error().code(), imap::errc::malformed_response);
}

// imap-bound review O2: a UID COPY of "1:*" takes as many UIDs as the
// server's EXISTS says, and COPYUID's two sets, expanded into two vectors,
// were held to one response's budget (max_literal_bytes / 8 pairs): a
// server lying in EXISTS and UIDNEXT still made the budget's 256 MiB from
// ~40 bytes, and a sound answer past it was dropped (fix-reports-net O1).
// DESIGN 596: the sets are kept as ranges, never expanded by the client, so
// no budget: under max_literal_bytes 8192 (the old 1024 pairs) "1:2048",
// "1:1024", "1:1025" and "1:100000" (EXISTS 100000, UIDNEXT 100001) are
// each taken as the one range the server wrote. Fails on the old code:
// 2048, 1025 and 100000 pairs refused (an empty copy_result)
TEST(ImapHardening, CopyuidOfAStarSetKeptAsRanges) {
    Scripted s("* OK [CAPABILITY IMAP4rev2 UIDPLUS] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 100000 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 100001] n\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID COPY 1:* Over", 0) == 0) {
            return tag + " OK [COPYUID 9 1:2048 1:2048] done\r\n";
        }
        if (t.rfind("UID COPY 1:* At", 0) == 0) {
            return tag + " OK [COPYUID 9 1:1024 1:1024] done\r\n";
        }
        if (t.rfind("UID COPY 1:* Past", 0) == 0) {
            return tag + " OK [COPYUID 9 1:1025 1:1025] done\r\n";
        }
        if (t.rfind("UID COPY 1:* Every", 0) == 0) {
            return tag + " OK [COPYUID 9 1:100000 1:100000] done\r\n";
        }
        return tag + " OK done\r\n";
    });
    imap::client::options o = none_options();
    o.max_literal_bytes = 8192;
    auto c = imap::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    const imap::sequence_set all = imap::sequence_set::all();
    auto over = c->copy(all, "Over");
    auto at = c->copy(all, "At");
    auto past = c->copy(all, "Past");
    auto every = c->copy(all, "Every");
    (void)c->close();
    auto ranges_of = [](const imap::copy_result& r) {
        return std::string(r.source.to_string().as_string_view()) + " " + std::string(r.destination.to_string().as_string_view());
    };
    ASSERT_TRUE(over) << text(over.error().message());
    EXPECT_EQ(ranges_of(*over), "1:2048 1:2048");
    EXPECT_EQ(over->source.ranges().size(), 1u);
    ASSERT_TRUE(at) << text(at.error().message());
    EXPECT_EQ(ranges_of(*at), "1:1024 1:1024");
    ASSERT_TRUE(past) << text(past.error().message());
    EXPECT_EQ(ranges_of(*past), "1:1025 1:1025");
    ASSERT_TRUE(every) << text(every.error().message());
    EXPECT_EQ(ranges_of(*every), "1:100000 1:100000");
    EXPECT_EQ(every->uid_validity, 9u);
}

// later-net L3: a COPYUID of a UID COPY of "*" was held only to the
// server's EXISTS (and one response's budget): a server telling 100 000
// messages had the client make 100 000 pairs whatever it knew of the
// UIDs. Now held to the UIDs that can exist: the messages there when
// UIDNEXT was told have UIDs below it (RFC 9051 §2.3.1.1), those come
// since (EXISTS grown) at most one each past it. UIDNEXT 101 and EXISTS
// 100 000 (UIDNEXT told before EXISTS: the SELECT's messages are all
// below it whatever the order): "1:*" takes 100 pairs, not 101; "95:*" 6,
// not 7; "200:*" the last message alone (1), not 2; ten messages come
// (EXISTS 100 010) "1:*" 110, not 111; UIDNEXT 300 told again 299, not
// 300. The default budget (max_literal_bytes 256 MiB) bounds none of
// these. Fails on the old code: B, D, F, H and J taken
TEST(ImapHardening, CopyuidHeldToTheUidsThatCanExist) {
    tracked_ptr noops = make_tracked<int>(0);   // shared with the scripted answer
    Scripted s("* OK [CAPABILITY IMAP4rev2 UIDPLUS] hi\r\n", [noops](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 101] n\r\n* 100000 EXISTS\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("NOOP", 0) == 0) {
            return ((*noops)++ == 0 ? std::string("* 100010 EXISTS\r\n") : std::string("* OK [UIDNEXT 300] n\r\n")) + tag + " OK done\r\n";
        }
        static const std::pair<const char*, const char*> answers[] = {
            {"UID COPY 1:* A", "1:100 1:100"},    {"UID COPY 1:* B", "1:101 1:101"},   {"UID COPY 95:* C", "95:100 1:6"},
            {"UID COPY 95:* D", "95:101 1:7"},    {"UID COPY 200:* E", "100 1"},       {"UID COPY 200:* F", "99:100 1:2"},
            {"UID COPY 1:* G", "1:110 1:110"},    {"UID COPY 1:* H", "1:111 1:111"},   {"UID COPY 1:* I", "1:299 1:299"},
            {"UID COPY 1:* J", "1:300 1:300"},
        };
        for (auto& [command, sets] : answers) {
            if (t.rfind(command, 0) == 0) {
                return tag + " OK [COPYUID 9 " + sets + "] done\r\n";
            }
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    const imap::sequence_set all = imap::sequence_set::all();
    const imap::sequence_set from95(95, imap::last), from200(200, imap::last);
    auto pairs = [&](const imap::sequence_set& uids, const char* box) -> size_t {
        auto r = c->copy(uids, box);
        if (!r) {
            ADD_FAILURE() << box << ": " << text(r.error().message());
            return SIZE_MAX;
        }
        EXPECT_EQ(uids_in_order(r->source).size(), uids_in_order(r->destination).size()) << box;
        return uids_in_order(r->source).size();
    };
    EXPECT_EQ(pairs(all, "A"), 100u);
    EXPECT_EQ(pairs(all, "B"), 0u);
    EXPECT_EQ(pairs(from95, "C"), 6u);
    EXPECT_EQ(pairs(from95, "D"), 0u);
    EXPECT_EQ(pairs(from200, "E"), 1u);
    EXPECT_EQ(pairs(from200, "F"), 0u);
    ASSERT_TRUE(c->noop());   // ten messages come
    EXPECT_EQ(c->mailbox().exists, 100010u);
    EXPECT_EQ(pairs(all, "G"), 110u);
    EXPECT_EQ(pairs(all, "H"), 0u);
    ASSERT_TRUE(c->noop());   // UIDNEXT told again: every message below it
    EXPECT_EQ(pairs(all, "I"), 299u);
    EXPECT_EQ(pairs(all, "J"), 0u);
    (void)c->close();
}

// later-net review D1: a message may come inside the SELECT response, after
// its UIDNEXT (RFC 9051 §7: EXISTS at any time): "* 100 EXISTS", UIDNEXT
// 101, "* 101 EXISTS" is one message past UIDNEXT, and "UID COPY 1:*" may
// name 101 messages. The selection's first EXISTS is the count, not
// arrivals; growth after it is. Fails on the code that reset the arrivals
// at the SELECT's end: 101 pairs refused (0)
TEST(ImapHardening, CopyuidCountsAMessageComeInsideTheSelect) {
    Scripted s("* OK [CAPABILITY IMAP4rev2 UIDPLUS] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 100 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 101] n\r\n* 101 EXISTS\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID COPY 1:* A", 0) == 0) {
            return tag + " OK [COPYUID 9 1:101 1:101] done\r\n";
        }
        if (t.rfind("UID COPY 1:* B", 0) == 0) {
            return tag + " OK [COPYUID 9 1:102 1:102] done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto a = c->copy(imap::sequence_set::all(), "A");
    auto b = c->copy(imap::sequence_set::all(), "B");
    (void)c->close();
    ASSERT_TRUE(a) << text(a.error().message());
    EXPECT_EQ(uids_in_order(a->source).size(), 101u);
    ASSERT_TRUE(b) << text(b.error().message());
    EXPECT_TRUE(b->source.empty());   // past EXISTS and the UIDs that can exist
}

// fix-imap-m M1: a COPYUID was held only to counts (the UIDs named, EXISTS,
// the UIDs that can exist, the budget), so a server could answer with UIDs
// the command never named, a UID twice, or UIDs past UIDNEXT that no
// message come since can have. Its source set is now held to the request:
// UIDNEXT 101 and EXISTS 100, "1:10" answered 3,5 (A, taken), 3,11 (B: 11
// not named), 3,3 (C: one message twice); "1:*" answered 1:99,101 (D: 101
// is at UIDNEXT and nothing came, though 100 UIDs fit the count); one
// message comes, UID 5000 (E: new UIDs may skip, taken). Fails on the old
// code: B, C and D taken
TEST(ImapHardening, CopyuidSourceHeldToTheRequest) {
    tracked_ptr noops = make_tracked<int>(0);   // shared with the scripted answer
    Scripted s("* OK [CAPABILITY IMAP4rev2 UIDPLUS] hi\r\n", [noops](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 100 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 101] n\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("NOOP", 0) == 0) {
            return "* 101 EXISTS\r\n" + tag + " OK done\r\n";
        }
        static const std::pair<const char*, const char*> answers[] = {
            {"UID COPY 1:10 A", "3,5 1:2"},          {"UID COPY 1:10 B", "3,11 1:2"},          {"UID COPY 1:10 C", "3,3 1:2"},
            {"UID COPY 1:* D", "1:99,101 1:100"},    {"UID COPY 1:* E", "1:100,5000 1:101"},
        };
        for (auto& [command, sets] : answers) {
            if (t.rfind(command, 0) == 0) {
                return tag + " OK [COPYUID 9 " + sets + "] done\r\n";
            }
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    const imap::sequence_set ten(1, 10), all = imap::sequence_set::all();
    auto pairs = [&](const imap::sequence_set& uids, const char* box) -> size_t {
        auto r = c->copy(uids, box);
        if (!r) {
            ADD_FAILURE() << box << ": " << text(r.error().message());
            return SIZE_MAX;
        }
        EXPECT_EQ(uids_in_order(r->source).size(), uids_in_order(r->destination).size()) << box;
        return uids_in_order(r->source).size();
    };
    EXPECT_EQ(pairs(ten, "A"), 2u);
    EXPECT_EQ(pairs(ten, "B"), 0u);
    EXPECT_EQ(pairs(ten, "C"), 0u);
    EXPECT_EQ(pairs(all, "D"), 0u);
    ASSERT_TRUE(c->noop());   // one message comes
    EXPECT_EQ(pairs(all, "E"), 101u);
    (void)c->close();
}

// A server that tells no UIDNEXT (RFC 3501 requires it, older ones omit
// it) gives the client nothing to hold the UIDs to: EXISTS and the budget
// bound a COPYUID as before
TEST(ImapHardening, CopyuidWithoutUidnextHeldToExists) {
    Scripted s("* OK [CAPABILITY IMAP4rev2 UIDPLUS] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 5000 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID COPY 1:* A", 0) == 0) {
            return tag + " OK [COPYUID 9 70001:75000 1:5000] done\r\n";
        }
        if (t.rfind("UID COPY 1:* B", 0) == 0) {
            return tag + " OK [COPYUID 9 70001:75001 1:5001] done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto a = c->copy(imap::sequence_set::all(), "A");
    auto b = c->copy(imap::sequence_set::all(), "B");
    (void)c->close();
    ASSERT_TRUE(a) << text(a.error().message());
    EXPECT_EQ(std::string(a->source.to_string().as_string_view()), "70001:75000");   // 5000 pairs, one range
    ASSERT_TRUE(b) << text(b.error().message());
    EXPECT_TRUE(b->source.empty());   // past EXISTS
}

// fix-imap-m M2: "$" (the result a search saved, RFC 5182) names messages
// the client does not keep, so an answer about it is held to the mailbox
// (EXISTS 100) and the UIDs that can exist (UIDNEXT 101: 1..100), as "1:*".
// The old code counted "$" as a set of no numbers: a COPYUID of it was
// never taken (A: 0 pairs), a MODIFIED was malformed, and every FETCH
// response was dropped as not of the set. Fails on the old code: A, the
// store and the fetch
TEST(ImapHardening, SavedResultAnswersAreTaken) {
    Scripted s("* OK [CAPABILITY IMAP4rev2 UIDPLUS CONDSTORE SEARCHRES] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return "* 100 EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT 101] n\r\n" + tag + " OK [READ-WRITE] SELECT done\r\n";
        }
        if (t.rfind("UID COPY $ A", 0) == 0) {
            return tag + " OK [COPYUID 9 3,7:8 1:3] done\r\n";
        }
        if (t.rfind("UID COPY $ B", 0) == 0) {
            return tag + " OK [COPYUID 9 1:101 1:101] done\r\n";   // 101 UIDs: past the 100 that can exist
        }
        if (t.rfind("UID STORE $ ", 0) == 0) {
            return tag + " OK [MODIFIED 7] done\r\n";
        }
        if (t.rfind("UID FETCH $ ", 0) == 0) {
            return "* 3 FETCH (UID 3 FLAGS (\\Seen))\r\n* 7 FETCH (UID 7 FLAGS ())\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    const imap::sequence_set saved = imap::sequence_set::saved();
    auto a = c->copy(saved, "A");
    auto b = c->copy(saved, "B");
    auto modified = c->store(saved, imap::store_mode::add, {sgcl::string("\\Seen")}, 5);
    auto fetched = c->fetch(saved);
    (void)c->close();
    // each checked on its own (the old code fails all three)
    ASSERT_TRUE(a) << text(a.error().message());
    EXPECT_EQ(uids_in_order(a->source), (std::vector<uint32_t>{3, 7, 8}));
    EXPECT_EQ(uids_in_order(a->destination), (std::vector<uint32_t>{1, 2, 3}));
    ASSERT_TRUE(b) << text(b.error().message());
    EXPECT_TRUE(b->source.empty());
    EXPECT_TRUE(modified) << text(modified.error().message());
    if (modified) {
        EXPECT_EQ(modified->size(), 1u);
        EXPECT_EQ(modified->size() == 1 ? (*modified)[0] : 0u, 7u);
    }
    ASSERT_TRUE(fetched) << text(fetched.error().message());
    EXPECT_EQ(fetched->size(), 2u);
    if (fetched->size() == 2) {
        EXPECT_EQ((*fetched)[0].uid, 3u);
        EXPECT_EQ((*fetched)[1].uid, 7u);
    }
}

// net-imap 4: COPYUID of six billion numbers in a short line (the code
// before the repair ends the process here), refused under a bound of a
// million (a mailbox of a million messages)
TEST(ImapHardening, CopyuidCountedBeforeExpanded) {
    constexpr uint64_t million = 1000000;
    imap::copy_result r;
    std::string many = "1 " + repeat("1:1000000,", 6000);
    many.back() = ' ';
    many += repeat("1:1000000,", 6000);
    many.pop_back();
    EXPECT_FALSE(d::parse_copyuid(many, r, million));
    EXPECT_TRUE(r.source.empty());
    uint32_t validity = 0;
    sgcl::vector<uint32_t> uids;
    EXPECT_FALSE(d::parse_appenduid("1 " + repeat("1:1000000,", 6000).substr(0, 60000 - 1), validity, uids, million));
    EXPECT_TRUE(uids.empty());
    // the usual answers still read
    EXPECT_TRUE(d::parse_copyuid("38505 304,319:320 3956:3958", r, 3));
    EXPECT_EQ(uids_in_order(r.source), (std::vector<uint32_t>{304, 319, 320}));
    EXPECT_EQ(uids_in_order(r.destination), (std::vector<uint32_t>{3956, 3957, 3958}));
    EXPECT_TRUE(d::parse_appenduid("1 7", validity, uids, 1));
}

// A guard of expand's answers (the old code gave them too, through a
// temporary of every number)
TEST(ImapHardening, SequenceSetExpandMakesEachNumberOnce) {
    imap::sequence_set s;
    for (int i = 0; i < 1000; ++i) {
        s.add(1, 100000);   // the same 100 000 numbers a thousand times
    }
    auto all = s.expand(UINT32_MAX);
    ASSERT_EQ(all.size(), 100000u);
    EXPECT_EQ(all.front(), 1u);
    EXPECT_EQ(all.back(), 100000u);
    auto t = imap::sequence_set::parse(sgcl::string("8:3,5:9,*,20:22"));
    ASSERT_TRUE(t);
    auto e = t->expand(21);
    std::vector<uint32_t> got(e.begin(), e.end());
    EXPECT_EQ(got, (std::vector<uint32_t>{3, 4, 5, 6, 7, 8, 9, 20, 21}));
    EXPECT_TRUE(t->expand(0).empty());
}

// net-imap 5: a THREAD chain was built by copies (O(n²)) as deep as the
// server liked
TEST(ImapHardening, ClientThreadDepthBounded) {
    auto parse = [](const std::string& data) {
        d::Lexer x(data);
        sgcl::vector<imap::thread> t;
        return d::parse_threads(x, t);
    };
    auto chain = [](size_t n) {
        std::string s = "(";
        for (size_t i = 1; i <= n; ++i) {
            s += std::to_string(i);
            s += i < n ? " " : ")";
        }
        return s;
    };
    EXPECT_TRUE(parse(chain(1000)));
    ASSERT_FALSE(parse(chain(1001)));
    // chains under nested lists count together: 150 levels of 10
    std::string nested;
    for (int i = 0; i < 150; ++i) {
        nested += "(1 2 3 4 5 6 7 8 9 10 ";
    }
    nested += "(11)" + std::string(150, ')');
    EXPECT_FALSE(parse(nested));
    // the result of one the size allows reads whole
    {
        const std::string data = "(1 2 (3 4)(5))(6)";
        d::Lexer x(data);
        sgcl::vector<imap::thread> t;
        ASSERT_TRUE(d::parse_threads(x, t));
        ASSERT_EQ(t.size(), 2u);
        EXPECT_EQ(t[0].uid, 1u);
        ASSERT_EQ(t[0].children.size(), 1u);
        ASSERT_EQ(t[0].children[0].children.size(), 2u);
        EXPECT_EQ(t[0].children[0].children[0].children[0].uid, 4u);
        EXPECT_EQ(t[1].uid, 6u);
    }
    // the client: a chain of 100 000 in one response, refused at once
    Scripted s("* OK [CAPABILITY IMAP4rev1 THREAD=REFERENCES] hi\r\n", [chain](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return select_answer(tag);
        }
        if (t.rfind("UID THREAD", 0) == 0) {
            return "* THREAD " + chain(100000) + "\r\n" + tag + " OK done\r\n";
        }
        return tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    const auto start = std::chrono::steady_clock::now();
    auto threads = c->threads();
    const auto took = std::chrono::steady_clock::now() - start;
    (void)c->close();
    ASSERT_FALSE(threads);
    // too big for the client, not malformed (the owner's ruling
    // 2026-10-10; the first P9 commits said malformed_response)
    EXPECT_EQ(threads.error().code(), imap::errc::too_big);   // refused: the signal
    EXPECT_LT(took, std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
}

// net-imap 18a: one response could hold any number of lines
TEST(ImapHardening, ClientBoundsTheLinesOfAResponse) {
    Scripted s("* OK [CAPABILITY IMAP4rev1] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return select_answer(tag);
        }
        std::string r = "* 1 FETCH (UID 1 BODY[] {0}\r\n";   // 2 MB of lines, each ending in an empty literal
        for (int i = 0; i < 40000; ++i) {
            r += std::string(50, 'x') + " {0}\r\n";
        }
        return r + ")\r\n" + tag + " OK done\r\n";
    });
    auto c = imap::client::connect(s.address(), none_options());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    imap::fetch_options f;
    f.sections = {sgcl::string()};
    auto lines = c->fetch(imap::sequence_set(1), f);
    (void)c->close();   // the scripted server ends with the connection
    ASSERT_FALSE(lines);
    EXPECT_EQ(lines.error().code(), imap::errc::too_big);
}

// net-imap 18a: and literals of any total, each under the limit
TEST(ImapHardening, ClientBoundsTheLiteralsOfAResponse) {
    Scripted s("* OK [CAPABILITY IMAP4rev1] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("SELECT", 0) == 0) {
            return select_answer(tag);
        }
        return "* 2 FETCH (UID 2 BODY[1] {600}\r\n" + std::string(600, 'a') + " BODY[2] {600}\r\n" + std::string(600, 'b') + ")\r\n" + tag + " OK done\r\n";
    });
    imap::client::options o = none_options();
    o.max_literal_bytes = 1000;
    auto c = imap::client::connect(s.address(), o);
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    imap::fetch_options f;
    f.sections = {sgcl::string("1"), sgcl::string("2")};
    auto two = c->fetch(imap::sequence_set(2), f);
    (void)c->close();
    ASSERT_FALSE(two);
    EXPECT_EQ(two.error().code(), imap::errc::too_big);
}

// net-imap 18b: FETCH responses in descending order were merged by a scan
// of the list for each (four times the messages took sixteen times as long).
// The work is counted (EXPECT_LINEAR: instructions, the whole process's, the
// scripted server's too), not timed (RULES, tests under load): the
// ratio of two wall-clock times it was read 4 against 16 on a quiet machine
// only. The sizes of before, 8000 and 32000 messages (max_n keeps n from
// growing), where the scan's square outweighs the linear parse
TEST(ImapHardening, ClientMergesFetchResponsesOutOfOrder) {
    EXPECT_LINEAR([](size_t n) { return n; }, [](size_t n) { return descending_fetch(n); },
                  linearity::Options{.n = 8000, .max_n = size_t(1) << 15});
}

// net-imap 12: search, enable, create's special use and the sections of
// fetch wrote the program's text into the line as it was
TEST(ImapHardening, ClientRefusesLineBreaksInRawText) {
    Server s(standard_mail());
    auto c = imap::client::connect(sgcl::string(s.address()), plain());
    ASSERT_TRUE(c) << text(c.error().message());
    ASSERT_TRUE(c->select("INBOX"));
    auto found = c->search(sgcl::string("ALL\r\nA1 NOOP"));
    ASSERT_FALSE(found);
    EXPECT_TRUE(is_invalid_argument(found.error())) << text(found.error().message());
    auto nul = c->search(sgcl::string("ALL\0x", 5));
    ASSERT_FALSE(nul);
    EXPECT_TRUE(is_invalid_argument(nul.error()));
    auto en = c->enable({sgcl::string("X\r\nA9 DELETE INBOX")});
    ASSERT_FALSE(en);
    EXPECT_TRUE(is_invalid_argument(en.error()));
    auto cr = c->create("Box", "\\Drafts\r\nA9 DELETE INBOX");
    ASSERT_FALSE(cr);
    EXPECT_TRUE(is_invalid_argument(cr.error()));
    imap::fetch_options f;
    f.sections = {sgcl::string("HEADER\r\nA9 NOOP")};
    auto fe = c->fetch(imap::sequence_set(1), f);
    ASSERT_FALSE(fe);
    EXPECT_TRUE(is_invalid_argument(fe.error()));
    auto raw = c->command("NOOP\r\nA9 NOOP");
    ASSERT_FALSE(raw);
    EXPECT_TRUE(is_invalid_argument(raw.error()));
    // text ending in a literal's head: the server would take the next
    // command's bytes as the literal (from the client review; the first P9
    // commits send it)
    auto head = c->search(sgcl::string("TEXT x {200+}"));
    ASSERT_FALSE(head);
    EXPECT_TRUE(is_invalid_argument(head.error()));
    auto en_head = c->enable({sgcl::string("X{3}")});
    ASSERT_FALSE(en_head);
    EXPECT_TRUE(is_invalid_argument(en_head.error()));
    auto raw_head = c->command("NOOP {5+}");
    ASSERT_FALSE(raw_head);
    EXPECT_TRUE(is_invalid_argument(raw_head.error()));
    // the session goes on, nothing was sent
    EXPECT_TRUE(c->noop());
    auto list = c->list();
    ASSERT_TRUE(list);
    EXPECT_EQ(list->size(), 1u);   // INBOX only: no Box
    // XOAUTH2 and OAUTHBEARER part their fields with ^A
    Server t(standard_mail(), false, [](imap::server& srv) { srv.check_token = [](const sgcl::string&, sgcl::string_view) { return true; }; });
    imap::client::options o = none_options();
    o.user = "a\x01" "auth=Bearer x";
    o.token = "t";
    o.mechanism = imap::mechanism::xoauth2;
    auto x = imap::client::connect(sgcl::string(t.address()), o);
    ASSERT_FALSE(x);
    EXPECT_TRUE(is_invalid_argument(x.error()));
}

namespace {
    std::mutex delete_reports_m;
    std::vector<std::string> delete_reports;   // what on_error got, for the DELETE tests below

    void capture_reports(imap::server& srv) {
        srv.on_error = [](const sgcl::string& what) {
            std::lock_guard<std::mutex> g(delete_reports_m);
            delete_reports.push_back(std::string(what.as_string_view()));
        };
    }

    std::vector<std::string> reports_with(const std::string& part) {
        std::lock_guard<std::mutex> g(delete_reports_m);
        std::vector<std::string> out;
        for (const auto& r : delete_reports) {
            if (contains(r, part)) {
                out.push_back(r);
            }
        }
        return out;
    }

    void clear_reports() {
        std::lock_guard<std::mutex> g(delete_reports_m);
        delete_reports.clear();
    }
}

// RFC 9051: a DELETE of a name that is no mailbox is NO. A backend that says
// so with its own error (an io::error of ENOENT, not imap's errc) for a name
// that never was one, or refuses a \Noselect name with its own error, gets
// NO with that error, nothing taken as a deletion that happened (DESIGN 557:
// only a mailbox listed before the call and not after it)
TEST(ImapHardening, DeleteOfANameThatIsNoMailboxAnswersNo) {
    auto mail = standard_mail();
    tracked_ptr gate = make_tracked<Gate>();
    gate->remove_errno = ENOENT;
    clear_reports();
    Server s(GatedMail<>{mail, gate}, false, capture_reports);
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "DELETE Never");
    EXPECT_TRUE(contains(r, "A2 NO")) << r;
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->noselect = "Parent";
        gate->remove_errno = EPERM;
    }
    r = a.cmd("A3", "LIST \"\" Parent");
    EXPECT_TRUE(contains(r, "\\Noselect")) << r;
    r = a.cmd("A4", "DELETE Parent");
    EXPECT_TRUE(contains(r, "A4 NO")) << r;
    EXPECT_TRUE(reports_with("is gone").empty());
}

// A DELETE that took effect though the backend gave its own error: OK. An
// ENOENT (another session's DELETE or RENAME took the folder first) left
// nothing over and is not reported; an EIO after the folder left the store
// is reported once, to on_error
TEST(ImapHardening, DeleteThatTookEffectWithAnErrorIsOk) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "Gone1", ""));
    ASSERT_TRUE(mail.create("alice", "Gone2", ""));
    tracked_ptr gate = make_tracked<Gate>();
    gate->remove_errno = ENOENT;
    gate->remove_first = true;
    clear_reports();
    Server s(GatedMail<>{mail, gate}, false, capture_reports);
    Raw a(s.port);
    a.login();
    std::string r = a.cmd("A2", "DELETE Gone1");
    EXPECT_TRUE(contains(r, "A2 OK")) << r;
    EXPECT_TRUE(reports_with("is gone").empty());
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->remove_errno = EIO;
    }
    r = a.cmd("A3", "DELETE Gone2");
    EXPECT_TRUE(contains(r, "A3 OK")) << r;
    EXPECT_EQ(reports_with("DELETE Gone2: the mailbox is gone").size(), 1u);
    r = a.cmd("A4", "LIST \"\" Gone*");
    EXPECT_FALSE(contains(r, "Gone")) << r;
}

// The backend's list throwing in the check after a failed remove: the
// client gets NO with the remove's own error (EPERM: NO [NOPERM], not the
// NO [SERVERBUG] of the command's catch), and the exception is reported once
TEST(ImapHardening, DeleteWhoseListThrowsAfterAFailureKeepsItsError) {
    auto mail = standard_mail();
    ASSERT_TRUE(mail.create("alice", "Kept", ""));
    tracked_ptr gate = make_tracked<Gate>();
    gate->remove_errno = EPERM;   // refused, nothing removed: NO [NOPERM] when the error is the client's
    clear_reports();
    Server s(GatedMail<>{mail, gate}, false, capture_reports);
    Raw a(s.port);
    a.login();
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->throw_on_list_from = gate->lists + 2;   // the check before the remove reads the list, the one after throws
    }
    std::string r = a.cmd("A2", "DELETE Kept");
    EXPECT_TRUE(contains(r, "A2 NO [NOPERM]")) << r;   // the command's own catch would have said [SERVERBUG]
    EXPECT_EQ(reports_with("ended on an exception").size(), 1u);
    {
        std::lock_guard<std::mutex> g(gate->m);
        gate->throw_on_list_from = 0;
        gate->remove_errno = 0;
    }
    r = a.cmd("A3", "LIST \"\" Kept");
    EXPECT_TRUE(contains(r, "Kept")) << r;
}

// RULES 3.17 (the review of DESIGN 770, F2): a SCRAM exchange cut after the
// client-first (the server closes on the AUTHENTICATE line, which carries
// it as SASL-IR's initial response) zeroes its prepared password when the
// login returns, not in the sweep
TEST(ImapHardening, ScramExchangeCutShortLeavesNoPassword) {
    scram_end_probe::Watch w;
    Scripted s("* OK [CAPABILITY IMAP4rev1 SASL-IR AUTH=SCRAM-SHA-256] hi\r\n", [](const std::string& tag, const std::string& t) -> std::string {
        if (t.rfind("AUTHENTICATE SCRAM-SHA-256 ", 0) == 0) {
            return "";   // the end
        }
        return tag + " BAD what\r\n";
    });
    imap::client::options o = plain();
    o.mechanism = imap::mechanism::scram_sha256;
    auto c = imap::client::connect(s.address(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(w.cut(), 1);
}
