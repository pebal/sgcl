//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::syslog and slog::journald: RFC 5424 messages checked field by
// field against the ABNF (PRI, VERSION, TIMESTAMP, HOSTNAME, APP-NAME,
// PROCID, MSGID, STRUCTURED-DATA and its escapes, MSG with slog's text of
// the attributes), RFC 3164 messages, the severities of every level and
// the facilities, octet counting, a datagram server standing in for the
// local daemon and for journald (the journal's native fields, the binary
// form of a value with a newline, the names upper-cased), the system's
// own syslog socket when there is one, a writer that fails (dropped), and
// many threads at once over one stream. Audit io-slog 16: a message's and
// a structured value's controls escaped (no raw LF forges a record), the
// header fields made printable and cut to the RFCs' lengths, the local
// socket connected again after the daemon restarted. A stream that fails
// after part of a frame of octet counting, at every byte of three messages
// (inventory 1273, slog.2), and a TCP connection whose write deadline cuts
// a frame: what lies in it read by RFC 6587's framing.
#include <tests/types.h>
#include <tests/slog/common.h>
#include <tests/slog/redact_probe.h>
#include <sgcl/net/net.h>
#include <src/net/connection_state.h>   // ConnImpl::socket_fd, to make a socket's buffers small

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <regex>
#include <string>
#include <thread>
#include <vector>

#include <dirent.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
    // A datagram socket bound at a path of its own: the daemon's stand-in
    struct Daemon {
        int fd = -1;
        std::string path;

        Daemon() {
            char tmpl[] = "/tmp/sgcl-syslog-XXXXXX";
            path = std::string(mkdtemp(tmpl)) + "/s";
            fd = ::socket(AF_UNIX, SOCK_DGRAM, 0);
            sockaddr_un a{};
            a.sun_family = AF_UNIX;
            std::snprintf(a.sun_path, sizeof a.sun_path, "%s", path.c_str());
            EXPECT_EQ(::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
            timeval tv{2, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        }

        ~Daemon() {
            ::close(fd);
            ::unlink(path.c_str());
            ::rmdir(path.substr(0, path.size() - 2).c_str());
        }

        std::string receive() const {
            char buf[65536];
            ssize_t n = ::recv(fd, buf, sizeof buf, 0);
            return n > 0 ? std::string(buf, size_t(n)) : std::string();
        }
    };

    std::string text(const io::buffer& b) {
        string t = b.text();
        return std::string(t.data(), t.size());
    }

    const std::regex Rfc5424(R"(^<(\d{1,3})>1 (\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{6}(?:Z|[+-]\d\d:\d\d)) (\S{1,255}) (\S{1,48}) (\d{1,128}) (\S{1,32}) (-|\[.*\]) (.*)$)");
}

// RFC 5424: every field, the message and slog's text of the attributes
TEST(Syslog_Test, Rfc5424) {
    io::buffer b;
    slog::logger log(slog::syslog(io::writer(b), {.facility = slog::syslog::facility::local3, .app_name = "api", .hostname = "web-1"}));
    log.warn("disk almost full", "free", 1024, "path", "/var/data", slog::group("req", "id", 7));
    std::string m = text(b);
    std::smatch g;
    ASSERT_TRUE(std::regex_match(m, g, Rfc5424)) << m;
    EXPECT_EQ(g[1], std::to_string(19 * 8 + 4));
    EXPECT_EQ(g[3], "web-1");
    EXPECT_EQ(g[4], "api");
    EXPECT_EQ(g[5], std::to_string(io::pid()));
    EXPECT_EQ(g[6], "-");
    EXPECT_EQ(g[7], "-");
    EXPECT_EQ(g[8], "disk almost full free=1024 path=/var/data req.id=7");
}

// The severities of the levels, between the named ones the one below
TEST(Syslog_Test, Severities) {
    for (auto [l, sev] : std::vector<std::pair<int, int>>{{-8, 7}, {-4, 7}, {-1, 7}, {0, 6}, {2, 6}, {4, 4}, {7, 4}, {8, 3}, {12, 3}}) {
        io::buffer b;
        slog::logger log(slog::syslog(io::writer(b), {.app_name = "x", .hostname = "h"}), slog::level(-8));
        log.log(slog::level(l), "m");
        std::smatch g;
        std::string m = text(b);
        ASSERT_TRUE(std::regex_match(m, g, Rfc5424)) << m;
        EXPECT_EQ(std::stoi(g[1]), 8 + sev) << l;
    }
}

// Structured data under an SD-ID: names flattened, values escaped
TEST(Syslog_Test, StructuredData) {
    io::buffer b;
    slog::logger log(slog::syslog(io::writer(b), {.app_name = "api", .hostname = "h", .structured_data_id = "app@32473"}));
    log.error("payment failed", "order", 42, "note", "a \"quote\" \\ and ] bracket", slog::group("req", "path", "/x"));
    std::string m = text(b);
    std::smatch g;
    ASSERT_TRUE(std::regex_match(m, g, Rfc5424)) << m;
    EXPECT_EQ(g[7], R"([app@32473 order="42" note="a \"quote\" \\ and \] bracket" req.path="/x"])");
    EXPECT_EQ(g[8], "payment failed");
    io::buffer e;
    slog::logger empty(slog::syslog(io::writer(e), {.app_name = "api", .hostname = "h", .structured_data_id = "app@32473"}));
    empty.info("bare");
    EXPECT_NE(text(e).find(" [app@32473] bare"), std::string::npos);
}

