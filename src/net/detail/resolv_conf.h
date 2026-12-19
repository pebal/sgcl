//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

#include <sgcl/core/clock.h>   // IWYU pragma: keep (needed by the simulation variant)
#include <sgcl/core/detail/settings.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)
#include <sgcl/net/ip.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

// /etc/resolv.conf, as resolv.conf(5) has it (and macOS's resolver(5)):
// what the stub resolver of net::dns takes from it
//
//   nameserver <address>          up to three (MAXNS), IPv4 or IPv6, a zone allowed
//   domain <name>                 the search list of that one name
//   search <name>...              the search list, up to six names (MAXDNSRCH)
//   port <n>                      the port of the servers (macOS), 53 by default
//   options ndots:n timeout:n attempts:n rotate use-vc
//
// ndots is capped at 15, timeout (seconds, per query) at 30 and at least 1,
// attempts at 5 and at least 1, as resolv.conf(5) caps them; a number
// that is not one reads as 0, as atoi reads it, and is then capped. The
// last of `domain` and `search` wins. A line that starts with '#' or ';' is
// a comment; a keyword it does not know is skipped. Without a search line
// the domain of the host's name is the search list (what follows the
// first dot of gethostname's; in a simulated run the run's machine's name,
// run_hostname.h), and without a nameserver line the server is
// the local machine's, 127.0.0.1 and ::1, as resolv.conf(5) says. Plain
// std types inside: the configuration is kept by a static, shared by every
// thread, and holds nothing of the collector's.
namespace sgcl::inline v1::net::detail {
    struct ResolvConf {
        std::vector<endpoint> servers;   // plain: the system's resolver configuration, a few servers (a static, process-wide) (DESIGN 886)
        // plain: the system's resolver configuration, a few search domains (a static, process-wide) (DESIGN 886)
        std::vector<std::string> search;   // each rooted, "corp.example."
        int ndots = 1;
        int timeout = 5;                   // seconds, for one query to one server
        int attempts = 2;                  // the rounds over the servers
        bool rotate = false;               // the servers in turn, a lookup starting at the next
        bool tcp = false;                  // use-vc: every query over TCP
        bool default_servers = false;      // no nameserver line: the local machine's
        bool search_given = false;         // a search or domain line: the host's domain is no part of it

        static constexpr size_t MaxServers = 3;
        static constexpr size_t MaxSearch = 6;
        static constexpr int MaxNdots = 15;
        static constexpr int MaxTimeout = 30;
        static constexpr int MaxAttempts = 5;
    };

    // The leading decimal digits of s, saturated; 0 when there are none
    SGCL_INLINE_HOT int resolv_number(std::string_view s) noexcept {
        long v = 0;
        for (char c : s) {
            if (c < '0' || c > '9') {
                break;
            }
            v = v * 10 + (c - '0');
            if (v > 1000000) {
                v = 1000000;
            }
        }
        return int(v);
    }

    SGCL_INLINE_HOT std::string resolv_rooted(std::string_view name) noexcept {
        std::string s(name);
        if (s.empty() || s.back() != '.') {
            s += '.';
        }
        return s;
    }

    // The search list of a configuration without a search line: the domain
    // of `hostname` (what follows its first dot), none for a name of one label
    inline void resolv_host_search(ResolvConf& c, std::string_view hostname) noexcept {
        if (c.search_given) {
            return;
        }
        c.search.clear();
        size_t dot = hostname.find('.');
        if (dot != std::string_view::npos && dot + 1 < hostname.size()) {
            std::string_view domain = hostname.substr(dot + 1);
            bool plain = true;
            for (char ch : domain) {
                plain = plain && uint8_t(ch) > ' ';
            }
            if (plain && domain != ".") {   // a name of one field, as a search line's
                c.search.push_back(resolv_rooted(domain));
            }
        }
    }

