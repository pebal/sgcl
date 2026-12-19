//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding {
    // MessagePack (msgpack/spec.md), read into and written from the value
    // of cbor, whose data model holds it: nil, booleans, integers, floats,
    // str as text, bin as bytes, arrays, maps, and the extension types as a
    // kind of their own; the timestamp (type -1) an extension that as_time
    // reads. Go's standard library has no MessagePack.
    class msgpack {
    public:
        using error = encoding::error;

        // One value of the bytes, and nothing after it: every format of the
        // spec, a str of valid UTF-8 and a map with every key once unless
        // the options allow them
        SGCL_API static expected<cbor, error> parse(span<const byte> bytes) noexcept;
        SGCL_API static expected<cbor, error> parse(span<const byte> bytes, const cbor::options& o) noexcept;

        // One value of a stream, and no byte past it: its formats a byte at
        // a time, so a buffered_reader under a socket; a value past
        // max_size is errc::limit_exceeded before it is held
        SGCL_API static expected<cbor, error> parse(const io::reader& in);
        SGCL_API static expected<cbor, error> parse(const io::reader& in, const cbor::options& o);
        SGCL_API static async::task<expected<cbor, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<cbor, error>> async_parse(io::reader in, cbor::options o) noexcept;

        // The bytes of the value, each in its shortest format; a tag 1 (an
        // instant) as the timestamp extension. invalid_argument for what
        // MessagePack has no format for: undefined, a simple value, an
        // integer below -2^63, another tag (a bignum among them)
        SGCL_API static vector<byte> encode(const cbor& value);

        // The timestamp extension of the instant: 32 bits of seconds, 64
        // with nanoseconds, or 96, the shortest that holds it
        SGCL_API static cbor timestamp(const time::datetime& t) noexcept;
    };

    namespace detail {
        // The writer: an explicit stack, no recursion
        class MsgpackWriter {
        public:
            std::string out;

            SGCL_API void put(uint64_t v, int n) noexcept;

            SGCL_API void length(size_t n, uint8_t fix_base, size_t fix_max, uint8_t b8, uint8_t b16, uint8_t b32) noexcept;

            SGCL_API void integer(uint64_t arg, bool negative);

            SGCL_API void extension(int8_t type, std::string_view data) noexcept;

            SGCL_API void write(const cbor& top);
        };

        // The timestamp extension's data of seconds and nanoseconds
        SGCL_API std::string msgpack_timestamp(int64_t seconds, uint32_t ns) noexcept;

        // The reader: an explicit stack, no recursion
        class MsgpackParser {
        public:
            MsgpackParser(const uint8_t* p, size_t n, const cbor::options& o) noexcept
            : _p(p), _n(n), _o(o) {
            }

            SGCL_API expected<cbor, error> run() noexcept;

        private:
            const uint8_t* _p;
            size_t _n;
            size_t _at = 0;
            const cbor::options& _o;
            error _e;
            CborHashMemo _memo;   // the hashes of the container keys read

            unexpected<error> _fail(errc code, size_t at, const char* text) noexcept {
                return unexpected<error>(error(code, at, string(text)));
            }

            SGCL_API bool _take(size_t k, uint64_t& v) noexcept;

            SGCL_API bool _string(uint64_t len, bool text, size_t start, vector<cbor>& values) noexcept;

            SGCL_API bool _extension(uint64_t len, size_t start, vector<cbor>& values) noexcept;
        };
    }
}