// RFC 3164: the header, the tag and the pid, the hostname for a server
TEST(Syslog_Test, Rfc3164) {
    io::buffer b;
    slog::logger log(slog::syslog(io::writer(b), {.facility = slog::syslog::facility::daemon, .app_name = "cron", .hostname = "box", .format = slog::syslog::format::rfc3164}));
    log.info("job done", "n", 3);
    std::string m = text(b);
    std::regex r(R"(^<30>(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec) [ 1-3]\d \d\d:\d\d:\d\d box cron\[(\d+)\]: job done n=3$)");
    std::smatch g;
    ASSERT_TRUE(std::regex_match(m, g, r)) << m;
    EXPECT_EQ(g[2], std::to_string(io::pid()));
}

// Octet counting: the length, a space, the message; several in a row
TEST(Syslog_Test, OctetCounting) {
    io::buffer b;
    slog::logger log(slog::syslog(io::writer(b), {.app_name = "a", .hostname = "h", .octet_counting = true}));
    log.info("one");
    log.info("two", "k", "v");
    std::string all = text(b);
    size_t at = 0;
    std::vector<std::string> messages;
    while (at < all.size()) {
        size_t sp = all.find(' ', at);
        size_t len = std::stoul(all.substr(at, sp - at));
        messages.push_back(all.substr(sp + 1, len));
        at = sp + 1 + len;
    }
    ASSERT_EQ(messages.size(), 2u);
    EXPECT_TRUE(messages[0].ends_with(" - one"));
    EXPECT_TRUE(messages[1].ends_with(" - two k=v"));
    for (auto& m : messages) {
        EXPECT_TRUE(std::regex_match(m, Rfc5424)) << m;
    }
}

// The local path: a datagram a record, to the daemon standing in
TEST(Syslog_Test, LocalDatagrams) {
    Daemon d;
    auto s = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "svc", .format = slog::syslog::format::rfc3164});
    ASSERT_TRUE(s);
    slog::logger log(*s);
    log.warn("hello", "x", 1);
    log.error("again");
    std::string m1 = d.receive(), m2 = d.receive();
    EXPECT_TRUE(m1.starts_with("<12>")) << m1;
    EXPECT_TRUE(m1.ends_with(" svc[" + std::to_string(io::pid()) + "]: hello x=1")) << m1;
    EXPECT_EQ(m1.find(" h "), std::string::npos);   // no hostname: the daemon adds it
    EXPECT_TRUE(m2.ends_with("]: again"));
    EXPECT_EQ(s->dropped(), 0u);
    auto none = slog::detail::SyslogAccess::at("/nonexistent/socket", {});
    ASSERT_FALSE(none);
    EXPECT_TRUE(none.error().is_not_found());
    // the machine's own syslog, when it has one: a message goes
    auto system = slog::syslog::local();
    if (system) {
        slog::logger sys(*system);
        sys.debug("sgcl tests: a syslog probe");
        EXPECT_EQ(system->dropped(), 0u);
    }
}

// format::automatic, the default: RFC 3164 to the local daemon and RFC 5424
// to a writer, whatever else the options say (an app_name given alone once
// dropped local()'s default and sent RFC 5424 to the daemon); an explicit
// format is kept on either
TEST(Syslog_Test, AutomaticFormat) {
    EXPECT_EQ(slog::syslog::options().format, slog::syslog::format::automatic);
    Daemon d;
    auto local = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "api"});
    ASSERT_TRUE(local);
    slog::logger to_local(*local);
    to_local.info("local");
    std::string m = d.receive();
    std::regex rfc3164(R"(^<14>(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec) [ 1-3]\d \d\d:\d\d:\d\d api\[\d+\]: local$)");
    EXPECT_TRUE(std::regex_match(m, rfc3164)) << m;
    auto explicit5424 = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "api", .hostname = "h", .format = slog::syslog::format::rfc5424});
    ASSERT_TRUE(explicit5424);
    slog::logger to_5424(*explicit5424);
    to_5424.info("local 5424");
    m = d.receive();
    EXPECT_TRUE(std::regex_match(m, Rfc5424)) << m;
    io::buffer b;
    slog::logger remote(slog::syslog(io::writer(b), {.app_name = "api", .hostname = "h"}));
    remote.info("remote");
    EXPECT_TRUE(std::regex_match(text(b), Rfc5424)) << text(b);
    io::buffer b3164;
    slog::logger remote3164(slog::syslog(io::writer(b3164), {.app_name = "api", .hostname = "h", .format = slog::syslog::format::rfc3164}));
    remote3164.info("remote 3164");
    EXPECT_TRUE(text(b3164).starts_with("<14>")) << text(b3164);
    EXPECT_NE(text(b3164).find(" h api["), std::string::npos) << text(b3164);
}

