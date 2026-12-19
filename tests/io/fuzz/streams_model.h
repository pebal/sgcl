//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the two streams harnesses share (streams_fuzz.cpp over a synchronous
// source, streams_async_fuzz.cpp over a class with async_read alone): the
// input's header, the sources that hand the data out in the pieces it
// gives, the operations of a buffered_reader held to a model that is only a
// position in the data, and the lines the data must split into.
//
// The input: a mode byte (bit 0: a line bound, bit 1: an io::buffer for the
// source of the operations; streams_fuzz.cpp only), the bound, four piece
// sizes (1..9436 bytes, so that reads cross the 8 KB block of a
// buffered_reader both ways), the count of operations, two bytes an
// operation, then the data.
#pragma once

#include <sgcl/io/buffered.h>
#include <sgcl/io/stream.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

namespace streams_fuzz {
    using namespace sgcl;

    inline void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The input's header and where its operations and data lie; ok is
    // false for an input too short to hold one
    struct Input {
        bool ok = false;
        uint8_t mode = 0;
        uint8_t bound = 0;   // data[1]: the line bound, the copy's limit, the multi_reader's cut
        size_t max_line = 0;
        size_t sizes[4] = {1, 1, 1, 1};
        size_t ops = 0;
        const uint8_t* op = nullptr;
        const uint8_t* p = nullptr;
        size_t n = 0;
    };

    inline Input parse(const uint8_t* data, size_t size) {
        Input in;
        if (size < 7) {
            return in;
        }
        in.ok = true;
        in.mode = data[0];
        in.bound = data[1];
        in.max_line = (in.mode & 1) ? size_t(data[1]) * 4 + 1 : 0;
        for (int i = 0; i < 4; ++i) {
            in.sizes[i] = size_t(data[2 + i]) * 37 + 1;
        }
        in.ops = std::min<size_t>(data[6], (size - 7) / 2);
        in.op = data + 7;
        in.p = in.op + 2 * in.ops;
        in.n = size_t(data + size - in.p);
        return in;
    }

    // The data handed out in pieces of the given sizes (never 0 before
    // the end); lives on the harness's stack, the reader holds a pointer
    struct Pieces {
        const uint8_t* p = nullptr;
        size_t n = 0;
        size_t at = 0;
        size_t sizes[4] = {1, 1, 1, 1};
        size_t k = 0;

        io::reader reader() {
            return io::reader([this](span<byte> b) -> size_t {
                size_t m = std::min({b.size(), sizes[k++ % 4], n - at});
                std::memcpy(b.data(), p + at, m);
                at += m;
                return m;
            });
        }
    };

    inline Pieces pieces(const Input& in, const uint8_t* q, size_t m) {
        Pieces s;
        s.p = q;
        s.n = m;
        std::copy(in.sizes, in.sizes + 4, s.sizes);
        return s;
    }

    // The same pieces from a class with the asynchronous half alone
    struct AsyncPieces {
        using families = sgcl::families<io::family::reader>;

