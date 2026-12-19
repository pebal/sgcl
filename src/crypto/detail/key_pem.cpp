//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/key_pem.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <src/crypto/detail/ct_text.h>
#include <src/crypto/detail/key_pem_block.h>

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::crypto::detail {
    expected<KeyPemBlock, error> find_key_pem(span<const byte> text, std::string_view prefix) noexcept {
        const std::string_view v(reinterpret_cast<const char*>(text.data()), text.size());
        size_t from = 0;
        for (;;) {
            const size_t begin = v.find("-----BEGIN ", from);
            if (begin == std::string_view::npos) {
                return unexpected(key_pem_error(errc::malformed, prefix, "PEM: no private key block"));
            }
            const size_t label_at = begin + 11;
            const size_t label_end = v.find("-----", label_at);
            if (label_end == std::string_view::npos) {
                return unexpected(key_pem_error(errc::malformed, prefix, "PEM: a BEGIN line with no end"));
            }
            const std::string_view label = v.substr(label_at, label_end - label_at);
            std::string_view match;
            for (auto k : KeyLabels) {
                if (label == k) {
                    match = k;
                }
            }
            const bool encrypted = label == "ENCRYPTED PRIVATE KEY";
            if (match.empty() && !encrypted) {
                // another block: on after its BEGIN line; a "label" over a
                // line end is no BEGIN line (one cut off before its dashes,
                // the dashes found the next block's): on right after the
                // "-----BEGIN ", so that the next block's is found
                from = label.find_first_of("\r\n") == std::string_view::npos ? label_end + 5 : label_at;
                continue;
            }
            const size_t body = label_end + 5;
            std::string end_line = "-----END ";   // the label is not secret
            end_line.append(label);
            end_line += "-----";
            const size_t end = v.find(end_line, body);
            if (end == std::string_view::npos) {
                return unexpected(key_pem_error(errc::malformed, prefix, "PEM: no END line for the BEGIN line"));
            }
            return KeyPemBlock{encrypted ? std::string_view("ENCRYPTED PRIVATE KEY") : match, v.substr(body, end - body), encrypted};
        }
    }

    expected<KeyPem, error> read_key_pem(span<const byte> text, std::string_view prefix) noexcept {
        auto block = find_key_pem(text, prefix);
        if (!block) {
            return unexpected(block.error());
        }
        if (block->encrypted || block->body.find(':') != std::string_view::npos) {
            return unexpected(key_pem_error(errc::authentication, prefix, "the key is encrypted: from_pem(text, password)"));
        }
        // the key's base64 read in constant time (ct_text.h; DESIGN 1484):
        // what base64::standard.lenient() reads, with no table a
        // character of the key indexes
        const size_t chars = block->body.size();
        KeyPem out{block->label, secret_bytes((chars / 4 + (chars % 4 != 0)) * 3)};
        size_t n = 0;
        if (!ct_text::base64_decode_lenient(block->body.data(), chars, reinterpret_cast<unsigned char*>(out.der.as_span().data()), &n)) {
            return unexpected(key_pem_error(errc::malformed, prefix, "PEM: the base64 of the key does not decode"));
        }
        out.der.resize(n);
        return out;
    }

    secret_bytes write_key_pem(std::string_view label, span<const byte> der) noexcept {
        const size_t chars = (der.size() + 2) / 3 * 4;
        const size_t lines = (chars + 63) / 64;
        const size_t size = (11 + label.size() + 6) + chars + lines + (9 + label.size() + 6);
        secret_bytes out(size);
        char* o = reinterpret_cast<char*>(out.as_span().data());
        auto put = [&](std::string_view s) {
            std::copy(s.begin(), s.end(), o);
            o += s.size();
        };
        put("-----BEGIN ");
        put(label);
        put("-----\n");
        for (size_t i = 0; i < der.size(); i += 48) {
            // in constant time, no table a value of the key indexes
            // (ct_text.h; DESIGN 1484)
            const size_t k = std::min<size_t>(48, der.size() - i);
            o += ct_text::base64_encode(reinterpret_cast<const unsigned char*>(der.data()) + i, k, o);
            *o++ = '\n';
        }
        put("-----END ");
        put(label);
        put("-----\n");
        return out;
    }
}

namespace sgcl::inline v1::crypto::detail {
    error key_pem_error(errc code, std::string_view prefix, const char* what) noexcept {
        std::string m(prefix);
        m += what;
        return error(code, string(m));
    }
}