namespace {
    struct Failing {
    public:
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte>) {
            return unexpected(io::error(io::errc::closed, "write"));
        }
    };
}

// A writer that fails: counted, nothing thrown
TEST(Syslog_Test, Dropped) {
    sgcl::tracked_ptr<Failing> f = make_tracked<Failing>();
    slog::syslog h(io::writer(f), {.app_name = "a", .hostname = "h"});
    slog::logger log(h);
    log.info("lost");
    log.info("lost too");
    EXPECT_EQ(h.dropped(), 2u);
    slog::syslog same = h;
    EXPECT_TRUE(same == h);
}

// Many threads over one stream: every message whole
TEST(Syslog_Test, ManyThreads) {
    io::buffer b;
    slog::syslog h(io::writer(b), {.app_name = "a", .hostname = "h", .octet_counting = true});
    std::vector<std::thread> ts;
    for (int t : range(8)) {
        ts.emplace_back([&, t] {
            slog::logger log(h);
            for (int i : range(200)) {
                log.info("m", "t", t, "i", i);
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    std::string all = text(b);
    size_t at = 0, count = 0;
    while (at < all.size()) {
        size_t sp = all.find(' ', at);
        size_t len = std::stoul(all.substr(at, sp - at));
        ASSERT_TRUE(std::regex_match(all.substr(sp + 1, len), Rfc5424));
        at = sp + 1 + len;
        ++count;
    }
    EXPECT_EQ(count, 1600u);
}

namespace {
    // The journal's fields of a datagram: KEY=value lines and the binary form
    std::vector<std::pair<std::string, std::string>> fields(const std::string& d) {
        std::vector<std::pair<std::string, std::string>> out;
        size_t at = 0;
        while (at < d.size()) {
            size_t nl = d.find('\n', at);
            size_t eq = d.find('=', at);
            if (eq != std::string::npos && eq < nl) {
                out.emplace_back(d.substr(at, eq - at), d.substr(eq + 1, nl - eq - 1));
                at = nl + 1;
            } else {
                std::string key = d.substr(at, nl - at);
                uint64_t n = 0;
                for (int i = 0; i < 8; ++i) {
                    n |= uint64_t(uint8_t(d[nl + 1 + i])) << (8 * i);
                }
                out.emplace_back(key, d.substr(nl + 9, n));
                at = nl + 9 + n + 1;
            }
        }
        return out;
    }
}

// journald: the native fields, names upper-cased, the binary form
TEST(Journald_Test, NativeProtocol) {
    Daemon d;
    auto j = slog::detail::SyslogAccess::journal_at(d.path.c_str(), "myapp");
    ASSERT_TRUE(j);
    slog::logger log(slog::options{.handler = *j, .source = true});
    log.warn("two\nlines", "user-id", 7, "path", "/a", slog::group("req", "method", "GET"), "_hidden", 1, "9lives", 2);
    auto f = fields(d.receive());
    std::map<std::string, std::string> m(f.begin(), f.end());
    EXPECT_EQ(m["MESSAGE"], "two\nlines");
    EXPECT_EQ(m["PRIORITY"], "4");
    EXPECT_EQ(m["SYSLOG_IDENTIFIER"], "myapp");
    EXPECT_EQ(m["SYSLOG_PID"], std::to_string(io::pid()));
    EXPECT_TRUE(m["CODE_FILE"].ends_with("syslog.cpp"));
    EXPECT_FALSE(m["CODE_LINE"].empty());
    EXPECT_EQ(m["USER_ID"], "7");
    EXPECT_EQ(m["PATH"], "/a");
    EXPECT_EQ(m["REQ_METHOD"], "GET");
    EXPECT_EQ(m["X_HIDDEN"], "1");
    EXPECT_EQ(m["X9LIVES"], "2");
    EXPECT_EQ(j->dropped(), 0u);
    auto real = slog::journald::open();
#if defined(__linux__)
    (void)real;   // a system with systemd has it; one without (a container) does not
#else
    EXPECT_FALSE(real);   // no journald here
#endif
}

// Audit io-slog 16: a message holding a line end (and a forged record after
// it) and other controls: escaped as \xHH in the datagram, no raw LF, no ESC
TEST(Syslog_Test, TheMessageEscaped) {
    Daemon d;
    auto s = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "svc", .format = slog::syslog::format::rfc3164});
    ASSERT_TRUE(s);
    slog::logger log(*s);
    log.info("a\n<34>Oct 11 22:14:15 host su: forged\x1b[2J\xc2\x9b" "end");
    std::string m = d.receive();
    EXPECT_EQ(m.find('\n'), std::string::npos) << m;
    EXPECT_EQ(m.find('\x1b'), std::string::npos) << m;
    EXPECT_EQ(m.find("\xc2\x9b"), std::string::npos) << m;
    EXPECT_TRUE(m.ends_with("]: a\\x0A<34>Oct 11 22:14:15 host su: forged\\x1B[2J\\xC2\\x9Bend")) << m;
    log.info("plain é text");   // nothing to escape: as it is
    EXPECT_TRUE(d.receive().ends_with("]: plain é text"));
    // RFC 5424 over a writer: the message and a structured value
    io::buffer b;
    slog::logger remote(slog::syslog(io::writer(b), {.app_name = "a", .hostname = "h", .structured_data_id = "x@1"}));
    remote.info("m\r\nn", "k", "v\n]\\x");
    std::string r = text(b);
    EXPECT_EQ(r.find('\n'), std::string::npos) << r;
    EXPECT_EQ(r.find('\r'), std::string::npos) << r;
    EXPECT_NE(r.find("[x@1 k=\"v\\\\x0A\\]\\\\x\"] m\\x0D\\x0An"), std::string::npos) << r;
    EXPECT_TRUE(std::regex_match(r, Rfc5424)) << r;
}

// Audit io-slog 16: APP-NAME, HOSTNAME and the RFC 3164 TAG made of
// printable US-ASCII without a space ("my app" shifted every later field),
// cut to 48, 255 and 32 characters, "-" for nothing printable left
TEST(Syslog_Test, TheHeaderFieldsSanitized) {
    io::buffer b;
    slog::logger log(slog::syslog(io::writer(b), {.app_name = "my app", .hostname = "a host\n"}));
    log.info("x");
    std::string m = text(b);
    std::smatch g;
    ASSERT_TRUE(std::regex_match(m, g, Rfc5424)) << m;
    EXPECT_EQ(g[3], "a_host_");
    EXPECT_EQ(g[4], "my_app");
    io::buffer longer;
    slog::logger log2(slog::syslog(io::writer(longer), {.app_name = string(std::string(100, 'n').c_str()), .hostname = string(std::string(300, 'h').c_str())}));
    log2.info("x");
    m = text(longer);
    ASSERT_TRUE(std::regex_match(m, g, Rfc5424)) << m;
    EXPECT_EQ(g[3].length(), 255);
    EXPECT_EQ(g[4].length(), 48);
    io::buffer tag;
    slog::logger log3(slog::syslog(io::writer(tag), {.app_name = "a:b[c] d", .hostname = "h", .format = slog::syslog::format::rfc3164}));
    log3.info("x");
    EXPECT_NE(text(tag).find(" h a_b_c__d["), std::string::npos) << text(tag);
    io::buffer tag32;
    slog::logger log4(slog::syslog(io::writer(tag32), {.app_name = string(std::string(40, 't').c_str()), .hostname = "h", .format = slog::syslog::format::rfc3164}));
    log4.info("x");
    EXPECT_NE(text(tag32).find(" h " + std::string(32, 't') + "["), std::string::npos) << text(tag32);
    io::buffer nothing;
    slog::logger log5(slog::syslog(io::writer(nothing), {.app_name = "\xc3\xa9", .hostname = "h"}));   // é: two bytes past ASCII
    log5.info("x");
    m = text(nothing);
    ASSERT_TRUE(std::regex_match(m, g, Rfc5424)) << m;
    EXPECT_EQ(g[4], "__");
}

// Audit io-slog 16: the daemon restarted (its socket closed and bound
// anew at the same path): the next record is sent to it, not dropped
TEST(Syslog_Test, ConnectedAgainAfterTheDaemonRestarts) {
    Daemon d;
    auto s = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "svc", .format = slog::syslog::format::rfc3164});
    ASSERT_TRUE(s);
    slog::logger log(*s);
    log.info("before");
    EXPECT_TRUE(d.receive().ends_with("]: before"));
    const int fd = slog::detail::SyslogAccess::descriptor(*s);
    EXPECT_TRUE(::fcntl(fd, F_GETFD) & FD_CLOEXEC);   // not inherited by a child (final review of P27)
    ::close(d.fd);
    ::unlink(d.path.c_str());
    d.fd = ::socket(AF_UNIX, SOCK_DGRAM, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::snprintf(a.sun_path, sizeof a.sun_path, "%s", d.path.c_str());
    ASSERT_EQ(::bind(d.fd, reinterpret_cast<sockaddr*>(&a), sizeof a), 0);
    timeval tv{2, 0};
    ::setsockopt(d.fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    log.info("after");
    log.info("and again");
    EXPECT_TRUE(d.receive().ends_with("]: after"));
    EXPECT_TRUE(d.receive().ends_with("]: and again"));
    EXPECT_EQ(s->dropped(), 0u);
    EXPECT_EQ(slog::detail::SyslogAccess::descriptor(*s), fd);   // the same number
    EXPECT_TRUE(::fcntl(fd, F_GETFD) & FD_CLOEXEC);   // dup2 cleared the flag: set again
    // the daemon gone for good: counted, nothing thrown
    ::close(d.fd);
    ::unlink(d.path.c_str());
    d.fd = -1;
    log.info("lost");
    EXPECT_EQ(s->dropped(), 1u);
}

namespace {
    // A datagram waiting at the daemon now, without waiting for one
    bool datagram_waiting(const Daemon& d) {
        char buf[16];
        return ::recv(d.fd, buf, sizeof buf, MSG_DONTWAIT | MSG_PEEK) >= 0;
    }

    // Whether a descriptor number is open in the process
    bool is_open(int fd) {
        return ::fcntl(fd, F_GETFD) != -1;
    }

    // The descriptors the process holds: the entries of /dev/fd
    int descriptors() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }
}

// close() releases the local socket at the call (module review D3, DESIGN
// 1005; RULES 3.13), through any copy of the handle, a moved-from one
// included (a handle's move copies its word: the same handler); a record
// after it is counted in dropped() as a failed send is, and sends nothing;
// a second close does nothing. Before: no close(), the socket held until a
// collection
TEST(Syslog_Test, CloseReleasesTheSocket) {
    Daemon d;
    const int open_before = descriptors();
    auto s = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "svc", .format = slog::syslog::format::rfc3164});
    ASSERT_TRUE(s);
    const int fd = slog::detail::SyslogAccess::descriptor(*s);
    EXPECT_EQ(descriptors(), open_before + 1);
    slog::logger log(*s);
    log.info("before");
    EXPECT_TRUE(d.receive().ends_with("]: before"));
    slog::syslog copy = *s;
    slog::syslog moved(std::move(copy));
    copy.close();   // the moved-from handle: the same handler
    EXPECT_FALSE(is_open(fd));
    EXPECT_EQ(descriptors(), open_before);
    log.info("after");
    EXPECT_EQ(s->dropped(), 1u);
    EXPECT_FALSE(datagram_waiting(d));
    moved.close();   // twice: nothing more
    s->close();
    log.info("after again");
    EXPECT_EQ(moved.dropped(), 2u);
    EXPECT_FALSE(datagram_waiting(d));
    EXPECT_EQ(descriptors(), open_before);
}

