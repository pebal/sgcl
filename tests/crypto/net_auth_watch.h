//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the watch over net's auth protocols and s3 (package 1607;
// net_secret_watch.h) needs beside the watch itself: secrets as text, made
// on the stack and zeroed there, with the forms a road writes them in (the
// form-urlencoded text of a token request's body, RFC 6749 2.3.1 and
// appendix B; the percent-encoded text of a query, RFC 3986 2.1), and a
// peer of the test's own that speaks HTTP/1.1 on a Unix socket in the
// test's temporary directory.
//
// Why a Unix socket: the roads of these areas send secrets in the clear on
// a hop (a token request's body, a client's Basic credentials, a bearer
// token), and the simulated network keeps a stream's bytes in managed
// segments it drops unzeroed (src/net/simulated_network_state.h), where the
// watch would find the network's copy, not the code under test's. On a
// Unix socket the bytes between the two ends are the kernel's. The peer
// reads and writes with plain system calls into buffers on its threads'
// stacks, zeroed before each thread ends, and allocates nothing that holds
// what it heard or said: what the watch finds is the library's.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/url.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace auth_watch {
    using namespace sgcl;

    // --- secrets as text --------------------------------------------------

    // A secret's text on the stack, zeroed when it goes
    template<size_t N>
    struct Text {
        char text[N] = {};
        size_t size = 0;

        Text() = default;
        Text(const Text&) = delete;
        Text& operator=(const Text&) = delete;

        ~Text() {
            crypto::detail::secure_zero(text, sizeof text);
        }

        std::string_view view() const noexcept {
            return std::string_view(text, size);
        }

        void put(std::string_view s) noexcept {
            if (size + s.size() > N) {
                ADD_FAILURE() << "a secret's text past its room of " << N;
                return;
            }
            std::memcpy(text + size, s.data(), s.size());
            size += s.size();
        }
    };

    // A token's text of n characters (RFC 6750's b64token): random letters
    // and digits with a '/', a '+' or a '=' every fourth character, so that
    // its form-urlencoded and its percent-encoded texts share no piece of
    // twelve bytes with it (each the watch searches apart), and no fixed
    // text of a case holds a piece of it
    template<size_t N>
    void make_token(Text<N>& t, size_t n) {
        static constexpr char Alnum[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        static constexpr char Marks[] = "/+=";
        unsigned char r[512];
        ASSERT_LE(n, sizeof r);
        ASSERT_LE(n, N);
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), n));
        for (size_t i = 0; i < n; ++i) {
            t.text[i] = i % 4 == 3 ? Marks[r[i] % 3] : Alnum[r[i] % 62];
        }
        t.size = n;
        crypto::detail::secure_zero(r, sizeof r);
    }

    // application/x-www-form-urlencoded (the URL standard's serializer, as
    // RFC 6749 2.3.1 and appendix B ask): letters, digits and "*-._" as
    // they are, a space '+', every other byte %XX in upper case
    template<size_t N>
    void put_form(Text<N>& out, std::string_view s) {
        static constexpr char Hex[] = "0123456789ABCDEF";
        for (const char ch : s) {
            const auto c = static_cast<unsigned char>(ch);
            const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '*' || c == '-' || c == '.' || c == '_';
            if (keep) {
                out.put(std::string_view(&ch, 1));
            } else if (c == ' ') {
                out.put("+");
            } else {
                const char e[3] = {'%', Hex[c >> 4], Hex[c & 15]};
                out.put(std::string_view(e, 3));
            }
        }
    }

    // A query's percent-encoding (RFC 3986 2.1, 2.3; AWS SigV4's
    // URI-encoding): the unreserved characters as they are, every other
    // byte %XX in upper case
    template<size_t N>
    void put_percent(Text<N>& out, std::string_view s) {
        static constexpr char Hex[] = "0123456789ABCDEF";
        for (const char ch : s) {
            const auto c = static_cast<unsigned char>(ch);
            const bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~';
            if (keep) {
                out.put(std::string_view(&ch, 1));
            } else {
                const char e[3] = {'%', Hex[c >> 4], Hex[c & 15]};
                out.put(std::string_view(e, 3));
            }
        }
    }

    // RFC 4648 4: base64 of bytes, with padding
    template<size_t N>
    void put_base64(Text<N>& out, std::string_view s) {
        static constexpr char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t i = 0;
        for (; i + 3 <= s.size(); i += 3) {
            const unsigned v = unsigned(uint8_t(s[i])) << 16 | unsigned(uint8_t(s[i + 1])) << 8 | uint8_t(s[i + 2]);
            const char q[4] = {B64[v >> 18], B64[(v >> 12) & 63], B64[(v >> 6) & 63], B64[v & 63]};
            out.put(std::string_view(q, 4));
        }
        if (s.size() - i == 1) {
            const unsigned v = unsigned(uint8_t(s[i])) << 16;
            const char q[4] = {B64[v >> 18], B64[(v >> 12) & 63], '=', '='};
            out.put(std::string_view(q, 4));
        } else if (s.size() - i == 2) {
            const unsigned v = unsigned(uint8_t(s[i])) << 16 | unsigned(uint8_t(s[i + 1])) << 8;
            const char q[4] = {B64[v >> 18], B64[(v >> 12) & 63], B64[(v >> 6) & 63], '='};
            out.put(std::string_view(q, 4));
        }
    }

    // --- the peer ---------------------------------------------------------

    // A request as the peer read it: views into its thread's buffer
    struct PeerRequest {
        std::string_view method;
        std::string_view target;
        std::string_view head;   // the fields' lines
        std::string_view body;

        std::string_view path() const noexcept {
            return target.substr(0, target.find('?'));
        }

        std::string_view query() const noexcept {
            const size_t q = target.find('?');
            return q == std::string_view::npos ? std::string_view() : target.substr(q + 1);
        }

        // A field's value, its name compared without case; "" when absent
        std::string_view header(std::string_view name) const noexcept {
            size_t at = 0;
            while (at < head.size()) {
                size_t end = head.find("\r\n", at);
                if (end == std::string_view::npos) {
                    end = head.size();
                }
                const std::string_view line = head.substr(at, end - at);
                const size_t colon = line.find(':');
                if (colon == name.size() && same(line.substr(0, colon), name)) {
                    std::string_view v = line.substr(colon + 1);
                    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) {
                        v.remove_prefix(1);
                    }
                    return v;
                }
                at = end + 2;
            }
            return {};
        }

        // A form field's value as it came, still escaped; "" when absent
        static std::string_view field(std::string_view form, std::string_view name) noexcept {
            size_t at = 0;
            while (at <= form.size()) {
                size_t end = form.find('&', at);
                if (end == std::string_view::npos) {
                    end = form.size();
                }
                const std::string_view pair = form.substr(at, end - at);
                if (pair.size() > name.size() && pair.substr(0, name.size()) == name && pair[name.size()] == '=') {
                    return pair.substr(name.size() + 1);
                }
                at = end + 1;
            }
            return {};
        }

    private:
        static bool same(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                const char x = char(a[i] >= 'A' && a[i] <= 'Z' ? a[i] + 32 : a[i]);
                const char y = char(b[i] >= 'A' && b[i] <= 'Z' ? b[i] + 32 : b[i]);
                if (x != y) {
                    return false;
                }
            }
            return true;
        }
    };

    // An answer the peer writes: its status, fields and body in its
    // thread's buffers
    class PeerAnswer {
    public:
        static constexpr size_t Room = 64 * 1024;

        ~PeerAnswer() {
            crypto::detail::secure_zero(_body, sizeof _body);
            crypto::detail::secure_zero(_fields, sizeof _fields);
        }

        void status(int s) noexcept {
            _status = s;
        }

        void header(std::string_view name, std::string_view value) noexcept {
            append(_fields, _fields_size, sizeof _fields, name);
            append(_fields, _fields_size, sizeof _fields, ": ");
            append(_fields, _fields_size, sizeof _fields, value);
            append(_fields, _fields_size, sizeof _fields, "\r\n");
        }

        void body(std::string_view text) noexcept {
            append(_body, _body_size, sizeof _body, text);
        }

        void json(std::string_view text) noexcept {
            header("Content-Type", "application/json");
            body(text);
        }

        // A HEAD's answer: the length of the body it describes, none sent
        void head_of(size_t n) noexcept {
            _head = n;
            _is_head = true;
        }

        // The whole answer into out: its size, 0 when it does not fit
        size_t write(char* out, size_t room) const noexcept {
            char line[96];
            const int n = std::snprintf(line, sizeof line, "HTTP/1.1 %d %s\r\nContent-Length: %zu\r\n", _status, _status < 300 ? "OK" : "Refused", _is_head ? _head : _body_size);
            const size_t need = size_t(n) + _fields_size + 2 + _body_size;
            if (n <= 0 || need > room) {
                return 0;
            }
            std::memcpy(out, line, size_t(n));
            std::memcpy(out + n, _fields, _fields_size);
            std::memcpy(out + n + _fields_size, "\r\n", 2);
            std::memcpy(out + n + _fields_size + 2, _body, _body_size);
            return need;
        }

        bool over() const noexcept {
            return _over;
        }

    private:
        void append(char* to, size_t& size, size_t room, std::string_view s) noexcept {
            if (size + s.size() > room) {
                _over = true;
                return;
            }
            std::memcpy(to + size, s.data(), s.size());
            size += s.size();
        }

        int _status = 200;
        char _fields[4096] = {};
        size_t _fields_size = 0;
        char _body[Room] = {};
        size_t _body_size = 0;
        size_t _head = 0;
        bool _is_head = false;
        bool _over = false;
    };

    // A peer of the test's own: HTTP/1.1 on a Unix socket at `path`, each
    // connection on a thread of its own, requests answered in turn (a body
    // by its Content-Length) by `serve`, which runs on those threads. Its
    // buffers on the threads' stacks, zeroed before each ends. stop() ends
    // the connections still open and joins
    class UnixHttpPeer {
    public:
        using Serve = std::function<void(const PeerRequest&, PeerAnswer&)>;

        UnixHttpPeer(std::string path, Serve serve)
        : _path(std::move(path)), _serve(std::move(serve)) {
            _listen = ::socket(AF_UNIX, SOCK_STREAM, 0);
            sockaddr_un a{};
            a.sun_family = AF_UNIX;
            if (_path.size() >= sizeof a.sun_path) {
                ADD_FAILURE() << "a Unix socket's path past its room: " << _path;
                return;
            }
            std::memcpy(a.sun_path, _path.data(), _path.size());
            (void)::unlink(_path.c_str());
            if (_listen < 0 || ::bind(_listen, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(_listen, 16) != 0) {
                ADD_FAILURE() << "the peer's socket at " << _path << ": " << std::strerror(errno);
                return;
            }
            _accepting = std::thread([this] { _accept_loop(); });
        }

        UnixHttpPeer(const UnixHttpPeer&) = delete;
        UnixHttpPeer& operator=(const UnixHttpPeer&) = delete;

        ~UnixHttpPeer() {
            stop();
        }

        void stop() {
            _stopping.store(true);
            if (_accepting.joinable()) {
                _accepting.join();
            }
            {
                std::lock_guard<std::mutex> l(_lock);
                for (int fd : _open) {
                    (void)::shutdown(fd, SHUT_RDWR);
                }
            }
            for (auto& t : _connections) {
                if (t.joinable()) {
                    t.join();
                }
            }
            _connections.clear();
            if (_listen >= 0) {
                (void)::close(_listen);
                _listen = -1;
                (void)::unlink(_path.c_str());
            }
        }

        size_t served() const noexcept {
            return _served.load();
        }

        size_t connections() const noexcept {
            return _accepted.load();
        }

        // A dial function that reaches this peer, whatever the URL's host
        net::http::dial_function dial() const {
            const string p(_path);
            return [p](const net::url&, async::stop_token) { return net::unix_domain::async_connect(p); };
        }

        const std::string& path() const noexcept {
            return _path;
        }

    private:
        static constexpr size_t In = 128 * 1024;

        void _accept_loop() {
            while (!_stopping.load()) {
                pollfd p = {_listen, POLLIN, 0};
                if (::poll(&p, 1, 20) <= 0) {
                    continue;
                }
                const int fd = ::accept(_listen, nullptr, nullptr);
                if (fd < 0) {
                    continue;
                }
                _accepted.fetch_add(1);
                std::lock_guard<std::mutex> l(_lock);
                _open.push_back(fd);
                _connections.emplace_back([this, fd] { _serve_connection(fd); });
            }
        }

        // Its bytes read into a buffer of this thread's stack
        void _serve_connection(int fd) {
            char in[In];
            char out[PeerAnswer::Room + 4096];
            size_t n = 0;
            for (;;) {
                size_t head_end = std::string_view(in, n).find("\r\n\r\n");
                while (head_end == std::string_view::npos) {
                    if (!_more(fd, in, n)) {
                        goto done;
                    }
                    head_end = std::string_view(in, n).find("\r\n\r\n");
                }
                {
                    const std::string_view all(in, head_end);
                    const size_t line_end = all.find("\r\n");
                    const std::string_view line = all.substr(0, line_end);
                    PeerRequest r;
                    const size_t sp1 = line.find(' ');
                    const size_t sp2 = line.find(' ', sp1 + 1);
                    r.method = line.substr(0, sp1);
                    r.target = line.substr(sp1 + 1, sp2 - sp1 - 1);
                    r.head = line_end == std::string_view::npos ? std::string_view() : all.substr(line_end + 2);
                    size_t length = 0;
                    for (const char c : r.header("Content-Length")) {
                        if (c >= '0' && c <= '9') {
                            length = length * 10 + size_t(c - '0');
                        }
                    }
                    const size_t body_at = head_end + 4;
                    if (body_at + length > In) {
                        ADD_FAILURE() << "a request past the peer's buffer";
                        goto done;
                    }
                    while (n < body_at + length) {
                        if (!_more(fd, in, n)) {
                            goto done;
                        }
                    }
                    r.body = std::string_view(in + body_at, length);
                    {
                        PeerAnswer a;
                        _serve(r, a);
                        EXPECT_FALSE(a.over()) << "an answer past the peer's room";
                        const size_t m = a.write(out, sizeof out);
                        _served.fetch_add(1);
                        if (m == 0 || !_all(fd, out, m)) {
                            goto done;
                        }
                    }
                    // the request's bytes dropped, the next one's moved down
                    const size_t used = body_at + length;
                    std::memmove(in, in + used, n - used);
                    n -= used;
                }
            }
        done:
            crypto::detail::secure_zero(in, sizeof in);
            crypto::detail::secure_zero(out, sizeof out);
            std::lock_guard<std::mutex> l(_lock);
            for (auto& f : _open) {
                if (f == fd) {
                    f = _open.back();
                    _open.pop_back();
                    break;
                }
            }
            (void)::close(fd);
        }

        // More bytes of the connection, waiting at most 30 s (a net)
        bool _more(int fd, char* in, size_t& n) {
            if (n == In) {
                return false;
            }
            pollfd p = {fd, POLLIN, 0};
            if (::poll(&p, 1, 30000) <= 0) {
                return false;
            }
            const ssize_t r = ::read(fd, in + n, In - n);
            if (r <= 0) {
                return false;
            }
            n += size_t(r);
            return true;
        }

        static bool _all(int fd, const char* p, size_t n) {
            while (n > 0) {
                const ssize_t w = ::write(fd, p, n);
                if (w <= 0) {
                    if (w < 0 && errno == EINTR) {
                        continue;
                    }
                    return false;
                }
                p += w;
                n -= size_t(w);
            }
            return true;
        }

        std::string _path;
        Serve _serve;
        int _listen = -1;
        std::atomic<bool> _stopping{false};
        std::atomic<size_t> _served{0};
        std::atomic<size_t> _accepted{0};
        std::thread _accepting;
        std::mutex _lock;
        std::vector<int> _open;
        std::vector<std::thread> _connections;
    };

    // An HTTP client of the program's that reaches the peer: no proxy of
    // the environment, a net of 60 s on the whole exchange
    inline net::http::client client_of(const UnixHttpPeer& peer) {
        net::http::client c;
        c.proxy = net::http::proxy();
        c.dial = peer.dial();
        c.timeout = std::chrono::seconds(60);
        return c;
    }

    // A GET of the test's own to a server on a Unix socket, with the
    // Authorization field given (none when empty), one request a connection: its bytes on this
    // thread's stack, zeroed, so that what the watch finds of a credential
    // the request carries is the server's. The status, or -1 when no answer
    // came within the net of 30 s
    inline int unix_get(const std::string& path, std::string_view target, std::string_view authorization, std::string_view host = "rs.test") {
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        if (fd < 0 || path.size() >= sizeof a.sun_path) {
            if (fd >= 0) {
                (void)::close(fd);
            }
            return -1;
        }
        std::memcpy(a.sun_path, path.data(), path.size());
        if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            (void)::close(fd);
            return -1;
        }
        Text<2048> req;
        req.put("GET ");
        req.put(target);
        req.put(" HTTP/1.1\r\nHost: ");
        req.put(host);
        req.put("\r\n");
        if (!authorization.empty()) {
            req.put("Authorization: ");
            req.put(authorization);
            req.put("\r\n");
        }
        req.put("Connection: close\r\n\r\n");
        char in[16384];
        size_t n = 0;
        bool sent = true;
        for (std::string_view rest = req.view(); sent && !rest.empty();) {
            const ssize_t w = ::write(fd, rest.data(), rest.size());
            if (w <= 0 && !(w < 0 && errno == EINTR)) {
                sent = false;
            } else if (w > 0) {
                rest.remove_prefix(size_t(w));
            }
        }
        while (sent && n < sizeof in) {
            pollfd p = {fd, POLLIN, 0};
            if (::poll(&p, 1, 30000) <= 0) {
                break;
            }
            const ssize_t r = ::read(fd, in + n, sizeof in - n);
            if (r <= 0) {
                break;
            }
            n += size_t(r);
        }
        (void)::close(fd);
        int status = -1;
        const std::string_view got(in, n);
        if (got.size() >= 12 && got.substr(0, 9) == "HTTP/1.1 ") {
            status = (got[9] - '0') * 100 + (got[10] - '0') * 10 + (got[11] - '0');
        }
        crypto::detail::secure_zero(in, sizeof in);
        return status;
    }
}