    // The text of a resolv.conf, what the file says alone: without a search
    // line the search list is left empty, for resolv_host_search
    inline ResolvConf parse_resolv_file(std::string_view text) noexcept {
        ResolvConf c;
        bool searched = false;
        int port = 53;
        std::vector<ip_address> addresses;
        while (!text.empty()) {
            size_t eol = text.find('\n');
            std::string_view line = text.substr(0, eol);
            text = eol == std::string_view::npos ? std::string_view() : text.substr(eol + 1);
            if (!line.empty() && (line[0] == '#' || line[0] == ';')) {
                continue;
            }
            std::string_view fields[16];
            size_t n = 0;
            size_t i = 0;
            while (i < line.size() && n < 16) {
                while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || line[i] == '\f' || line[i] == '\v')) {
                    ++i;
                }
                size_t start = i;
                while (i < line.size() && !(line[i] == ' ' || line[i] == '\t' || line[i] == '\r' || line[i] == '\f' || line[i] == '\v')) {
                    ++i;
                }
                if (i > start) {
                    fields[n++] = line.substr(start, i - start);
                }
            }
            if (n == 0) {
                continue;
            }
            std::string_view key = fields[0];
            if (key == "nameserver") {
                if (n > 1 && addresses.size() < ResolvConf::MaxServers) {
                    if (auto a = IpText::parse(fields[1])) {
                        addresses.push_back(*a);
                    }
                }
            } else if (key == "domain") {
                if (n > 1) {
                    c.search.clear();
                    if (fields[1] != ".") {   // the root: no search, as in a search line
                        c.search.push_back(resolv_rooted(fields[1]));
                    }
                    searched = true;
                }
            } else if (key == "search") {
                c.search.clear();
                for (size_t k = 1; k < n && c.search.size() < ResolvConf::MaxSearch; ++k) {
                    if (fields[k] == ".") {
                        continue;
                    }
                    c.search.push_back(resolv_rooted(fields[k]));
                }
                searched = true;
            } else if (key == "port") {
                if (n > 1) {
                    int p = resolv_number(fields[1]);
                    if (p > 0 && p <= 65535) {
                        port = p;
                    }
                }
            } else if (key == "options") {
                for (size_t k = 1; k < n; ++k) {
                    std::string_view o = fields[k];
                    if (o.substr(0, 6) == "ndots:") {
                        int v = resolv_number(o.substr(6));
                        c.ndots = v > ResolvConf::MaxNdots ? ResolvConf::MaxNdots : v;
                    } else if (o.substr(0, 8) == "timeout:") {
                        int v = resolv_number(o.substr(8));
                        c.timeout = v < 1 ? 1 : v > ResolvConf::MaxTimeout ? ResolvConf::MaxTimeout : v;
                    } else if (o.substr(0, 9) == "attempts:") {
                        int v = resolv_number(o.substr(9));
                        c.attempts = v < 1 ? 1 : v > ResolvConf::MaxAttempts ? ResolvConf::MaxAttempts : v;
                    } else if (o == "rotate") {
                        c.rotate = true;
                    } else if (o == "use-vc" || o == "usevc" || o == "tcp") {
                        c.tcp = true;
                    }
                }
            }
        }
        for (auto& a : addresses) {
            c.servers.push_back(endpoint(a, uint16_t(port)));
        }
        if (c.servers.empty()) {
            c.servers.push_back(endpoint(ip_address::loopback_v4(), uint16_t(port)));
            c.servers.push_back(endpoint(ip_address::loopback_v6(), uint16_t(port)));
            c.default_servers = true;
        }
        c.search_given = searched;
        return c;
    }

    // The text of a resolv.conf; `hostname` gives the search list when the
    // text has none
    inline ResolvConf parse_resolv_conf(std::string_view text, std::string_view hostname) noexcept {
        ResolvConf c = parse_resolv_file(text);
        resolv_host_search(c, hostname);
        return c;
    }

    // The order of the names a text stands for: -1 the name as given,
    // k >= 0 the name under the search list's k-th domain
    struct DnsSearchOrder {
        int order[ResolvConf::MaxSearch + 1];
        size_t count = 0;
    };

    SGCL_API DnsSearchOrder dns_search_order(const DnsNameText& info, const ResolvConf& conf) noexcept;

    inline std::string host_name() noexcept {
        char name[256];
        if (run_hostname(name, sizeof(name)) != 0) {
            return std::string();
        }
        name[sizeof(name) - 1] = 0;
        return std::string(name);
    }

    // The most of a resolver's file read: 64 KiB (a real resolv.conf holds
    // a few hundred bytes)
    inline constexpr size_t ResolvFileMax = 65536;

    // A file's text read to one byte past the bound: when it went past, the
    // file was not read to its end, and the line the bound cut is dropped
    // with everything after it, so that no line is taken that was not read
    // to its end (a cut "nameserver 10.0.0.123" would read as 10.0.0.1;
    // DESIGN 1582). The lines before it are kept: a file's servers stand at
    // its top
    inline void keep_whole_lines(std::string& text) noexcept {
        if (text.size() <= ResolvFileMax) {
            return;
        }
        const size_t end = text.rfind('\n', ResolvFileMax - 1);
        text.resize(end == std::string::npos ? 0 : end + 1);
    }

    // The file's text, at most 64 KiB of it in whole lines (keep_whole_lines);
    // empty when it cannot be read
    inline std::string read_small_file(const std::string& path) noexcept {
        std::string text;
        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            return text;
        }
        char buffer[4096];
        while (text.size() <= ResolvFileMax) {
            const size_t room = ResolvFileMax + 1 - text.size() < sizeof(buffer) ? ResolvFileMax + 1 - text.size() : sizeof(buffer);
            ssize_t n = ::read(fd, buffer, room);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                break;
            }
            text.append(buffer, size_t(n));
        }
        ::close(fd);
        keep_whole_lines(text);
        return text;
    }

#if SGCL_SIMULATION
    // The text of a file of the run's machine's disk (io's paths are the
    // machine's in a run), at most 64 KiB of it in whole lines
    // (keep_whole_lines); empty when it cannot be
    // read: in a run, on its thread, the resolver's configuration is the
    // machine's file or none, never the real file system's (DESIGN 1579)
    SGCL_API std::string read_machine_file(const std::string& path) noexcept;