// Dropped without close(), the handler's socket goes with its state at a
// collection (the destructor as the net, RULES §7, DESIGN 1040)
TEST(Syslog_Test, ADroppedHandlerIsCollectedWithItsSocket) {
    Daemon d;
    collector::force_collect(true);
    const int open_before = descriptors();
    off_frame([&] {
        auto s = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "svc", .format = slog::syslog::format::rfc3164});
        ASSERT_TRUE(s);
        slog::logger(*s).info("once");
        auto j = slog::detail::SyslogAccess::journal_at(d.path.c_str(), "myapp");
        ASSERT_TRUE(j);
        EXPECT_EQ(descriptors(), open_before + 2);
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(descriptors(), open_before);
}

// The remote form: close() lets go of the writer, which stays the
// program's (not closed); a record after it is dropped and counted
TEST(Syslog_Test, CloseOfARemoteSyslog) {
    io::buffer b;
    slog::syslog h(io::writer(b), {.app_name = "a", .hostname = "h"});
    slog::logger log(h);
    log.info("one");
    const std::string sent = text(b);
    EXPECT_FALSE(sent.empty());
    h.close();
    log.info("two");
    EXPECT_EQ(h.dropped(), 1u);
    EXPECT_EQ(text(b), sent);
    h.close();
    EXPECT_EQ(h.dropped(), 1u);
    EXPECT_TRUE(b.write(string_view("still the program's")));   // the writer itself open
}

