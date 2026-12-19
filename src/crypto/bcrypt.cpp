//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/bcrypt.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/bcrypt.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/bcrypt_pbkdf.h>
#include <sgcl/crypto/detail/bytes.h>
#include <src/crypto/detail/bcrypt.h>

#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto {
    namespace detail {
        void bcrypt_raw(const uint8_t* key, size_t key_size, const uint8_t* salt, uint32_t cost, uint8_t* out) noexcept {
            static constexpr char magic[] = "OrpheanBeholderScryDoubt";
            Blowfish* st = new Blowfish;
            st->init();
            st->expand(salt, 16, key, key_size);
            for (uint64_t i = 0, rounds = uint64_t(1) << cost; i < rounds; ++i) {
                st->expand0(key, key_size);
                st->expand0(salt, 16);
            }
            uint32_t c[6];
            size_t j = 0;
            for (int i = 0; i < 6; ++i) {
                c[i] = Blowfish::stream_word(reinterpret_cast<const uint8_t*>(magic), 24, j);
            }
            for (int i = 0; i < 64; ++i) {
                for (int b = 0; b < 6; b += 2) {
                    st->encipher(c[b], c[b + 1]);
                }
            }
            uint8_t full[24];
            for (int i = 0; i < 6; ++i) {
                store_be32(full + 4 * i, c[i]);
            }
            std::memcpy(out, full, 23);
            secure_zero(full, sizeof full);
            secure_zero(c, sizeof c);
            secure_zero(st, sizeof *st);
            delete st;
        }

        BcryptKey::BcryptKey(span<const byte> password) noexcept {
            size_t n = password.size() < 72 ? password.size() : 72;
            if (n != 0) {
                copy_bytes(bytes, password.data(), n);
            }
            if (n < 72) {
                bytes[n++] = 0;
            }
            size = n;
        }

        expected<void, error> bcrypt_parse(string_view text, BcryptHash& out) noexcept {
            auto malformed = [] {
                return unexpected(error(errc::malformed, "sgcl::crypto::bcrypt: not a bcrypt hash"));
            };
            const char* s = text.data();
            const size_t n = text.size();
            if (n >= 4 && s[0] == '$' && s[1] == '2' && (s[2] == 'x' || s[2] == '$') ) {
                return unexpected(error(errc::unsupported, "sgcl::crypto::bcrypt: a hash of $2$ or $2x$, which are not read"));
            }
            if (n != 60 || s[0] != '$' || s[1] != '2' || (s[2] != 'a' && s[2] != 'b' && s[2] != 'y') || s[3] != '$' || s[6] != '$'
                || s[4] < '0' || s[4] > '9' || s[5] < '0' || s[5] > '9') {
                return malformed();
            }
            out.cost = uint32_t(s[4] - '0') * 10 + uint32_t(s[5] - '0');
            if (out.cost < 4 || out.cost > 31) {
                return malformed();
            }
            uint8_t buf[24];
            auto salt = bcrypt_base64.decode_to(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf), string_view(s + 7, 22));
            if (!salt || *salt != 16) {
                return malformed();
            }
            std::memcpy(out.salt, buf, 16);
            auto hash = bcrypt_base64.decode_to(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf), string_view(s + 29, 31));
            if (!hash || *hash != 23) {
                return malformed();
            }
            std::memcpy(out.hash, buf, 23);
            secure_zero(buf, sizeof buf);
            return {};
        }

        string bcrypt_format(uint32_t cost, const uint8_t* salt, const uint8_t* hash) {
            char buf[64] = {'$', '2', 'b', '$', char('0' + cost / 10), char('0' + cost % 10), '$'};
            size_t n = 7;
            n += bcrypt_base64.encode_to(span<char>(buf + n, sizeof buf - n), span<const byte>(reinterpret_cast<const byte*>(salt), 16));
            n += bcrypt_base64.encode_to(span<char>(buf + n, sizeof buf - n), span<const byte>(reinterpret_cast<const byte*>(hash), 23));
            return string(buf, n);
        }
    }

    auto bcrypt::verify(span<const byte> password, string_view hash) noexcept -> expected<void, error> {
        return verify(password, hash, limits{});
    }

    auto bcrypt::verify(span<const byte> password, string_view hash,
                                                      const limits& l) noexcept -> expected<void, error> {
        detail::BcryptHash parsed;
        if (auto e = detail::bcrypt_parse(hash, parsed); !e) {
            return unexpected(e.error());
        }
        if (l.max_cost < 0 || parsed.cost > uint32_t(l.max_cost)) {
            detail::secure_zero_object(parsed);
            return unexpected(error(errc::unsupported, "sgcl::crypto::bcrypt: a cost past the limit verify was given"));
        }
        detail::BcryptKey key(password);
        uint8_t mine[23];
        detail::bcrypt_raw(key.bytes, key.size, parsed.salt, parsed.cost, mine);
        bool ok = detail::equal_bytes(mine, parsed.hash, 23);
        detail::secure_zero(mine, sizeof mine);
        detail::secure_zero_object(parsed);
        if (!ok) {
            return unexpected(error(errc::authentication, "sgcl::crypto::bcrypt: the password does not match"));
        }
        return {};
    }

    auto bcrypt::cost(string_view hash) noexcept -> expected<int, error> {
        detail::BcryptHash parsed;
        if (auto e = detail::bcrypt_parse(hash, parsed); !e) {
            return unexpected(e.error());
        }
        return int(parsed.cost);
    }
}

namespace sgcl::inline v1::crypto {
    expected<string, error> bcrypt::generate(span<const byte> password, int cost) {
        if (cost < min_cost || cost > max_cost) {
            throw invalid_argument("sgcl::crypto::bcrypt: a cost outside 4 to 31");
        }
        if (password.size() > max_password_size) {
            return unexpected(error(errc::invalid_key, "sgcl::crypto::bcrypt: a password longer than 72 bytes"));
        }
        uint8_t salt[16], hash[23];
        random::fill(span<byte>(reinterpret_cast<byte*>(salt), sizeof salt));
        detail::BcryptKey key(password);
        detail::bcrypt_raw(key.bytes, key.size, salt, uint32_t(cost), hash);
        // rules-lint: ok K6: the salt and the hash, public in the hash's text
        string out = detail::bcrypt_format(uint32_t(cost), salt, hash);
        detail::secure_zero(hash, sizeof hash);
        return out;
    }
}
