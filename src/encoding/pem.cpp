//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/pem.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/pem.h>
#include <src/encoding/detail/pem_block.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        std::string_view pem_trim(std::string_view s) noexcept {
            while (!s.empty() && pem_space(s.front())) {
                s.remove_prefix(1);
            }
            while (!s.empty() && pem_space(s.back())) {
                s.remove_suffix(1);
            }
            return s;
        }

        bool pem_label(std::string_view s) noexcept {
            bool after_separator = true;
            for (char ch : s) {
                auto c = uint8_t(ch);
                if ((c >= 0x21 && c <= 0x2C) || (c >= 0x2E && c <= 0x7E)) {
                    after_separator = false;
                } else if (c == '-' || c == ' ') {
                    if (after_separator) {
                        return false;
                    }
                    after_separator = true;
                } else {
                    return false;
                }
            }
            return s.empty() || !after_separator;
        }
    }

    auto pem::to_string() const -> string {
        std::string s = "-----BEGIN ";
        s.append(_type.data(), _type.size());
        s += "-----\n";
        auto header = [&](const string& k, const string& v) {
            s.append(k.data(), k.size());
            s += ": ";
            s.append(v.data(), v.size());
            s += '\n';
        };
        auto proc = _headers.find(string("Proc-Type"));
        if (proc != _headers.end()) {
            header(proc->first, proc->second);
        }
        for (auto& [k, v] : _headers) {
            if (k != "Proc-Type") {
                header(k, v);
            }
        }
        if (!_headers.empty()) {
            s += '\n';
        }
        auto text = base64::standard.encode(_bytes.as_slice());
        auto t = text.as_string_view();
        for (size_t i = 0; i < t.size(); i += 64) {
            s.append(t.substr(i, 64));
            s += '\n';
        }
        s += "-----END ";
        s.append(_type.data(), _type.size());
        s += "-----\n";
        return string(s);
    }

    expected<vector<pem>, pem::error> pem::parse_all(string_view text) noexcept {
        vector<pem> out;
        size_t at = 0;
        for (;;) {
            size_t next = 0;
            auto r = _parse(text, at, next);
            if (!r) {
                return unexpected<error>(std::move(r.error()));
            }
            if (!*r) {
                return out;
            }
            out.push_back(std::move(**r));
            at = next;
        }
    }

    pem::pem(pem&& other) noexcept
    : _type(other._type), _bytes(std::move(other._bytes)), _headers(std::move(other._headers)) {
        other._type = string();   // a string's move copies its word: the source let go of by hand
    }

    pem& pem::operator=(pem&& other) noexcept {
        if (this != &other) {
            _type = other._type;
            _bytes = std::move(other._bytes);
            _headers = std::move(other._headers);
            other._type = string();
        }
        return *this;
    }

    void pem::_check() const {
        if (!detail::pem_label(_type.as_string_view())) {
            throw invalid_argument("sgcl::pem: a type that is not a label of RFC 7468");
        }
        for (auto& [k, v] : _headers) {
            if (k.empty()) {
                throw invalid_argument("sgcl::pem: a header without a name");
            }
            if (k.as_string_view().starts_with("-----")) {
                throw invalid_argument("sgcl::pem: a header name that reads as a boundary line");
            }
            for (char c : k.as_string_view()) {
                if (c == ':' || uint8_t(c) <= ' ' || uint8_t(c) == 0x7F) {
                    throw invalid_argument("sgcl::pem: a header name with ':', white space or a control character");
                }
            }
            auto value = v.as_string_view();
            if (!value.empty() && (value.front() == ' ' || value.front() == '\t' || value.back() == ' ' || value.back() == '\t')) {
                throw invalid_argument("sgcl::pem: a header value with white space at an end, which a reader trims");
            }
            for (char c : value) {
                if ((uint8_t(c) < ' ' && c != '\t') || uint8_t(c) == 0x7F) {
                    throw invalid_argument("sgcl::pem: a header value with a control character");
                }
            }
        }
    }

    expected<optional<pem>, pem::error> pem::_parse(string_view text, size_t from, size_t& next) {
        // The reading over the text's view (src/encoding/detail/pem_block.h),
        // the bytes decoded straight into the block's vector
        detail::PemHeaders headers;
        vector<byte> bytes;
        auto r = detail::pem_block(text, from, headers, [](void* context, size_t n) noexcept -> uint8_t* {
            auto& b = *static_cast<vector<byte>*>(context);
            b.resize(n);
            return reinterpret_cast<uint8_t*>(b.data());
        }, &bytes);
        if (!r) {
            return unexpected<error>(std::move(r.error()));
        }
        if (!r->found) {
            return optional<pem>();
        }
        bytes.resize(r->size);
        next = r->next;

        pem block;
        block._type = string(r->label);
        block._bytes = std::move(bytes);
        for (auto& [k, value] : headers) {
            block._headers.insert_or_assign(string(k), string(detail::pem_trim(value)));
        }
        return optional<pem>(std::move(block));
    }
}
