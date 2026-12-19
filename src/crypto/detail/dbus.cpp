//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/dbus.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/dbus.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/park.h>
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail::dbus {
#if (!defined(_WIN32))
    void reserve_zeroed(std::vector<unsigned char>& v, size_t extra) {
        if (v.capacity() - v.size() >= extra) {
            return;
        }
        std::vector<unsigned char> n;
        n.reserve(std::max({v.capacity() * 2, v.size() + extra, size_t(256)}));
        n.assign(v.begin(), v.end());
        zero_room(v);
        v.swap(n);
    }

    void Writer::u32(uint32_t v) {
        align(4);
        need(4);
        for (int i = 0; i < 4; ++i) {
            b.push_back((unsigned char)(v >> (8 * i)));
        }
    }

    size_t Writer::begin_array(size_t element_alignment) {
        u32(0);
        const size_t at = b.size() - 4;
        align(element_alignment);
        _starts.push_back(b.size());
        return at;
    }

    void Writer::end_array(size_t at) {
        const size_t start = _starts.back();
        _starts.pop_back();
        const uint32_t n = uint32_t(b.size() - start);
        for (int i = 0; i < 4; ++i) {
            b[at + i] = (unsigned char)(n >> (8 * i));
        }
    }

    bool Reader::align(size_t n) {
        const size_t to = base + (at - base + n - 1) / n * n;
        if (to > size) {
            return ok = false;
        }
        at = to;
        return ok;
    }

    bool Reader::byte(uint8_t& v) {
        if (!ok || at + 1 > size) {
            return ok = false;
        }
        v = p[at++];
        return true;
    }

    bool Reader::u32(uint32_t& v) {
        if (!ok || !align(4) || at + 4 > size) {
            return ok = false;
        }
        v = uint32_t(p[at]) | uint32_t(p[at + 1]) << 8 | uint32_t(p[at + 2]) << 16 | uint32_t(p[at + 3]) << 24;
        at += 4;
        return true;
    }

    bool Reader::string(std::string_view& s) {
        uint32_t n;
        if (!u32(n) || n > size - at || size - at - n < 1 || p[at + n] != 0) {
            return ok = false;
        }
        s = std::string_view(reinterpret_cast<const char*>(p + at), n);
        at += n + 1;
        return true;
    }

    bool Reader::signature(std::string_view& s) {
        uint8_t n;
        if (!byte(n) || size_t(n) + 1 > size - at || p[at + n] != 0) {
            return ok = false;
        }
        s = std::string_view(reinterpret_cast<const char*>(p + at), n);
        at += size_t(n) + 1;
        return true;
    }

    bool Reader::array(size_t element_alignment, size_t& end) {
        uint32_t n;
        if (!u32(n) || !align(element_alignment) || n > size - at) {
            return ok = false;
        }
        end = at + n;
        return true;
    }

    bool Reader::skip(std::string_view& sig, int depth) {
        if (sig.empty() || depth > 32) {
            return ok = false;
        }
        const char t = sig[0];
        sig.remove_prefix(1);
        uint32_t u;
        uint8_t y;
        std::string_view s;
        switch (t) {
            case 'y': return byte(y);
            case 'b': case 'u': case 'i': return u32(u);
            case 'n': case 'q': {
                if (!align(2) || at + 2 > size) {
                    return ok = false;
                }
                at += 2;
                return true;
            }
            case 'x': case 't': case 'd': {
                if (!align(8) || at + 8 > size) {
                    return ok = false;
                }
                at += 8;
                return true;
            }
            case 's': case 'o': return string(s);
            case 'g': return signature(s);
            case 'v': {
                std::string_view inner;
                if (!signature(inner)) {
                    return false;
                }
                std::string_view rest = inner;
                return skip(rest, depth + 1) && rest.empty();
            }
            case 'a': {
                const std::string_view element = sig;
                std::string_view probe = element;
                if (!skip_signature(probe)) {
                    return ok = false;
                }
                const size_t len = element.size() - probe.size();
                size_t end;
                if (!array(alignment(element[0]), end)) {
                    return false;
                }
                while (at < end) {
                    std::string_view e = element.substr(0, len);
                    if (!skip(e, depth + 1)) {
                        return false;
                    }
                }
                sig = probe;
                return at == end || (ok = false);
            }
            case '(': case '{': {
                if (!struct_start()) {
                    return false;
                }
                const char close = t == '(' ? ')' : '}';
                if (!sig.empty() && sig[0] == close) {
                    return ok = false;   // an empty struct, which the specification forbids (and which reads no byte)
                }
                while (!sig.empty() && sig[0] != close) {
                    if (!skip(sig, depth + 1)) {
                        return false;
                    }
                }
                if (sig.empty()) {
                    return ok = false;
                }
                sig.remove_prefix(1);
                return true;
            }
            default:
                return ok = false;
        }
    }

    size_t Reader::alignment(char t) noexcept {
        switch (t) {
            case 'y': case 'g': case 'v': return 1;
            case 'n': case 'q': return 2;
            case 'x': case 't': case 'd': case '(': case '{': return 8;
            default: return 4;
        }
    }

    bool Reader::skip_signature(std::string_view& sig, int depth) noexcept {
        if (sig.empty() || depth > 32) {
            return false;
        }
        const char t = sig[0];
        sig.remove_prefix(1);
        if (t == 'a') {
            return skip_signature(sig, depth + 1);
        }
        if (t == '(' || t == '{') {
            // a struct of one type and more, a dict entry of a basic
            // key and one value (the specification): an empty one would
            // be an element of no bytes, an array of them endless
            const char close = t == '(' ? ')' : '}';
            if (t == '{' && (sig.empty() || std::string_view("ybnqiuxtdsogh").find(sig[0]) == std::string_view::npos)) {
                return false;
            }
            size_t fields = 0;
            while (!sig.empty() && sig[0] != close) {
                if (!skip_signature(sig, depth + 1)) {
                    return false;
                }
                ++fields;
            }
            if (sig.empty() || fields == 0 || (t == '{' && fields != 2)) {
                return false;
            }
            sig.remove_prefix(1);
            return true;
        }
        return std::string_view("ybnqiuxtdsogvh").find(t) != std::string_view::npos;
    }

    auto Message::body_reader() const noexcept -> Reader {
        Reader r;
        r.p = bytes.data();
        r.size = bytes.size();
        r.at = body;
        r.base = body;
        return r;
    }

    bool Connection::open(std::string_view address, std::string& why) {
        while (!address.empty()) {
            const size_t semi = address.find(';');
            const std::string_view one = address.substr(0, semi);
            address = semi == std::string_view::npos ? std::string_view() : address.substr(semi + 1);
            if (_connect(one)) {
                break;
            }
        }
        if (_fd < 0) {
            why = "no unix socket of the D-Bus address could be connected";
            return false;
        }
        // SASL (§Authentication): a NUL, AUTH EXTERNAL of the uid in hex, OK, BEGIN
        char auth[64];
        const std::string uid = std::to_string(::getuid());
        std::string hex;
        for (char c : uid) {
            std::snprintf(auth, sizeof auth, "%02x", unsigned((unsigned char)c));
            hex += auth;
        }
        const std::string hello = std::string(1, '\0') + "AUTH EXTERNAL " + hex + "\r\n";
        if (!_send(reinterpret_cast<const unsigned char*>(hello.data()), hello.size())) {
            why = "the bus closed during the authentication";
            return false;
        }
        std::string line;
        if (!_line(line) || line.rfind("OK ", 0) != 0) {
            why = "the bus refused the authentication: " + line;
            return false;
        }
        static constexpr char begin[] = "BEGIN\r\n";
        if (!_send(reinterpret_cast<const unsigned char*>(begin), sizeof begin - 1)) {
            why = "the bus closed during the authentication";
            return false;
        }
        Writer none;
        Message reply;
        if (!call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", "", none, reply, why)) {
            return false;
        }
        Reader r = reply.body_reader();
        std::string_view name;
        if (reply.signature == "s" && r.string(name)) {
            _name = name;
        }
        return true;
    }

    bool Connection::call(std::string_view destination, std::string_view path, std::string_view interface, std::string_view member,
              std::string_view signature, const Writer& body, Message& reply, std::string& why) {
        const uint32_t serial = ++_serial;
        if (!_send_message(serial, destination, path, interface, member, signature, body)) {
            why = "the bus closed the connection";
            return false;
        }
        for (int guard = 0; guard < 4096; ++guard) {
            Message m;
            if (!_receive(m, why)) {
                return false;
            }
            if (m.type == 4) {
                _signals.push_back(std::move(m));
                continue;
            }
            if ((m.type == 2 || m.type == 3) && m.reply_serial == serial) {
                if (m.type == 3) {
                    std::string_view text;
                    Reader r = m.body_reader();
                    why = m.error_name;
                    if (m.signature.rfind('s', 0) == 0 && r.string(text)) {
                        why += ": " + std::string(text);
                    }
                    return false;
                }
                reply = std::move(m);
                return true;
            }
        }
        why = "no reply from the bus";
        return false;
    }

    bool Connection::wait_signal(std::string_view path, std::string_view member, Message& out, int timeout_ms, std::string& why) {
        for (int guard = 0; guard < 1 << 20; ++guard) {
            for (size_t i = 0; i < _signals.size(); ++i) {
                if (_signals[i].path == path && _signals[i].member == member) {
                    out = std::move(_signals[i]);
                    _signals.erase(_signals.begin() + long(i));
                    return true;
                }
            }
            _signals.clear();
            pollfd pfd{_fd, POLLIN, 0};
            int ready = 1;
            if (_buffer.empty()) {
                sgcl::detail::parked([&] { ready = ::poll(&pfd, 1, timeout_ms); });   // waits for the prompt's answer: parked (DESIGN 598)
            }
            if (ready <= 0) {
                why = "no answer from the keyring's prompt";
                return false;
            }
            Message m;
            if (!_receive(m, why)) {
                return false;
            }
            if (m.type == 4) {
                _signals.push_back(std::move(m));
            }
        }
        why = "no answer from the keyring's prompt";
        return false;
    }

    bool Connection::_connect(std::string_view a) {
        if (a.rfind("unix:", 0) != 0) {
            return false;
        }
        a.remove_prefix(5);
        std::string path;
        bool abstract = false;
        while (!a.empty()) {
            const size_t comma = a.find(',');
            const std::string_view kv = a.substr(0, comma);
            a = comma == std::string_view::npos ? std::string_view() : a.substr(comma + 1);
            if (kv.rfind("path=", 0) == 0) {
                path = _unescape(kv.substr(5));
            } else if (kv.rfind("abstract=", 0) == 0) {
                path = _unescape(kv.substr(9));
                abstract = true;
            }
        }
        sockaddr_un sa{};
        sa.sun_family = AF_UNIX;
        const size_t offset = abstract ? 1 : 0;
        if (path.empty() || path.size() + offset >= sizeof sa.sun_path) {
            return false;
        }
#if !defined(__linux__)
        if (abstract) {
            return false;   // abstract sockets are Linux's
        }
#endif
        sgcl::detail::copy_bytes(sa.sun_path + offset, path.data(), path.size());
        const socklen_t len = socklen_t(offsetof(sockaddr_un, sun_path) + offset + path.size() + (abstract ? 0 : 1));
        const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) {
            return false;
        }
        int connected;
        sgcl::detail::parked([&] { connected = ::connect(fd, reinterpret_cast<const sockaddr*>(&sa), len); });   // a blocking socket: parked (DESIGN 598)
        if (connected != 0) {
            ::close(fd);
            return false;
        }
        _fd = fd;
        return true;
    }

    auto Connection::_unescape(std::string_view v) -> std::string {
        std::string out;
        for (size_t i = 0; i < v.size(); ++i) {
            if (v[i] == '%' && i + 2 < v.size()) {
                out += char(std::strtol(std::string(v.substr(i + 1, 2)).c_str(), nullptr, 16));
                i += 2;
            } else {
                out += v[i];
            }
        }
        return out;
    }

    bool Connection::_send(const unsigned char* p, size_t n) {
        while (n != 0) {
            ssize_t k;
            sgcl::detail::parked([&] { k = ::send(_fd, p, sgcl::detail::os::io_count(n), 0); });   // a blocking socket: parked (DESIGN 598)
            if (k < 0 && errno == EINTR) {
                continue;
            }
            if (k <= 0) {
                return false;
            }
            p += k;
            n -= size_t(k);
        }
        return true;
    }

    bool Connection::_fill(size_t n) {
        unsigned char chunk[4096];
        bool ok = true;
        while (_buffer.size() < n) {
            ssize_t k;
            sgcl::detail::parked([&] { k = ::recv(_fd, chunk, sizeof chunk, 0); });   // waits for the bus: parked (DESIGN 598)
            if (k < 0 && errno == EINTR) {
                continue;
            }
            if (k <= 0) {
                ok = false;
                break;
            }
            reserve_zeroed(_buffer, size_t(k));
            _buffer.insert(_buffer.end(), chunk, chunk + k);
        }
        // zeroed on every way out: the last chunk of a reply the bus cut
        // short may hold a secret (GetSecret's), RULES 3.17
        secure_zero(chunk, sizeof chunk);
        return ok;
    }

    bool Connection::_line(std::string& line) {
        for (int guard = 0; guard < 64; ++guard) {
            for (size_t i = 0; i + 1 < _buffer.size(); ++i) {
                if (_buffer[i] == '\r' && _buffer[i + 1] == '\n') {
                    line.assign(_buffer.begin(), _buffer.begin() + long(i));
                    _buffer.erase(_buffer.begin(), _buffer.begin() + long(i) + 2);
                    return true;
                }
            }
            if (_buffer.size() > 4096 || !_fill(_buffer.size() + 1)) {
                return false;
            }
        }
        return false;
    }

    bool Connection::_send_message(uint32_t serial, std::string_view destination, std::string_view path, std::string_view interface,
                       std::string_view member, std::string_view signature, const Writer& body, uint8_t type,
                       uint32_t reply_serial) {
        Writer h;
        h.byte('l');
        h.byte(type);
        h.byte(type == 1 ? 0 : 1);   // a return or a signal expects no reply
        h.byte(1);                   // the protocol's version
        h.u32(uint32_t(body.b.size()));
        h.u32(serial);
        const size_t fields = h.begin_array(8);
        auto field = [&](uint8_t code, char type_code, std::string_view value) {
            h.begin_struct();
            h.byte(code);
            h.signature(std::string_view(&type_code, 1));
            if (type_code == 'g') {
                h.signature(value);
            } else {
                h.string(value);
            }
        };
        if (!path.empty()) {
            field(1, 'o', path);
        }
        if (!interface.empty()) {
            field(2, 's', interface);
        }
        if (!member.empty()) {
            field(3, 's', member);
        }
        if (reply_serial != 0) {
            h.begin_struct();
            h.byte(5);
            h.signature("u");
            h.u32(reply_serial);
        }
        if (!destination.empty()) {
            field(6, 's', destination);
        }
        if (!signature.empty()) {
            field(8, 'g', signature);
        }
        h.end_array(fields);
        h.align(8);
        h.need(body.b.size());
        h.b.insert(h.b.end(), body.b.begin(), body.b.end());
        return _send(h.b.data(), h.b.size());
    }

    bool Connection::_receive(Message& m, std::string& why) {
        if (!_fill(16)) {
            why = "the bus closed the connection";
            return false;
        }
        if (_buffer[0] != 'l' && _buffer[0] != 'B') {
            why = "the bus sent what is not a message";
            return false;
        }
        const bool le = _buffer[0] == 'l';
        auto word = [&](size_t at) {
            return le ? uint32_t(_buffer[at]) | uint32_t(_buffer[at + 1]) << 8 | uint32_t(_buffer[at + 2]) << 16 | uint32_t(_buffer[at + 3]) << 24
                      : uint32_t(_buffer[at + 3]) | uint32_t(_buffer[at + 2]) << 8 | uint32_t(_buffer[at + 1]) << 16 | uint32_t(_buffer[at]) << 24;
        };
        const uint32_t body_size = word(4), fields_size = word(12);
        if (!le || body_size > (1u << 27) || fields_size > (1u << 26)) {
            why = "a message of the bus the client does not read (big-endian or too large)";
            return false;
        }
        const size_t header = (16 + size_t(fields_size) + 7) / 8 * 8;
        const size_t total = header + body_size;
        if (!_fill(total)) {
            why = "the bus closed the connection";
            return false;
        }
        // the serial read before the message leaves the buffer: after the
        // erase, word() would read the next message's bytes, or past the
        // buffer's end (ASan's container-overflow)
        m.serial = word(8);
        if (_buffer.size() == total) {
            // the buffer holds this message alone: it becomes the message's,
            // not copied, and the connection keeps no room of it
            m.bytes.swap(_buffer);
            std::vector<unsigned char>().swap(_buffer);
        } else {
            m.bytes.assign(_buffer.begin(), _buffer.begin() + long(total));
            const size_t left = _buffer.size() - total;
            _buffer.erase(_buffer.begin(), _buffer.begin() + long(total));
            // the bytes the erase left past the end (the message's, or
            // what followed it) zeroed where they lie
            _buffer.resize(left + total);
            secure_zero(_buffer.data() + left, total);
            _buffer.resize(left);
            if (_buffer.capacity() > sgcl::detail::BufferKeep && _buffer.size() <= sgcl::detail::BufferKeep / 2) {
                // the start of the next message alone kept, in a room of its size; the old room zeroed
                std::vector<unsigned char> kept(_buffer);
                zero_room(_buffer);
                _buffer.swap(kept);
            }
        }
        m.type = m.bytes[1];
        m.body = header;
        Reader r;
        r.p = m.bytes.data();
        r.size = 16 + size_t(fields_size);
        r.at = 16;
        while (r.ok && r.at < r.size) {
            uint8_t code;
            std::string_view sig, s;
            if (!r.struct_start() || !r.byte(code) || !r.signature(sig)) {
                break;
            }
            if (sig == "u" && code == 5) {
                r.u32(m.reply_serial);
            } else if ((sig == "s" || sig == "o") && r.string(s)) {
                if (code == 1) {
                    m.path = s;
                } else if (code == 2) {
                    m.interface = s;
                } else if (code == 3) {
                    m.member = s;
                } else if (code == 4) {
                    m.error_name = s;
                } else if (code == 7) {
                    m.sender = s;
                }
            } else if (sig == "g" && r.signature(s)) {
                if (code == 8) {
                    m.signature = s;
                }
            } else {
                std::string_view rest = sig;
                r.skip(rest);
            }
        }
        if (!r.ok) {
            why = "a message of the bus the client could not read";
            return false;
        }
        return true;
    }
#endif
}