// A close while other threads send: the descriptor closed once, by the
// close or by the last send in flight; every record either sent or counted
TEST(Syslog_Test, CloseWhileThreadsSend) {
    Daemon d;
    auto s = slog::detail::SyslogAccess::at(d.path.c_str(), {.app_name = "svc", .format = slog::syslog::format::rfc3164});
    ASSERT_TRUE(s);
    const int fd = slog::detail::SyslogAccess::descriptor(*s);
    constexpr int Threads = 4;
    constexpr int Each = 2000;
    std::atomic<int> started{0};
    std::vector<std::thread> ts;
    for (int t = 0; t < Threads; ++t) {
        ts.emplace_back([&] {
            slog::logger log(*s);
            ++started;
            for (int i = 0; i < Each; ++i) {
                log.info("m");
            }
        });
    }
    while (started.load() < Threads) {
        std::this_thread::yield();
    }
    s->close();
    std::atomic<bool> done{false};
    std::thread reader([&] {
        char buf[512];
        while (!done.load()) {
            (void)::recv(d.fd, buf, sizeof buf, MSG_DONTWAIT);
        }
    });
    for (auto& t : ts) {
        t.join();
    }
    done = true;
    reader.join();
    EXPECT_FALSE(is_open(fd));
    EXPECT_GT(s->dropped(), 0u);   // the records after the close at least
}

TEST(Journald_Test, CloseReleasesTheSocket) {
    Daemon d;
    const int open_before = descriptors();
    auto j = slog::detail::SyslogAccess::journal_at(d.path.c_str(), "myapp");
    ASSERT_TRUE(j);
    EXPECT_EQ(descriptors(), open_before + 1);
    slog::logger log(slog::options{.handler = *j});
    log.info("before");
    EXPECT_FALSE(d.receive().empty());
    slog::journald copy = *j;
    slog::journald moved(std::move(copy));
    copy.close();
    EXPECT_EQ(descriptors(), open_before);
    log.info("after");
    EXPECT_EQ(j->dropped(), 1u);
    EXPECT_FALSE(datagram_waiting(d));
    moved.close();
    EXPECT_EQ(moved.dropped(), 1u);
    EXPECT_EQ(descriptors(), open_before);
}