#endif

    // The configuration of the file, read again when it changed: looked
    // at (stat) at most once in five seconds, as Go and glibc look. Each
    // reading a managed object, shared by the lookups that took it (a
    // lookup keeps the one it began with); the cache holds the last by a
    // root, its target plain data that reaches nothing back. What the file
    // says is kept apart from the host's domain, which a file without a
    // search line takes as its search list (DESIGN 1461): read when the file
    // is read, and in the simulation's variant at every get, on the caller's
    // thread, so a lookup in a run takes the run's machine's domain and one
    // outside a run the host's, whichever thread read the file first. In a
    // run, on its thread, the file is the run's machine's (its disk's, at
    // the same path, or none) and what it gives is kept under the machine's
    // key apart from the process's: one machine's file never serves another
    // machine's lookup, another run's or one outside a run (DESIGN 1579)
    class ResolvConfCache {
    public:
        tracked_ptr<const ResolvConf> get() noexcept {
            std::lock_guard lock(_m);
#if SGCL_SIMULATION
            auto now = sgcl::clock::now();   // the run's clock
            if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
                return _run_get(now);
            }
#else
            auto now = std::chrono::steady_clock::now();
#endif
            if (!_read || now - _checked >= std::chrono::seconds(5)) {
                _checked = now;
                _look();
            }
            if (_file.search_given) {
                if (!_conf) {
                    _conf.ptr() = make_tracked<ResolvConf>(_file);
                }
                return _conf.ptr();
            }
#if SGCL_SIMULATION
            std::string host = host_name();   // the run's machine's on its thread, the host's elsewhere
            if (_conf && host == _host) {
                return _conf.ptr();
            }
#else
            if (_conf) {
                return _conf.ptr();
            }
            std::string host = host_name();
#endif
            ResolvConf c = _file;
            resolv_host_search(c, host);
            _host = std::move(host);
            _conf.ptr() = make_tracked<ResolvConf>(std::move(c));
            return _conf.ptr();
        }

        // For the tests: another file, read at the next get()
        void set_path(std::string path) noexcept {
            std::lock_guard lock(_m);
            _path = std::move(path);
            _read = false;
            _conf.reset();
        }

        std::string path() noexcept {
            std::lock_guard lock(_m);
            return _path;
        }

    private:
#if SGCL_SIMULATION
        // The run's machine's file: read at the machine's first lookup,
        // again five seconds of the run's clock later (as the file is looked
        // at outside a run), and again whenever another machine of the run
        // looked something up in between (one slot, the last machine's),
        // its search list from the machine's host name when it has none
        tracked_ptr<const ResolvConf> _run_get(std::chrono::steady_clock::time_point now) noexcept {
            const uint64_t key = sim::detail::machine_key();
            if (!_run_conf || key != _run_key || now - _run_checked >= std::chrono::seconds(5)) {
                ResolvConf c = parse_resolv_file(read_machine_file(_path));
                resolv_host_search(c, host_name());
                _run_conf.ptr() = make_tracked<ResolvConf>(std::move(c));
                _run_key = key;
                _run_checked = now;
            }
            return _run_conf.ptr();
        }
#endif

        // The file looked at, and read again when its stamp changed
        void _look() noexcept {
            struct stat st = {};
            bool exists = ::stat(_path.c_str(), &st) == 0;
            Stamp stamp;
            if (exists) {
                stamp.size = int64_t(st.st_size);
                stamp.inode = uint64_t(st.st_ino);
#if defined(__APPLE__)
                stamp.mtime = int64_t(st.st_mtimespec.tv_sec) * 1000000000 + st.st_mtimespec.tv_nsec;
#else
                stamp.mtime = int64_t(st.st_mtim.tv_sec) * 1000000000 + st.st_mtim.tv_nsec;
#endif
            }
            if (_read && stamp == _stamp) {
                return;
            }
            _stamp = stamp;
            std::string text = exists ? read_small_file(_path) : std::string();
            _file = parse_resolv_file(text);
            _read = true;
            _conf.reset();
        }

        struct Stamp {
            int64_t size = -1;
            int64_t mtime = 0;
            uint64_t inode = 0;

            friend bool operator==(const Stamp&, const Stamp&) = default;
        };

        std::mutex _m;
        std::string _path = "/etc/resolv.conf";
        ResolvConf _file;                   // plain: what the file says, a few servers and names (DESIGN 886)
        std::string _host;                  // plain: the host name _conf's search list was taken from
        bool _read = false;
        root_ptr<const ResolvConf> _conf;
        std::chrono::steady_clock::time_point _checked;
        Stamp _stamp;
#if SGCL_SIMULATION
        root_ptr<const ResolvConf> _run_conf;   // the last run's machine's, under _run_key
        uint64_t _run_key = 0;
        std::chrono::steady_clock::time_point _run_checked;
#endif
    };

    SGCL_API ResolvConfCache& resolv_conf_cache() noexcept;
}
