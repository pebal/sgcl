//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/metadata.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/http/headers.h>
#include <src/core/detail/string_builder.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        optional<vector<byte>> decode_binary(std::string_view text) {
            while (!text.empty() && (text.back() == ' ')) {
                text.remove_suffix(1);
            }
            const bool padded = !text.empty() && text.back() == '=';
            const encoding::base64& b = padded ? encoding::base64::standard : encoding::base64::raw_standard;
            auto r = b.lenient().decode(string(text));
            if (!r) {
                return nullopt;
            }
            return std::move(*r);
        }
    }

    metadata& metadata::add_binary(const string& key, span<const byte> value) {
        const std::string_view name = key.as_string_view();
        const bool capitals = detail::metadata_key_has_capitals(name);
        if (!detail::binary_key(name)) {
            throw invalid_argument("grpc::metadata: bytes go under a key that ends in -bin");
        }
        if (capitals) [[unlikely]] {
            _fields.add(detail::lowered_metadata_key(name), encoding::base64::raw_standard.encode(value));
        } else {
            _fields.add(key, encoding::base64::raw_standard.encode(value));   // the caller's string itself
        }
        return *this;
    }

    metadata& metadata::set_binary(const string& key, span<const byte> value) {
        const std::string_view name = key.as_string_view();
        const bool capitals = detail::metadata_key_has_capitals(name);
        if (!detail::binary_key(name)) {
            throw invalid_argument("grpc::metadata: bytes go under a key that ends in -bin");
        }
        if (capitals) [[unlikely]] {
            _fields.set(detail::lowered_metadata_key(name), encoding::base64::raw_standard.encode(value));
        } else {
            _fields.set(key, encoding::base64::raw_standard.encode(value));
        }
        return *this;
    }

    auto metadata::binary(string_view key) const -> optional<vector<byte>> {
        if (!_fields.contains(key)) {
            return nullopt;
        }
        return detail::decode_binary(_fields.get(key).as_string_view());
    }

    namespace detail {
        void MetadataAccess::into(const metadata& m, http::headers& h) {
            for (auto f : m._fields) {
                if (!reserved_key(f.first.as_string_view())) {
                    h.add(f.first, f.second);
                }
            }
        }
    }
}

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        // A key's byte by class, a table of 256 built at compile time from
        // the alphabet: bit 0 a byte the alphabet takes, bit 1 a capital
        // (taken lower). One pass without branches ANDs the classes (bit 0
        // stays only when every byte is taken) and ORs them (bit 1 when
        // one is a capital), and makes no string: a key already lower case
        // (the common one) is stored as the caller's string itself, a key
        // with capitals lowered into a new string on a path of its own
        // (lowered_metadata_key, out of line) (DESIGN 990)
        constexpr auto KeyClass = [] {
            std::array<uint8_t, 256> t{};
            for (int c = 0; c < 256; ++c) {
                const bool lower = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '.';
                t[size_t(c)] = c >= 'A' && c <= 'Z' ? 3 : lower ? 1 : 0;
            }
            return t;
        }();

        bool metadata_key_has_capitals(std::string_view name) {
            uint8_t all = 1;
            uint8_t any = 0;
            for (char ch : name) {
                const uint8_t k = KeyClass[uint8_t(ch)];
                all &= k;
                any |= k;
            }
            if (name.empty() || (all & 1) == 0) [[unlikely]] {
                throw invalid_argument(name.empty() ? "grpc::metadata: an empty key" : "grpc::metadata: a key outside 0-9 a-z _ - .");
            }
            return (any & 2) != 0;
        }

        SGCL_NOINLINE string lowered_metadata_key(std::string_view name) {
            sgcl::detail::StringBuilder b;
            b.reserve(name.size());
            for (char ch : name) {
                const auto c = uint8_t(ch);
                b.append(char(c | (uint8_t(uint8_t(c - 'A') <= 'Z' - 'A') << 5)));
            }
            return b.finish();
        }

        void check_metadata_value(std::string_view v) {
            bool bad = false;
            for (char c : v) {
                bad |= uint8_t(uint8_t(c) - 0x20) > 0x7e - 0x20;   // outside 0x20..0x7e, without a branch
            }
            if (bad) {
                throw invalid_argument("grpc::metadata: a value outside printable ASCII (a -bin key carries bytes)");
            }
        }
    }

    metadata& metadata::add(const string& key, const string& value) {
        const std::string_view name = key.as_string_view();
        const bool capitals = detail::metadata_key_has_capitals(name);
        if (detail::binary_key(name)) {
            throw invalid_argument("grpc::metadata: a -bin key takes bytes (add_binary)");
        }
        detail::check_metadata_value(value.as_string_view());
        if (capitals) [[unlikely]] {
            _fields.add(detail::lowered_metadata_key(name), value);
        } else {
            _fields.add(key, value);   // the caller's string itself
        }
        return *this;
    }

    metadata& metadata::set(const string& key, const string& value) {
        const std::string_view name = key.as_string_view();
        const bool capitals = detail::metadata_key_has_capitals(name);
        if (detail::binary_key(name)) {
            throw invalid_argument("grpc::metadata: a -bin key takes bytes (set_binary)");
        }
        detail::check_metadata_value(value.as_string_view());
        if (capitals) [[unlikely]] {
            _fields.set(detail::lowered_metadata_key(name), value);
        } else {
            _fields.set(key, value);   // the caller's string itself
        }
        return *this;
    }

    auto metadata::get(string_view key) const -> optional<string> {
        if (!_fields.contains(key)) {
            return nullopt;
        }
        return _fields.get(key);
    }

    metadata& metadata::erase(string_view key) noexcept {
        _fields.erase(key);
        return *this;
    }

    namespace detail {
        auto MetadataAccess::from(const http::headers& h) -> metadata {
            metadata m;
            for (auto f : h) {
                if (reserved_key(f.first.as_string_view())) {
                    continue;
                }
                const std::string_view name = f.first.as_string_view();
                if (std::none_of(name.begin(), name.end(), [](char c) { return uint8_t(c - 'A') <= 'Z' - 'A'; })) {
                    // Lower case, as HTTP/2 sends it (RFC 9113 §8.2.1): the
                    // name as the headers' iteration gives it, copied once out
                    // of the received block (hpack keeps every name a piece of
                    // one block string), with no second copy here. The copy
                    // stays: sharing the block's pieces would keep the whole
                    // header block alive for the metadata's life
                    m._fields.add(f.first, f.second);
                    continue;
                }
                std::string k(name);
                for (auto& c : k) {
                    if (c >= 'A' && c <= 'Z') {
                        c = char(c + 32);
                    }
                }
                m._fields.add(string(std::string_view(k)), f.second);
            }
            return m;
        }
    }
}
