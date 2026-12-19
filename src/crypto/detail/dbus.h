//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#if !defined(_WIN32)

#include <sgcl/crypto/secure_zero.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utility>
#include <vector>

// A minimal D-Bus client (the D-Bus Specification 0.43): what the Secret
// Service is spoken to with (keyring_platform.h), nothing more. A connection
// to a bus's unix socket (unix:path= and, on Linux, unix:abstract=), the
// SASL EXTERNAL authentication with the process's uid, Hello, method calls
// with their replies, and the signals of a match rule. Messages are
// little-endian; the marshalling covers the types the Secret Service uses —
// y b u s o g, arrays, structs, dict entries and variants — each aligned
// to its boundary from the start of the message (§Marshaling). The writer
// is a byte buffer with the alignment it pads to; the reader a cursor that
// checks every length against what is left and fails, never reads past.
//
// Blocking, one call at a time, a connection per keyring call: the
// keyring's calls are rare and may wait for the user anyway.
namespace sgcl::inline v1::crypto::detail::dbus {
    // The buffers of a message may hold a secret (the Secret Service's
    // CreateItem carries it, GetSecret's reply brings it: RULES 3.17), so
    // none of them gives a block back with bytes in it: every byte of v's
    // room zeroed (its size first grown to its capacity, so that the bytes
    // past its end are written as its elements), v left empty, its block kept
    inline void zero_room(std::vector<unsigned char>& v) noexcept {
        v.resize(v.capacity());   // within the capacity: no allocation
        if (!v.empty()) {
            secure_zero(v.data(), v.size());
        }
        v.clear();
    }

    // Room for extra more bytes in v; a growth copies v into a new block
    // (twice the room, at least 256 bytes) and zeroes the old one before it
    // is freed, where the vector's own growth would free it as it is
    SGCL_API void reserve_zeroed(std::vector<unsigned char>& v, size_t extra);

    // A message's body being written: values appended, each at its alignment.
    // Its buffer grows through reserve_zeroed and is zeroed when it goes
    class Writer {
    public:
        std::vector<unsigned char> b;
        size_t base = 0;   // where the alignment counts from (the body's start in a message)

        Writer() = default;
        Writer(const Writer&) = delete;
        Writer& operator=(const Writer&) = delete;

        void align(size_t n) {
            need(n);
            while ((b.size() - base) % n != 0) {
                b.push_back(0);
            }
        }

        void byte(uint8_t v) {
            need(1);
            b.push_back(v);
        }

        SGCL_API void u32(uint32_t v);

        void boolean(bool v) {
            u32(v ? 1 : 0);
        }

        // s and o: a length, the bytes, a NUL
        void string(std::string_view s) {
            u32(uint32_t(s.size()));
            need(s.size() + 1);
            b.insert(b.end(), s.begin(), s.end());
            b.push_back(0);
        }

        // g: a byte of length, the bytes, a NUL
        void signature(std::string_view s) {
            need(s.size() + 2);
            b.push_back((unsigned char)s.size());
            b.insert(b.end(), s.begin(), s.end());
            b.push_back(0);
        }

        // ay
        void bytes(const unsigned char* p, size_t n) {
            u32(uint32_t(n));
            need(n);
            b.insert(b.end(), p, p + n);
        }

        // Room for n more bytes, the old block zeroed if it grows
        void need(size_t n) {
            if (b.capacity() - b.size() < n) {
                reserve_zeroed(b, n);
            }
        }

        // An array: its length patched in when it ends, its elements from
        // their first alignment (the padding before the first element is not
        // counted in the length)
        SGCL_API size_t begin_array(size_t element_alignment);

        SGCL_API void end_array(size_t at);

        void begin_struct() {
            align(8);
        }

        ~Writer() {
            zero_room(b);
        }

    private:
        std::vector<size_t> _starts;
    };

    // A cursor over a received message: false from every read once anything
    // did not fit, and nothing read past the end
    class Reader {
    public:
        const unsigned char* p = nullptr;
        size_t size = 0;
        size_t at = 0;
        size_t base = 0;
        bool ok = true;

        SGCL_API bool align(size_t n);

        SGCL_API bool byte(uint8_t& v);

        SGCL_API bool u32(uint32_t& v);

        SGCL_API bool string(std::string_view& s);

        SGCL_API bool signature(std::string_view& s);

        // An array's length and the end of its elements
        SGCL_API bool array(size_t element_alignment, size_t& end);

        bool struct_start() {
            return align(8);
        }

        // Skips one complete value of the signature at sig (advanced past it)
        SGCL_API bool skip(std::string_view& sig, int depth = 0);

        // The alignment of a type by its first character
        SGCL_API static size_t alignment(char t) noexcept;