        const uint8_t* p = nullptr;
        size_t n = 0;
        size_t at = 0;
        size_t sizes[4] = {};
        size_t k = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> b) {
            size_t m = std::min({b.size(), sizes[k++ % 4], n - at});
            if (m) {
                std::memcpy(b.data(), p + at, m);
            }
            at += m;
            co_return m;
        }
    };

    // A value over a class with async_read alone handing out the data
    // [q, q + m) in the input's pieces; the class holds its own copy of them
    inline io::reader async_source(const Input& in, const uint8_t* q, size_t m) {
        AsyncPieces a;
        a.p = q;
        a.n = m;
        std::copy(in.sizes, in.sizes + 4, a.sizes);
        return io::reader(make_tracked<AsyncPieces>(a));
    }

    inline bool same(const void* a, const uint8_t* b, size_t n) {
        return n == 0 || std::memcmp(a, b, n) == 0;
    }

    // The model: the reader's position in the data
    struct Model {
        const uint8_t* p;
        size_t n;
        size_t at = 0;

        size_t left() const {
            return n - at;
        }

        // The token up to the delimiter (its length without it, and
        // whether it was found)
        size_t token(char d, bool& found) const {
            auto q = static_cast<const uint8_t*>(std::memchr(p + at, uint8_t(d), left()));
            found = q != nullptr;
            return found ? size_t(q - (p + at)) : left();
        }
    };

    // One operation, the model moved as the reader must have moved
    inline void step(const io::buffered_reader& r, Model& m, uint8_t op, uint8_t arg, size_t max_line) {
        switch (op % 8) {
        case 0: {   // read
            std::vector<uint8_t> b(size_t(arg) * 37 + 1);
            auto got = r.read(span<byte>(reinterpret_cast<byte*>(b.data()), b.size()));
            check(got.has_value());
            if (m.left() == 0) {
                check(*got == 0);
            } else {
                check(*got >= 1 && *got <= std::min(b.size(), m.left()));
                check(same(b.data(), m.p + m.at, *got));
            }
            m.at += *got;
            return;
        }
        case 1:     // read_line
        case 2: {   // read_until
            const bool line = op % 8 == 1;
            const char d = line ? '\n' : char(arg);
            bool found = false;
            const size_t len = m.token(d, found);
            auto got = line ? r.read_line() : r.read_until(d);
            if (max_line && len > max_line) {
                check(!got && got.error().code() == io::errc::line_too_long);
                m.at += len + (found ? 1 : 0);   // skipped whole
                return;
            }
            check(got.has_value());
            if (m.left() == 0) {
                check(!*got);
                return;
            }
            check(bool(*got));
            size_t want = len + (!line && found ? 1 : 0);
            if (line && want > 0 && m.p[m.at + want - 1] == '\r') {
                --want;
            }
            check((*got)->size() == want && same((*got)->data(), m.p + m.at, want));
            m.at += len + (found ? 1 : 0);
            return;
        }
        case 3: {   // peek
            const size_t k = size_t(arg) * 40;
            auto got = r.peek(k);
            check(got.has_value());
            const size_t want = std::min({k, config::io_buffer_size, m.left()});
            check(got->size() == want && same(got->data(), m.p + m.at, want));
            return;
        }
        case 4: {   // read_byte
            auto got = r.read_byte();
            check(got.has_value());
            if (m.left() == 0) {
                check(!*got);
            } else {
                check(bool(*got) && uint8_t(**got) == m.p[m.at]);
                ++m.at;
            }
            return;
        }
        case 5: {   // discard
            const size_t k = size_t(arg) * 37;
            auto got = r.discard(k);
            check(got.has_value() && *got == std::min(k, m.left()));
            m.at += *got;
            return;
        }
        case 6:     // buffered
            check(r.buffered() <= m.left());
            return;
        default: {  // read_all: the rest
            auto got = io::read_all(r);
            check(got.has_value() && got->size() == m.left() && same(got->data(), m.p + m.at, m.left()));
            m.at = m.n;
            return;
        }
        }
    }

    // The input's operations over r, from the start of the data
    inline void run_operations(const Input& in, const io::buffered_reader& r) {
        r.set_max_line(in.max_line);
        Model m{in.p, in.n};
        for (size_t i = 0; i < in.ops; ++i) {
            step(r, m, in.op[2 * i], in.op[2 * i + 1], in.max_line);
        }
    }

    inline std::vector<std::string_view> model_lines(const uint8_t* p, size_t n) {
        std::vector<std::string_view> out;
        size_t at = 0;
        while (at < n) {
            auto q = static_cast<const uint8_t*>(std::memchr(p + at, '\n', n - at));
            size_t end = q ? size_t(q - p) : n;
            size_t len = end - at;
            if (len > 0 && p[at + len - 1] == '\r') {
                --len;
            }
            out.emplace_back(reinterpret_cast<const char*>(p + at), len);
            at = q ? end + 1 : n;
        }
        return out;
    }

    // lines() of r to the end, against the model's
    inline void check_lines(const io::buffered_reader& r, const uint8_t* p, size_t n) {
        auto want = model_lines(p, n);
        size_t i = 0;
        for (auto line : r.lines()) {
            check(i < want.size() && line.size() == want[i].size() && same(line.data(), reinterpret_cast<const uint8_t*>(want[i].data()), line.size()));
            ++i;
        }
        check(i == want.size() && !r.last_error());
    }
}
