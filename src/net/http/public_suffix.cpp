//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/public_suffix.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/net/http/public_suffix.h>
#include <sgcl/txt/idna.h>
#include <src/net/http/detail/public_suffix_table.h>   // the list, read here alone

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // The key at the slot's word, compared with key
        SGCL_INLINE_HOT static bool psl_slot_is(uint32_t w, std::string_view key) noexcept {
            if (((w >> 6) & 0xFF) != key.size()) {
                return false;
            }
            const char* name = PslNames[w >> 30] + ((w >> 14) & 0xFFFF);
            return std::string_view(name, key.size()) == key;
        }

        // The six bits of the key at the hash h (FNV-1a 32 of its bytes from
        // the last), or -1 when the list has no such key
        SGCL_INLINE_HOT static int psl_bits_of(std::string_view key, uint32_t h) noexcept {
            uint32_t i = h & (PslSlotCount - 1);
            for (;;) {
                uint32_t w = PslSlots[i];
                if (w == 0) {
                    return -1;
                }
                if (psl_slot_is(w, key)) {
                    return int(w & 63);
                }
                i = (i + 1) & (PslSlotCount - 1);
            }
        }

        SGCL_INLINE_HOT static size_t suffix_length_of(std::string_view host, bool icann_only) noexcept {
            uint32_t h = 2166136261u;
            size_t best = 0;
            size_t before = 0;           // the length of the suffix one label shorter
            bool wild_above = false;     // "*." under that suffix is a rule
            size_t i = host.size();
            for (;;) {
                size_t j = i;
                while (j > 0 && host[j - 1] != '.') {
                    --j;
                    h = (h ^ uint8_t(host[j])) * 16777619u;
                }
                if (j == i) {
                    return before;   // an empty label: what was found below it
                }
                const size_t len = host.size() - j;
                if (best == 0) {
                    best = len;      // the rule "*": the last label
                }
                int found = psl_bits_of(host.substr(j), h);
                uint32_t bits = found < 0 ? 0 : uint32_t(found);
                // the private section's three bits counted, or not
                bits = icann_only ? (bits & 7) : ((bits | (bits >> PslPrivateShift)) & 7);
                if (bits & PslException) {
                    return before;   // the exception's suffix: its first label off
                }
                if ((bits & PslRule) || wild_above) {
                    best = len;
                }
                if (found < 0 || j == 0) {
                    return best;
                }
                wild_above = (bits & PslWild) != 0;
                before = len;
                --j;
                h = (h ^ uint8_t('.')) * 16777619u;
                i = j;
            }
        }

        int psl_bits(std::string_view key, uint32_t h) noexcept {
            return psl_bits_of(key, h);
        }

        size_t public_suffix_length(std::string_view host, bool icann_only) noexcept {
            return suffix_length_of(host, icann_only);
        }

        optional<std::string> psl_host(std::string_view host) noexcept {
            if (!host.empty() && host.back() == '.') {
                host.remove_suffix(1);
            }
            // an IP literal ("[::1]") and any name with a bracket in a label:
            // no host of a URL holds one outside its IP literal, and a name
            // whose registrable domain began with one ("a.[.awk]": "[.awk]")
            // would read as an IP literal itself
            if (host.empty()) {
                return nullopt;
            }
            // one pass: the copy in lower case, whether it is ASCII and
            // whether it holds ':', '[' or ']' (no branch per byte)
            std::string out;
            out.resize(host.size());
            char* o = out.data();
            unsigned high = 0, bracket = 0;
            for (size_t i = 0; i < host.size(); ++i) {
                const uint8_t c = uint8_t(host[i]);
                high |= c;
                bracket |= unsigned(c == ':') | unsigned(c == '[') | unsigned(c == ']');
                o[i] = char(c + (unsigned(uint8_t(c - 'A') < 26) << 5));
            }
            if (bracket) {
                return nullopt;
            }
            if (high >= 0x80) {
                if (host.size() > 4096) {
                    return nullopt;
                }
                auto r = txt::idna::to_ascii(string(host), txt::idna::options::whatwg());
                if (!r) {
                    return nullopt;
                }
                out.assign(r->as_string_view());
                if (!out.empty() && out.back() == '.') {
                    out.pop_back();
                }
            }
            if (out.empty() || out.front() == '.' || out.back() == '.' || out.find("..") != std::string::npos) {
                return nullopt;
            }
            // an IPv4 address in any of the forms a URL takes: its last label a number
            size_t last = out.rfind('.');
            std::string_view tail = std::string_view(out).substr(last == std::string::npos ? 0 : last + 1);
            bool number = !tail.empty();
            for (char c : tail) {
                number = number && ((c >= '0' && c <= '9') || c == 'x');
            }
            if (number && tail.front() >= '0' && tail.front() <= '9') {
                return nullopt;
            }
            return out;
        }
    }

    string public_suffix(string_view host, suffix_rules rules) noexcept {
        auto h = detail::psl_host(host);
        if (!h) {
            return string();
        }
        size_t n = detail::suffix_length_of(*h, rules == suffix_rules::icann);
        return string(std::string_view(*h).substr(h->size() - n));
    }

    string registrable_domain(string_view host, suffix_rules rules) noexcept {
        auto h = detail::psl_host(host);
        if (!h) {
            return string();
        }
        size_t n = detail::suffix_length_of(*h, rules == suffix_rules::icann);
        if (n >= h->size()) {
            return string();
        }
        size_t from = h->rfind('.', h->size() - n - 2);
        from = from == std::string::npos ? 0 : from + 1;
        return string(std::string_view(*h).substr(from));
    }
}

namespace sgcl::inline v1::net::http {
    bool is_public_suffix(string_view host, suffix_rules rules) noexcept {
        auto h = detail::psl_host(host);
        return h && detail::suffix_length_of(*h, rules == suffix_rules::icann) == h->size();
    }
}
