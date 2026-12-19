//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/mail_auth.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/vector.h>
#include <src/net/detail/mail_auth.h>
#include <src/core/detail/text_simd.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    bool mail_iequal(std::string_view a, std::string_view b) noexcept {
        if (a.size() != b.size()) {
            return false;
        }
        unsigned diff = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            diff |= unsigned(mail_lower(a[i]) != mail_lower(b[i]));
        }
        return diff == 0;
    }

    std::string mail_lowered(std::string_view s) {
        std::string out(s);
        for (char& c : out) {
            c = mail_lower(c);
        }
        return out;
    }

    std::string_view mail_trim(std::string_view s) noexcept {
        size_t b = 0, e = s.size();
        while (b < e && (mail_wsp(s[b]) || s[b] == '\r' || s[b] == '\n')) {
            ++b;
        }
        while (e > b && (mail_wsp(s[e - 1]) || s[e - 1] == '\r' || s[e - 1] == '\n')) {
            --e;
        }
        return s.substr(b, e - b);
    }

    std::string mail_no_space(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (!mail_wsp(c) && c != '\r' && c != '\n') {
                out += c;
            }
        }
        return out;
    }

    bool mail_has_bare_lf(std::string_view m) noexcept {
        // one pass: sixteen LFs a step against the bytes before them
        const char* p = m.data();
        const size_t n = m.size();
        if (n && p[0] == '\n') {
            return true;
        }
        size_t i = 1;
#if defined(SGCL_TEXT_SIMD)
        using sgcl::detail::text_simd::Bytes16;
        for (; i + 32 <= n; i += 32) {
            const Bytes16 a = Bytes16::load(p + i), b = Bytes16::load(p + i + 16);
            const Bytes16 bare = a.eq('\n').but_not(Bytes16::load(p + i - 1).eq('\r'))
                                 | b.eq('\n').but_not(Bytes16::load(p + i + 15).eq('\r'));
            if (bare.mask()) {
                return true;
            }
        }
#endif
        for (; i < n; ++i) {
            if (p[i] == '\n' && p[i - 1] != '\r') {
                return true;
            }
        }
        return false;
    }

    std::string mail_crlf(std::string_view m) {
        std::string out;
        out.reserve(m.size() + m.size() / 32);
        for (size_t i = 0; i < m.size(); ++i) {
            if (m[i] == '\n' && (i == 0 || m[i - 1] != '\r')) {
                out += '\r';
            }
            out += m[i];
        }
        return out;
    }

    MailSplit mail_split(std::string_view m) {
        MailSplit out;
        size_t at = 0;
        while (at < m.size()) {
            if (m.substr(at, 2) == "\r\n") {
                out.body = m.substr(at + 2);
                out.has_body = true;
                return out;
            }
            size_t start = at;
            size_t colon = std::string_view::npos;
            // the field's first line, then its continuations; the colon
            // looked for in each line once (a field of a million folded
            // lines without one is read in one pass, not a pass per line)
            for (;;) {
                size_t eol = m.find("\r\n", at);
                if (eol == std::string_view::npos) {
                    eol = m.size();
                    if (colon == std::string_view::npos) {
                        size_t c = m.substr(at, eol - at).find(':');
                        colon = c == std::string_view::npos ? c : at - start + c;
                    }
                    at = eol;
                    break;
                }
                if (colon == std::string_view::npos) {
                    size_t c = m.substr(at, eol - at).find(':');
                    colon = c == std::string_view::npos ? c : at - start + c;
                }
                at = eol + 2;
                if (at >= m.size() || !mail_wsp(m[at])) {
                    break;
                }
            }
            std::string_view name = colon == std::string_view::npos ? std::string_view() : m.substr(start, colon);
            while (!name.empty() && mail_wsp(name.back())) {
                name.remove_suffix(1);
            }
            // a field name is printable ASCII without a colon (RFC 5322 §2.2);
            // a line that starts with whitespace and follows no field is none
            bool printable = !name.empty();
            for (char c : name) {
                printable &= c > 0x20 && c < 0x7F;
            }
            if (!printable) {
                out.malformed = true;
                out.body = m.substr(start);
                out.has_body = true;
                return out;
            }
            out.fields.push_back(MailHeaderField{name, m.substr(start, at - start)});
        }
        return out;
    }

    bool mail_tag_list(std::string_view s, vector<MailTag>& out, bool lenient) {
        out.clear();
        sgcl::detail::KeyIndex seen;   // the names so far; views into s
        size_t at = 0;
        while (at <= s.size()) {
            size_t semi = s.find(';', at);
            std::string_view spec = s.substr(at, semi == std::string_view::npos ? std::string_view::npos : semi - at);
            at = semi == std::string_view::npos ? s.size() + 1 : semi + 1;
            if (mail_trim(spec).empty()) {
                if (semi == std::string_view::npos) {
                    break;   // the ";" after the last spec is optional
                }
                if (at <= s.size() && !mail_trim(s.substr(at)).empty()) {
                    return false;   // an empty spec between two
                }
                continue;
            }
            size_t eq = spec.find('=');
            if (eq == std::string_view::npos) {
                return false;
            }
            std::string_view name = mail_trim(spec.substr(0, eq));
            std::string_view value = mail_trim(spec.substr(eq + 1));
            if (name.empty() || !((name[0] | 0x20) >= 'a' && (name[0] | 0x20) <= 'z')) {
                return false;
            }
            for (char c : name) {
                bool ok = (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z') || c == '_' || (lenient && c > 0x20 && c < 0x7F);
                if (!ok) {
                    return false;
                }
            }
            if (!seen.insert(name, out.size()).inserted) {
                return false;
            }
            out.push_back(MailTag{name, value});
        }
        return true;
    }

    const MailTag* mail_tag(const vector<MailTag>& tags, std::string_view name) noexcept {
        for (auto& t : tags) {
            if (t.name == name) {
                return &t;
            }
        }
        return nullptr;
    }

    std::string mail_domain(std::string_view d) {
        while (!d.empty() && d.back() == '.') {
            d.remove_suffix(1);
        }
        return mail_lowered(d);
    }

    bool mail_under(std::string_view sub, std::string_view domain) noexcept {
        if (sub.size() == domain.size()) {
            return sub == domain;
        }
        return sub.size() > domain.size() && sub.substr(sub.size() - domain.size()) == domain && sub[sub.size() - domain.size() - 1] == '.';
    }

    std::string mail_address_domain(std::string_view a) {
        size_t at = a.rfind('@');
        if (at == std::string_view::npos) {
            return std::string();
        }
        return mail_domain(a.substr(at + 1));
    }

    bool mail_valid_domain(std::string_view d, bool multi_label) noexcept {
        while (!d.empty() && d.back() == '.') {
            d.remove_suffix(1);
        }
        if (d.empty() || d.size() > 253) {
            return false;
        }
        size_t label = 0, labels = 1;
        for (char c : d) {
            if (c == '.') {
                if (label == 0) {
                    return false;
                }
                label = 0;
                ++labels;
                continue;
            }
            if (++label > 63) {
                return false;
            }
        }
        return label > 0 && (!multi_label || labels >= 2);
    }
}
