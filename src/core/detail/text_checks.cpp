//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/text_checks.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/utf8.h>
#include <src/core/detail/string_builder.h>
#include <src/core/detail/text_checks.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::detail {
    bool has_line_break_or_nul(std::string_view s) noexcept {
        unsigned found = 0;
        for (unsigned char c : s) {
            found |= unsigned(c == '\r') | unsigned(c == '\n') | unsigned(c == 0);
        }
        return found != 0;
    }

    bool has_control(std::string_view s, bool allow_tab) noexcept {
        const unsigned tab = allow_tab ? 1u : 0u;
        unsigned found = 0;
        for (unsigned char c : s) {
            found |= (unsigned(c < 0x20) & ~(tab & unsigned(c == '\t'))) | unsigned(c == 0x7F);
        }
        return found != 0;
    }

    namespace {
        // The one body of the escapes, for either sink (a std::string, a
        // StringBuilder: its append of a view): printable ASCII and the
        // code points escaped_code_point passes are kept. The runs of bytes
        // kept go in one append each
        template<class Sink>
        void append_escaped(Sink& out, std::string_view s) {
            static constexpr char Hex[] = "0123456789ABCDEF";
            size_t kept = 0;                                 // the start of the run not appended yet
            for (size_t i = 0; i < s.size();) {
                const auto c = static_cast<unsigned char>(s[i]);
                if (uint8_t(c - 0x20) <= 0x7E - 0x20) {
                    ++i;
                    continue;
                }
                size_t n = 1;
                bool escaped = true;
                if (c >= 0x80) {
                    auto [cp, width] = utf8::decode(s, i);
                    n = width;                               // 1 for a byte that is not UTF-8
                    escaped = n == 1 || escaped_code_point(cp);
                }
                if (escaped) {
                    out.append(s.substr(kept, i - kept));
                    for (unsigned char b : s.substr(i, n)) {
                        const char e[4] = {'\\', 'x', Hex[b >> 4], Hex[b & 15]};
                        out.append(std::string_view(e, 4));
                    }
                    kept = i + n;
                }
                i += n;
            }
            out.append(s.substr(kept));
        }
    }

    void append_escaped_controls(std::string& out, std::string_view s) {
        append_escaped(out, s);
    }

    void append_escaped_controls(StringBuilder& out, std::string_view s) {
        append_escaped(out, s);
    }

    std::string escape_controls(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        append_escaped_controls(out, s);
        return out;
    }
}
