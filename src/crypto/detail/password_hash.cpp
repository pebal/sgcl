//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/password_hash.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>
#include <src/crypto/detail/password_hash.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    bool PhcReader::number(uint32_t& out) noexcept {
        const char* start = p;
        uint64_t v = 0;
        while (p != end && *p >= '0' && *p <= '9' && p - start < 11) {
            v = v * 10 + uint64_t(*p - '0');
            ++p;
        }
        size_t digits = size_t(p - start);
        if (digits == 0 || digits > 10 || (digits > 1 && *start == '0') || v > 0xffffffffull) {
            return false;
        }
        out = uint32_t(v);
        return true;
    }

    bool PhcReader::base64(unsigned char* out, size_t max, size_t& size, bool& too_long) noexcept {
        const char* start = p;
        while (p != end && *p != '$') {
            ++p;
        }
        size_t chars = size_t(p - start);
        too_long = encoding::base64::raw_standard.max_decoded_size(chars) > max + 2;
        if (too_long) {
            return false;
        }
        unsigned char buf[argon2_phc_max_hash + 3];
        auto n = encoding::base64::raw_standard.decode_to(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf),
                                                         string_view(start, chars));
        if (!n) {
            return false;
        }
        if (*n > max) {
            too_long = true;
            return false;
        }
        copy_bytes(out, buf, *n);
        size = *n;
        secure_zero(buf, sizeof buf);
        return true;
    }

    expected<void, error> argon2_phc_parse(string_view text, Argon2Phc& out) noexcept {
        auto malformed = [] {
            return unexpected(error(errc::malformed, "sgcl::crypto::argon2: not a PHC string of Argon2"));
        };
        auto unsupported = [](const char* what) {
            return unexpected(error(errc::unsupported, string(what)));
        };
        PhcReader r{text.data(), text.data() + text.size()};
        if (!r.take("$")) {
            return malformed();
        }
        // argon2id before argon2i: the longer name first
        if (r.take("argon2id$")) {
            out.variant = 2;
        } else if (r.take("argon2i$")) {
            out.variant = 1;
        } else if (r.take("argon2d$")) {
            out.variant = 0;
        } else {
            return malformed();
        }
        uint32_t version = 0x10;   // a string without v= is of version 1.0
        if (r.take("v=")) {
            if (!r.number(version) || !r.take("$")) {
                return malformed();
            }
        }
        if (version != 19) {
            return unsupported("sgcl::crypto::argon2: a version other than 19 (0x13)");
        }
        if (!r.take("m=") || !r.number(out.memory) || !r.take(",t=") || !r.number(out.iterations) || !r.take(",p=")
            || !r.number(out.parallelism) || !r.take("$")) {
            return malformed();
        }
        bool too_long = false;
        if (!r.base64(out.salt, argon2_phc_max_salt, out.salt_size, too_long)) {
            return too_long ? unsupported("sgcl::crypto::argon2: a salt longer than 64 bytes") : malformed();
        }
        if (!r.take("$") || !r.base64(out.hash, argon2_phc_max_hash, out.hash_size, too_long) || r.p != r.end) {
            return too_long ? unsupported("sgcl::crypto::argon2: a hash longer than 64 bytes") : malformed();
        }
        if (out.salt_size < 8 || out.hash_size < 4 || out.iterations == 0 || out.parallelism == 0
            || uint64_t(out.memory) < 8ull * out.parallelism) {
            return malformed();
        }
        if (out.memory > argon2_phc_max_memory || out.iterations > argon2_phc_max_iterations
            || out.parallelism > argon2_phc_max_parallelism) {
            return unsupported("sgcl::crypto::argon2: costs past what a stored hash may ask (4 GiB, 2^16 passes, 255 lanes)");
        }
        return {};
    }

    size_t phc_put_number(char* at, uint32_t v) noexcept {
        char digits[10];
        size_t n = 0;
        do {
            digits[n++] = char('0' + v % 10);
            v /= 10;
        } while (v != 0);
        for (size_t i = 0; i < n; ++i) {
            at[i] = digits[n - 1 - i];
        }
        return n;
    }

    string argon2_phc_format(uint32_t variant, uint32_t memory, uint32_t iterations, uint32_t parallelism,
                                    const unsigned char* salt, size_t salt_size, const unsigned char* hash, size_t hash_size) {
        char buf[256];
        size_t n = 0;
        n += phc_put(buf + n, "$");
        n += phc_put(buf + n, argon2_names[variant]);
        n += phc_put(buf + n, "$v=19$m=");
        n += phc_put_number(buf + n, memory);
        n += phc_put(buf + n, ",t=");
        n += phc_put_number(buf + n, iterations);
        n += phc_put(buf + n, ",p=");
        n += phc_put_number(buf + n, parallelism);
        n += phc_put(buf + n, "$");
        n += encoding::base64::raw_standard.encode_to(span<char>(buf + n, sizeof buf - n),
                                                      span<const byte>(reinterpret_cast<const byte*>(salt), salt_size));
        n += phc_put(buf + n, "$");
        n += encoding::base64::raw_standard.encode_to(span<char>(buf + n, sizeof buf - n),
                                                      span<const byte>(reinterpret_cast<const byte*>(hash), hash_size));
        return string(buf, n);
    }
}