// syslog's text and structured data and journald's fields read a value with
// the logger's list (module review D4, DESIGN 1005): a key on the list inside
// a map, a described type's field in a container, a document's member as a
// field and as the attribute's own value, written as [REDACTED]. Before:
// each of the four secrets in the message. Without a list all four are
// written: the handler reaches every one
TEST(Syslog_Test, AValueIsWrittenWithTheList) {
    const slog_test::Probe p = slog_test::probe();
    const encoding::json doc = slog_test::probe_document();
    for (const bool sd : {false, true}) {
        for (const bool list : {true, false}) {
            io::buffer b;
            slog::syslog h(io::writer(b), {.app_name = "api", .hostname = "h", .structured_data_id = sd ? "app@32473" : ""});
            slog::options o{.handler = h};
            if (!list) {
                o.redact = {};
            }
            slog::logger(o).info("m", "p", p, "doc", doc);
            const std::string m = text(b);
            EXPECT_EQ(slog_test::probe_leaks(m), list ? "" : "h3ad3r cr3d b0dy d0c") << sd << " " << m;
            EXPECT_EQ(m.find("[REDACTED") != std::string::npos, list) << m;   // structured data escapes its ] (RFC 5424 6.3.3)
        }
    }
}

TEST(Journald_Test, AValueIsWrittenWithTheList) {
    const slog_test::Probe p = slog_test::probe();
    const encoding::json doc = slog_test::probe_document();
    for (const bool list : {true, false}) {
        Daemon d;
        auto j = slog::detail::SyslogAccess::journal_at(d.path.c_str(), "myapp");
        ASSERT_TRUE(j);
        slog::options o{.handler = *j};
        if (!list) {
            o.redact = {};
        }
        slog::logger(o).info("m", "p", p, "doc", doc);
        const std::string m = d.receive();
        EXPECT_EQ(slog_test::probe_leaks(m), list ? "" : "h3ad3r cr3d b0dy d0c") << m;
        auto f = fields(m);
        std::map<std::string, std::string> by_name(f.begin(), f.end());
        if (list) {
            EXPECT_EQ(by_name["DOC"], slog_test::ProbeDocumentRedacted) << m;
        }
        j->close();
    }
}

namespace {
    // The frames of RFC 6587's octet counting (3.4.1: MSG-LEN SP
    // SYSLOG-MSG, MSG-LEN = NONZERO-DIGIT *DIGIT) read from a stream, as a
    // collector reads them: each frame whole, and whether the stream ended
    // at the end of a frame (not inside one, nor at a byte that starts none)
    struct Frames {
        std::vector<std::string> messages;
        bool clean_end = true;
    };

    Frames frames_of(const std::string& s) {
        Frames f;
        size_t i = 0;
        while (i < s.size()) {
            if (s[i] < '1' || s[i] > '9') {
                f.clean_end = false;
                return f;
            }
            size_t n = 0;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9' && n < (size_t(1) << 32)) {
                n = n * 10 + size_t(s[i++] - '0');
            }
            if (i == s.size() || s[i] != ' ' || s.size() - i - 1 < n) {
                f.clean_end = false;   // the stream ends inside the frame
                return f;
            }
            f.messages.push_back(s.substr(i + 1, n));
            i += 1 + n;
        }
        return f;
    }

    void three_messages(const slog::syslog& h) {
        slog::logger log(h);
        log.info("one");
        log.info("two", "k", "v");
        log.warn("three", "n", 3);
    }
}