        // One complete type of a signature skipped
        SGCL_API static bool skip_signature(std::string_view& sig, int depth = 0) noexcept;
    };

    // What came back: its type (2 a return, 3 an error, 4 a signal), the
    // serial it answers, its signature, its error name, its member and path
    // (of a signal), and the bytes of the whole message with the body's start
    struct Message {
        uint8_t type = 0;
        uint32_t reply_serial = 0;
        std::string signature;
        std::string error_name;
        std::string member;
        std::string path;
        std::string interface;
        std::string sender;
        uint32_t serial = 0;
        std::vector<unsigned char> bytes;
        size_t body = 0;

        SGCL_API Reader body_reader() const noexcept;

        Message() = default;
        Message(const Message&) = delete;
        Message& operator=(const Message&) = delete;

        // A move hands the bytes' block over; an assignment zeroes the
        // target's own first (a vector's assignment would reuse or free it
        // as it is)
        Message(Message&& o) noexcept = default;

        Message& operator=(Message&& o) noexcept {
            if (this != &o) {
                zero_room(bytes);
                type = o.type;
                reply_serial = o.reply_serial;
                signature = std::move(o.signature);
                error_name = std::move(o.error_name);
                member = std::move(o.member);
                path = std::move(o.path);
                interface = std::move(o.interface);
                sender = std::move(o.sender);
                serial = o.serial;
                bytes = std::move(o.bytes);
                body = o.body;
            }
            return *this;
        }

        ~Message() {
            zero_room(bytes);
        }
    };

    // A connection to a bus
    class Connection {
    public:
        Connection() = default;
        Connection(const Connection&) = delete;
        Connection& operator=(const Connection&) = delete;

        ~Connection() {
            if (_fd >= 0) {
                ::close(_fd);
            }
            zero_room(_buffer);   // what was read past the last message: a reply may hold a secret
        }

        // Connected and authenticated to the bus at address (a D-Bus server
        // address: the first unix:path= or unix:abstract= of its list),
        // Hello sent; false with why when not
        SGCL_API bool open(std::string_view address, std::string& why);

        // A method call and its reply (a return; an error is false with its
        // name and message in why). Signals that come in between are kept
        // for wait_signal
        SGCL_API bool call(std::string_view destination, std::string_view path, std::string_view interface, std::string_view member,
                  std::string_view signature, const Writer& body, Message& reply, std::string& why);

        // The next signal named member on path, waiting up to timeout_ms (a
        // prompt waits for the user: long)
        SGCL_API bool wait_signal(std::string_view path, std::string_view member, Message& out, int timeout_ms, std::string& why);

        // The next message, whatever it is (a service's loop; the tests' fake)
        bool receive(Message& m, std::string& why) {
            return _receive(m, why);
        }

        // A reply to the call of serial from sender, with a body
        bool reply(std::string_view sender, uint32_t serial, std::string_view signature, const Writer& body) {
            return _send_message(++_serial, sender, {}, {}, {}, signature, body, 2, serial);
        }

        // A signal of path, interface and member
        bool signal(std::string_view path, std::string_view interface, std::string_view member, std::string_view signature, const Writer& body) {
            return _send_message(++_serial, {}, path, interface, member, signature, body, 4, 0);
        }

        // Both directions shut: a receive waiting on another thread returns
        void shutdown() noexcept {
            if (_fd >= 0) {
                ::shutdown(_fd, SHUT_RDWR);
            }
        }

        // The connection's name on the bus, Hello's answer
        const std::string& unique_name() const noexcept {
            return _name;
        }

    private:
        int _fd = -1;
        uint32_t _serial = 0;
        std::string _name;
        std::vector<unsigned char> _buffer;   // what was read past the last message: grown through reserve_zeroed, its erased bytes zeroed
        std::vector<Message> _signals;

        SGCL_API bool _connect(std::string_view a);

        // An address's value: %xx escapes (§Server Addresses)
        SGCL_API static std::string _unescape(std::string_view v);

        SGCL_API bool _send(const unsigned char* p, size_t n);

        // Enough bytes in _buffer, read from the socket as they come
        SGCL_API bool _fill(size_t n);

        SGCL_API bool _line(std::string& line);

        // A message of type (1 a call, 2 a return, 4 a signal): the header's
        // fields that are given, the body after it at a multiple of 8
        SGCL_API bool _send_message(uint32_t serial, std::string_view destination, std::string_view path, std::string_view interface,
                           std::string_view member, std::string_view signature, const Writer& body, uint8_t type = 1,
                           uint32_t reply_serial = 0);

        SGCL_API bool _receive(Message& m, std::string& why);
    };
}

#endif