// Octet counting over a stream that fails at every byte of three
// messages, the stream failing for good or taking writes again after the
// failure, its error carrying no count (as the library's streams report a
// failed write) or the count of what it kept: every frame a collector reads
// is a message the handler wrote whole, and what a cut frame leaves never
// reads as an RFC 5424 message. Every failed write lets the writer go,
// whatever its count says: the handler cannot tell a write that left
// nothing from one that left part of a frame when the error carries 0, so
// nothing more is written into that stream, and the stream ends where the
// failure left it, inside the cut frame or at a frame's end. dropped counts
// the message cut and every one the handler no longer wrote (the page: "the
// messages whose write failed")
TEST(Syslog_Test, AFrameCutByItsStreamNeverReadsAsAMessage) {
    slog_test::FixedTime at(int64_t(1767225600) * 1000000000);   // 2026-01-01T00:00:00Z
    const slog::syslog::options o{.app_name = "a", .hostname = "h", .octet_counting = true};
    io::buffer b;
    three_messages(slog::syslog(io::writer(b), o));
    const std::string all = text(b);
    const Frames whole = frames_of(all);
    ASSERT_TRUE(whole.clean_end) << all;
    ASSERT_EQ(whole.messages.size(), 3u) << all;
    std::vector<size_t> ends;   // where each frame ends in the stream
    for (size_t at = 0; const auto& m : whole.messages) {
        at += std::to_string(m.size()).size() + 1 + m.size();
        ends.push_back(at);
        ASSERT_TRUE(std::regex_match(m, Rfc5424)) << m;
    }
    size_t merged = 0;
    std::string example;
    for (size_t k = 0; k < all.size(); ++k) {
        for (bool counted : {false, true}) {
            for (bool goes_on : {false, true}) {
                sgcl::tracked_ptr<slog_test::CutSink> w = make_tracked<slog_test::CutSink>(k, goes_on, counted);
                slog::syslog h(io::writer(w), o);
                three_messages(h);
                const size_t cut = size_t(std::upper_bound(ends.begin(), ends.end(), k) - ends.begin());
                const bool at_a_frame = k == 0 || std::find(ends.begin(), ends.end(), k) != ends.end();
                const std::string how = "cut at " + std::to_string(k) + (counted ? ", counted" : "") + (goes_on ? ", going on" : "");
                EXPECT_EQ(w->taken, all.substr(0, k)) << how;
                EXPECT_EQ(h.dropped(), uint64_t(ends.size() - cut)) << how;
                EXPECT_EQ(w->writes_after, 0u) << how;   // the writer let go of
                const Frames f = frames_of(w->taken);
                EXPECT_EQ(f.clean_end, at_a_frame) << how;   // a stream ended inside a frame reads as cut
                for (const auto& m : f.messages) {
                    if (std::find(whole.messages.begin(), whole.messages.end(), m) == whole.messages.end() &&
                        std::regex_match(m, Rfc5424)) {
                        ++merged;
                        if (example.empty()) {
                            example = how + " of\n" + all + "\nthe stream holding\n" + w->taken + "\na frame read as a message:\n" + m;
                        }
                    }
                }
            }
        }
    }
    std::printf("[ cut frames ] %zu cuts, %zu frames read as RFC 5424 messages never written\n", all.size() * 4, merged);
    EXPECT_EQ(merged, 0u) << "a frame read as a message never written:\n" << example;
}

namespace {
    // A writer that breaks io::family::writer's contract: it takes half of
    // each write and says so with no error, as a program's stream may
    struct HalfSink {
    public:
        using families = sgcl::families<io::family::writer>;

        size_t writes = 0;
        std::string taken;   // plain: a test's; what the stream holds

        expected<size_t, io::error> write(span<const byte> d) {
            ++writes;
            const size_t n = d.size() / 2;
            taken.append(reinterpret_cast<const char*>(d.data()), n);
            return n;
        }
    };
}

// Without octet counting the remote stream carries each message raw: a
// write that failed after part of one lets the writer go all the same, and
// a write that comes back short with no error does too; the next messages
// are counted in dropped, never written after the part
TEST(Syslog_Test, APartWrittenLetsTheWriterGo) {
    slog_test::FixedTime at(int64_t(1767225600) * 1000000000);   // 2026-01-01T00:00:00Z
    const slog::syslog::options o{.app_name = "a", .hostname = "h"};
    io::buffer b;
    three_messages(slog::syslog(io::writer(b), o));
    const std::string all = text(b);
    ASSERT_GT(all.size(), 20u);
    sgcl::tracked_ptr<slog_test::CutSink> w = make_tracked<slog_test::CutSink>(10, true);
    slog::syslog h(io::writer(w), o);
    three_messages(h);
    EXPECT_EQ(w->taken, all.substr(0, 10));
    EXPECT_EQ(w->writes_after, 0u);
    EXPECT_EQ(h.dropped(), 3u);
    h.close();   // after the writer was let go of: nothing
    EXPECT_EQ(h.dropped(), 3u);

    sgcl::tracked_ptr<HalfSink> half = make_tracked<HalfSink>();
    slog::syslog s(io::writer(half), {.app_name = "a", .hostname = "h", .octet_counting = true});
    three_messages(s);
    EXPECT_EQ(half->writes, 1u);
    EXPECT_EQ(s.dropped(), 3u);
}

// RULES 7 "Network writes": the remote write path over a stream socket whose
// send buffer (2 KB) is smaller than each message (about 6 KB) and a reader
// that takes 512 bytes at a time, pausing between reads: every message goes
// to the system in parts, and the collector reads every frame whole, in
// order, nothing dropped
TEST(Syslog_Test, OctetCountingOverASmallSendBufferAndASlowReader) {
    slog_test::FixedTime at(int64_t(1767225600) * 1000000000);   // 2026-01-01T00:00:00Z
    int sv[2];
    ASSERT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
    int small = 2048;
    ASSERT_EQ(::setsockopt(sv[0], SOL_SOCKET, SO_SNDBUF, &small, sizeof small), 0);
    ASSERT_EQ(::setsockopt(sv[1], SOL_SOCKET, SO_RCVBUF, &small, sizeof small), 0);
    ASSERT_EQ(::fcntl(sv[0], F_SETFL, ::fcntl(sv[0], F_GETFL) | O_NONBLOCK), 0);   // served by the reactor
    std::string got;   // plain: the reader thread's, read after its join
    size_t reads = 0;
    std::thread reader([fd = sv[1], &got, &reads] {
        char buf[512];
        for (;;) {
            const ssize_t n = ::read(fd, buf, sizeof buf);
            if (n <= 0) {
                break;
            }
            got.append(buf, size_t(n));
            ++reads;
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });
    const slog::syslog::options o{.app_name = "a", .hostname = "h", .octet_counting = true};
    constexpr int Messages = 64;
    std::string want;
    {
        io::buffer whole;
        slog::syslog all(io::writer(whole), o);
        slog::logger log(all);
        for (int i = 0; i < Messages; ++i) {
            log.info("m", "i", i, "v", std::string(6000, char('a' + i % 26)));
        }
        want = text(whole);
    }
    io::file f = io::from_fd(sv[0], "pair");
    slog::syslog h(io::writer(f), o);
    {
        slog::logger log(h);
        for (int i = 0; i < Messages; ++i) {
            log.info("m", "i", i, "v", std::string(6000, char('a' + i % 26)));
        }
    }
    EXPECT_EQ(h.dropped(), 0u);
    h.close();
    ASSERT_TRUE(f.close());
    reader.join();
    ::close(sv[1]);
    const Frames fr = frames_of(got);
    EXPECT_TRUE(fr.clean_end);
    EXPECT_EQ(fr.messages.size(), size_t(Messages));
    EXPECT_EQ(got, want);
    EXPECT_GT(reads, size_t(Messages) * 6000 / 512);   // the reader took the stream in pieces
    std::printf("[ slow reader ] %zu bytes in %zu reads\n", got.size(), reads);
}

// The same over a TCP connection of the library on the loopback (RULES 7,
// "Network writes"): the client's send buffer and the collector's receive
// buffer made small (8 KB), the collector reading nothing while a message of
// 4 MiB is logged under a write deadline. The write sends part of the frame
// and fails at the deadline with an error that carries no count (net's
// set_write_deadline page: "A write that fails part way reports the error
// alone"). The program then moves its deadline on and logs again: the
// handler let the writer go at the failure, so the next message is dropped,
// never written after the cut frame, and what the collector reads ends
// inside that frame. No wall-clock assertion: the deadline only ends a write
// the stalled collector cannot take whole (4 MiB against buffers of 8 KB;
// the loopback took about 270 KB of a 1 MiB message in a run here, more than
// the two buffers, so the message is four times that). The deadline is set
// before the call, and net checks it before the first send too, so it must
// lie past what the steps before that send can take under any load: the
// message formatted, escaped and framed, a few passes over 4 MiB (a few ms
// in Release, tens of times that under a sanitizer or a loaded machine);
// 2 s is ten times the worst of those. The write then ends only at the
// deadline, since the collector reads nothing: the test lasts about 2 s
TEST(Syslog_Test, AFrameCutByATcpWriteDeadlineEndsTheStream) {
    auto shrink = [](const net::connection& c, int option) {
        const int fd = net::detail::ConnectionAccess::impl(c).socket_fd();
        ASSERT_GE(fd, 0);
        int bytes = 8 * 1024;
        ASSERT_EQ(::setsockopt(fd, SOL_SOCKET, option, &bytes, sizeof bytes), 0);
    };
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto c = net::tcp::connect(l->local_endpoint());
    ASSERT_TRUE(c);
    auto srv = l->accept();
    ASSERT_TRUE(srv);
    shrink(*c, SO_SNDBUF);
    shrink(*srv, SO_RCVBUF);
    const slog::syslog::options o{.app_name = "a", .hostname = "h", .octet_counting = true};
    slog::syslog h(io::writer(*c), o);
    const std::string big(size_t(4) << 20, 'x');
    {
        slog::logger log(h);
        c->set_write_deadline(clock::now() + std::chrono::seconds(2));
        log.info("one", "v", string_view(big));
        EXPECT_EQ(h.dropped(), 1u);
        c->set_write_deadline(time_point());   // the program moves its deadline on
        log.info("two");
        EXPECT_EQ(h.dropped(), 2u);   // the writer let go of at the failure
    }
    h.close();
    ASSERT_TRUE(c->close());   // the connection is the program's
    std::string got;   // what the collector reads, to the end of the stream
    char buf[65536];
    for (;;) {
        auto r = srv->read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
        if (!r || *r == 0) {
            break;
        }
        got.append(buf, *r);
    }
    ASSERT_TRUE(srv->close());
    ASSERT_TRUE(l->close());
    const Frames fr = frames_of(got);
    EXPECT_FALSE(fr.clean_end);   // the stream ends inside the cut frame
    EXPECT_TRUE(fr.messages.empty());
    ASSERT_GT(got.size(), 0u);   // part of the frame went
    EXPECT_LT(got.size(), big.size());
    const size_t sp = got.find(' ');
    ASSERT_NE(sp, std::string::npos);
    EXPECT_GT(std::stoull(got.substr(0, sp)), big.size());   // its length: the 4 MiB message's frame
    EXPECT_EQ(got.find("two"), std::string::npos) << "a frame followed the cut one";
    std::printf("[ tcp deadline ] %zu bytes read by the collector; dropped %llu\n", got.size(), (unsigned long long)h.dropped());
}
