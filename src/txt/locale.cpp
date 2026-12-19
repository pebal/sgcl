//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/locale.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/core/aliases.h>
#include <sgcl/txt/names/detail/lookup.h>
#include <sgcl/txt/names/detail/registry.h>
#include <src/txt/detail/cldr_autonyms.h>
#include <src/txt/detail/cldr_likely.h>
#include <src/txt/detail/cldr_locales.h>

#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string>
#include <string_view>

namespace sgcl::inline v1::txt {
    expected<region, code_error> region::_parse(std::string_view s) noexcept {
        auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
        auto digit = [](char c) { return c >= '0' && c <= '9'; };
        if (s.size() == 3 && digit(s[0])) {
            for (size_t i = 1; i < 3; ++i) {
                if (!digit(s[i])) {
                    return unexpected(code_error(code_error::kind::region, i));
                }
            }
            region r;
            r._code = uint16_t(729 + (s[0] - '0') * 100 + (s[1] - '0') * 10 + (s[2] - '0'));
            return r;
        }
        for (size_t i = 0; i < s.size() && i < 2; ++i) {
            if (!letter(s[i])) {
                return unexpected(code_error(code_error::kind::region, i));
            }
        }
        if (s.size() != 2) {
            return unexpected(code_error(code_error::kind::region, s.size() < 2 ? s.size() : 2));
        }
        auto up = [](char c) { return c >= 'a' && c <= 'z' ? char(c - 32) : c; };
        region r;
        r._code = uint16_t((up(s[0]) - 'A' + 1) * 27 + (up(s[1]) - 'A' + 1));
        return r;
    }

    expected<script_code, code_error> script_code::_parse(std::string_view s) noexcept {
        for (size_t i = 0; i < s.size() && i < 4; ++i) {
            char c = s[i];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
                return unexpected(code_error(code_error::kind::script, i));
            }
        }
        if (s.size() != 4) {
            return unexpected(code_error(code_error::kind::script, s.size() < 4 ? s.size() : 4));
        }
        script_code r;
        for (char c : s) {
            r._code = (r._code << 5) | uint32_t((c >= 'a' ? c - 32 : c) - 'A' + 1);
        }
        return r;
    }

    locale locale::system() noexcept {
        for (const char* name : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
            const char* v = std::getenv(name);
            if (v && *v) {
                locale l;
                l._parse(std::string_view(v));
                return l;
            }
        }
        return locale();
    }

    auto locale::_language_text() const -> string {
        char out[3];
        size_t n = 0;
        for (int shift = 16; shift >= 0; shift -= 8) {
            if (char c = char((_letters() >> shift) & 0xFF)) {
                out[n++] = c;
            }
        }
        return string(std::string_view(out, n));
    }

    namespace detail::cldr {
        uint16_t locale_index(const locale& l) noexcept {
            uint64_t key = normalized_key(l);
            if (!key) {
                return 0;
            }
            uint32_t language = LocaleAccess::language(key), script = LocaleAccess::script(key);
            uint32_t region = LocaleAccess::region(key);
            for (uint64_t k : {LocaleAccess::compose(language, script, region), LocaleAccess::compose(language, script, 0)}) {
                size_t i = find(LocaleKeys, k);
                if (i != std::size(LocaleKeys)) {
                    return LocaleKeyIndex[i];
                }
            }
            return 0;
        }

        uint64_t maximize(uint64_t key) noexcept {
            using A = LocaleAccess;
            uint32_t language = A::language(key), script = A::script(key), region = A::region(key);
            // Zzzz and ZZ, the unknown script and region, are none
            constexpr uint32_t Zzzz = (26u << 15) | (26u << 10) | (26u << 5) | 26u, ZZ = 26u * 27 + 26;
            if (script == Zzzz) {
                script = 0;
            }
            if (region == ZZ) {
                region = 0;
            }
            uint64_t found = 0;
            if (script && region) {
                found = likely_pair(A::compose(language, script, region));
            }
            if (!found && region) {
                found = likely_pair(A::compose(language, 0, region));
            }
            if (!found && script) {
                found = likely_pair(A::compose(language, script, 0));
            }
            if (!found) {
                found = language ? likely_language(language) : likely_pair(0);
            }
            if (!found && language && script) {
                found = likely_pair(A::compose(0, script, 0));
            }
            if (!found) {
                return key;
            }
            return A::compose(language ? language : A::language(found), script ? script : A::script(found),
                              region ? region : A::region(found));
        }
    }

    locale locale::minimize() const noexcept {
        using A = detail::cldr::LocaleAccess;
        uint64_t max = detail::cldr::maximize(A::key(*this));
        uint32_t language = A::language(max);
        for (uint64_t trial : {A::compose(language, 0, 0), A::compose(language, 0, A::region(max)),
                               A::compose(language, A::script(max), 0)}) {
            if (detail::cldr::maximize(trial) == max) {
                return A::make(trial, latin_digits());
            }
        }
        return A::make(max, latin_digits());
    }

    string locale::autonym() const {
        uint16_t i = detail::cldr::locale_index(*this);
        if (i) {
            return string(detail::cldr::AutonymTexts[detail::cldr::Autonyms[i]]);
        }
        return language();
    }

    namespace detail::cldr {
        bool field_matches(int level, uint32_t pattern, uint32_t value) noexcept {
            if (!pattern) {
                return true;
            }
            if (level == 2 && (pattern & 0x8000)) {
                bool in = in_variable(value, pattern & 0x3FFF);
                return (pattern & 0x4000) ? !in : in;
            }
            return pattern == value;
        }

        int rule_distance(int level, const uint32_t (&d)[3], const uint32_t (&s)[3]) noexcept {
            for (const auto& r : MatchRules) {
                if (int(r[0]) != level + 1) {
                    continue;
                }
                auto matches = [&](const uint32_t (&x)[3], const uint32_t (&y)[3], size_t xo, size_t yo) {
                    for (int k = 0; k <= level; ++k) {
                        if (!field_matches(k, r[xo + k], x[k]) || !field_matches(k, r[yo + k], y[k])) {
                            return false;
                        }
                    }
                    // a variable on both sides speaks of both regions at
                    // once: $!enUS against $!enUS is two regions outside
                    return true;
                };
                if (matches(d, s, 1, 4) || (!(r[7] & 256) && matches(s, d, 1, 4))) {
                    return int(r[7] & 255);
                }
            }
            return 80;
        }

        int distance(uint64_t desired, uint64_t supported) noexcept {
            using A = LocaleAccess;
            uint32_t d[3] = {A::language(desired), A::script(desired), A::region(desired)};
            uint32_t s[3] = {A::language(supported), A::script(supported), A::region(supported)};
            int total = 0;
            if (d[0] != s[0]) {
                total += rule_distance(0, d, s);
            }
            if (d[1] != s[1]) {
                total += rule_distance(1, d, s);
            }
            if (d[2] != s[2]) {
                int r = rule_distance(2, d, s);
                // a paradigm locale is a little closer than the others of
                // its group
                bool dp = find(ParadigmLocales, desired) != std::size(ParadigmLocales);
                bool sp = find(ParadigmLocales, supported) != std::size(ParadigmLocales);
                if (sp && !dp && r > 0) {
                    --r;
                }
                total += r;
            }
            return total;
        }

        size_t best_match(const locale* desired, size_t nd, const locale* supported, size_t ns) noexcept {
            using A = LocaleAccess;
            int best = 1 << 30;
            size_t chosen = 0;
            bool exact = false;
            for (size_t k = 0; k < nd; ++k) {
                uint64_t d = maximize(A::key(desired[k]));
                for (size_t j = 0; j < ns; ++j) {
                    int dist = distance(d, maximize(A::key(supported[j]))) + int(k) * 5;
                    // of equals, the first; but the supported locale that is
                    // the desired one exactly (en-US over en, which maximizes
                    // the same), as ICU has it
                    bool same = desired[k] == supported[j];
                    if (dist < best || (dist == best && same && !exact)) {
                        best = dist;
                        chosen = j;
                        exact = same;
                    }
                }
            }
            // a script or a language apart is no match: the default
            return best < 50 ? chosen : 0;
        }
    }

    locale best_match(span<const locale> desired, span<const locale> supported) noexcept {
        if (supported.empty()) {
            return locale();
        }
        return supported[detail::cldr::best_match(desired.data(), desired.size(), supported.data(), supported.size())];
    }

    locale detail::cldr::best_match_text(std::string_view text, span<const locale> supported) noexcept {
        if (supported.empty()) {
            return locale();
        }
        struct Weighted {
            locale where;
            int q;
        };
        Weighted list[32];
        size_t n = 0;
        size_t pos = 0;
        while (pos < text.size() && n < 32) {
            size_t end = text.find(',', pos);
            if (end == std::string_view::npos) {
                end = text.size();
            }
            std::string_view item = text.substr(pos, end - pos);
            pos = end + 1;
            int q = 1000;
            if (size_t semi = item.find(';'); semi != std::string_view::npos) {
                std::string_view params = item.substr(semi + 1);
                item = item.substr(0, semi);
                // the parameters, ';' apart: only q is a weight (any case,
                // RFC 9110 §12.4.2), at most 1; another (level=0) is not one
                while (!params.empty()) {
                    size_t next = params.find(';');
                    std::string_view param = params.substr(0, next);
                    params = next == std::string_view::npos ? std::string_view() : params.substr(next + 1);
                    while (!param.empty() && (param.front() == ' ' || param.front() == '\t')) {
                        param.remove_prefix(1);
                    }
                    if (param.size() < 2 || (param[0] != 'q' && param[0] != 'Q')) {
                        continue;
                    }
                    std::string_view v = param.substr(1);
                    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) {
                        v.remove_prefix(1);
                    }
                    if (v.empty() || v.front() != '=') {
                        continue;
                    }
                    v.remove_prefix(1);
                    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) {
                        v.remove_prefix(1);
                    }
                    // the thousandths; a whole part of 1 or more (1, 1.5, 10)
                    // weighs as 1, the most a qvalue is
                    int whole = 0, fraction = 0, scale = 1000;
                    bool point = false;
                    for (char c : v) {
                        if (c == '.' && !point) {
                            point = true;
                        } else if (c >= '0' && c <= '9') {
                            if (!point) {
                                whole = whole < 10 ? whole * 10 + (c - '0') : whole;
                            } else if (scale > 1) {
                                scale /= 10;
                                fraction += (c - '0') * scale;
                            }
                        } else {
                            break;
                        }
                    }
                    q = whole > 0 ? 1000 : fraction;
                }
            }
            while (!item.empty() && (item.front() == ' ' || item.front() == '\t')) {
                item.remove_prefix(1);
            }
            while (!item.empty() && (item.back() == ' ' || item.back() == '\t')) {
                item.remove_suffix(1);
            }
            if (q <= 0 || item.empty() || item == "*") {
                continue;
            }
            locale l;
            l = locale(string(item));
            if (l == locale()) {
                continue;
            }
            size_t at = n;
            while (at > 0 && list[at - 1].q < q) {
                list[at] = list[at - 1];
                --at;
            }
            list[at] = {l, q};
            ++n;
        }
        if (n == 0) {
            return supported[0];
        }
        locale desired[32];
        for (size_t i = 0; i < n; ++i) {
            desired[i] = list[i].where;
        }
        return supported[detail::cldr::best_match(desired, n, supported.data(), supported.size())];
    }

    namespace detail::names {
        string joined(std::string_view pattern, std::string_view a, std::string_view b) {
            std::string out;
            for (size_t i = 0; i < pattern.size();) {
                if (pattern.substr(i, 3) == "{0}") {
                    out += a;
                    i += 3;
                } else if (pattern.substr(i, 3) == "{1}") {
                    out += b;
                    i += 3;
                } else {
                    out += pattern[i++];
                }
            }
            return string(std::string_view(out));
        }

        std::string_view chain_format(const Chain& c, uint32_t which, std::string_view otherwise) noexcept {
            for (uint32_t i = 0; i < c.n; ++i) {
                std::string_view v = format(*c.tables[i], which);
                if (!v.empty()) {
                    return v;
                }
            }
            return otherwise;
        }
    }

    bool locale::has_names() const noexcept {
        for (uint64_t k = detail::cldr::normalized_key(*this); k; k = detail::cldr::parent(k)) {
            if (detail::names::table_of(k)) {
                return true;
            }
        }
        return false;
    }

    string region::display_name(const locale& in) const {
        auto c = detail::names::chain_of(in);
        std::string_view v = detail::names::first_of(c, [&](const detail::names::Table& t) {
            return detail::names::region_name(t, _code);
        });
        return v.empty() ? code() : string(v);
    }

    string script_code::display_name(const locale& in) const {
        auto c = detail::names::chain_of(in);
        // its name standing alone where it has one ("Simplified Han"), as
        // ICU names a script alone
        std::string_view v = detail::names::first_of(c, [&](const detail::names::Table& t) {
            return detail::names::script_name(t, _code, true);
        });
        return v.empty() ? code() : string(v);
    }

    string locale::display_name(const locale& in) const {
        namespace N = detail::names;
        auto c = N::chain_of(in);
        uint32_t language = _letters() ? _letters() : _packed("und");
        uint32_t s = _rest >> 12, r = (_rest >> 1) & 0x7FF;
        bool with_script = s != 0, with_region = r != 0;
        std::string_view name = N::first_of(c, [&](const N::Table& t) {
            return N::language_name(t, 0, detail::cldr::pack15(language));
        });
        string base = name.empty() ? (_letters() ? _language_text() : string("und")) : string(name);
        if (!with_script && !with_region) {
            return base;
        }
        std::string_view pattern = N::chain_format(c, N::FmtPattern, "{0} ({1})");
        std::string_view separator = N::chain_format(c, N::FmtSeparator, "{0}, {1}");
        string inner;
        if (with_script) {
            // inside a locale's name the plain name: "chiński (tradycyjne, Tajwan)"
            std::string_view sn = N::first_of(c, [&](const N::Table& t) { return N::script_name(t, s); });
            if (sn.empty()) {
                txt::script_code sc;
                sc._code = s;
                inner = sc.code();
            } else {
                inner = string(sn);
            }
        }
        if (with_region) {
            txt::region rg;
            rg._code = uint16_t(r);
            string rn = rg.display_name(in);
            inner = inner.empty() ? rn : N::joined(separator, inner.as_string_view(), rn.as_string_view());
        }
        return N::joined(pattern, base.as_string_view(), inner.as_string_view());
    }
}

namespace sgcl::inline v1::txt {
    auto code_error::message() const -> string {
        switch (_what) {
            case kind::currency: return string("not a currency code: three ASCII letters expected");
            case kind::region: return string("not a region code: two ASCII letters or three digits expected");
            default: return string("not a script code: four ASCII letters expected");
        }
    }
}

namespace sgcl::inline v1::txt {
    region::region(string_view code)
    : region(parse(code).value()) {
    }

    expected<region, code_error> region::parse(string_view code) noexcept {
        return _parse(code);
    }

    auto region::code() const -> string {
        char out[3];
        size_t n = 0;
        if (_code >= 729) {
            uint32_t v = _code - 729u;
            out[n++] = char('0' + v / 100);
            out[n++] = char('0' + v / 10 % 10);
            out[n++] = char('0' + v % 10);
        } else if (_code) {
            out[n++] = char('A' - 1 + _code / 27);
            out[n++] = char('A' - 1 + _code % 27);
        }
        return string(std::string_view(out, n));
    }

    script_code::script_code(string_view code)
    : script_code(parse(code).value()) {
    }

    expected<script_code, code_error> script_code::parse(string_view code) noexcept {
        return _parse(code);
    }

    auto script_code::code() const -> string {
        if (!_code) {
            return string();
        }
        char out[4];
        for (int i = 0; i < 4; ++i) {
            char c = char('a' - 1 + ((_code >> (5 * (3 - i))) & 31));
            out[i] = i == 0 ? char(c - 32) : c;
        }
        return string(std::string_view(out, 4));
    }

    auto locale::script() const -> string {
        char out[4];
        size_t n = _script_text(out);
        return string(std::string_view(out, n));
    }

    auto locale::region() const -> string {
        char out[3];
        size_t n = _region_text(out);
        return string(std::string_view(out, n));
    }

    auto locale::to_string() const -> string {
        char out[48];
        size_t n = 0;
        if (!_letters()) {
            for (char c : {'u', 'n', 'd'}) {
                out[n++] = c;
            }
        } else {
            for (int shift = 16; shift >= 0; shift -= 8) {
                if (char c = char((_letters() >> shift) & 0xFF)) {
                    out[n++] = c;
                }
            }
        }
        char part[4];
        if (size_t k = _script_text(part)) {
            out[n++] = '-';
            for (size_t i = 0; i < k; ++i) {
                out[n++] = part[i];
            }
        }
        if (size_t k = _region_text(part)) {
            out[n++] = '-';
            for (size_t i = 0; i < k; ++i) {
                out[n++] = part[i];
            }
        }
        uint32_t calendar = _language >> 24;
        if (latin_digits() || calendar) {
            for (char c : std::string_view("-u")) {
                out[n++] = c;
            }
        }
        if (calendar) {
            for (char c : std::string_view("-ca-")) {
                out[n++] = c;
            }
            for (char c : CalendarKeywords[calendar - 1]) {
                out[n++] = c;
            }
        }
        if (latin_digits()) {
            for (char c : std::string_view("-nu-latn")) {
                out[n++] = c;
            }
        }
        return string(std::string_view(out, n));
    }

    size_t locale::_script_text(char* out) const noexcept {
        uint32_t s = _rest >> 12;
        if (!s) {
            return 0;
        }
        for (int i = 0; i < 4; ++i) {
            char c = char('a' - 1 + ((s >> (5 * (3 - i))) & 31));
            out[i] = i == 0 ? char(c - 32) : c;
        }
        return 4;
    }

    size_t locale::_region_text(char* out) const noexcept {
        uint32_t r = (_rest >> 1) & 0x7FF;
        if (!r) {
            return 0;
        }
        if (r >= 729) {
            r -= 729;
            out[0] = char('0' + r / 100);
            out[1] = char('0' + r / 10 % 10);
            out[2] = char('0' + r % 10);
            return 3;
        }
        out[0] = char('A' - 1 + r / 27);
        out[1] = char('A' - 1 + r % 27);
        return 2;
    }

    namespace detail::cldr {
        auto LocaleAccess::parse(std::string_view tag) noexcept -> locale {
            locale l;
            l._parse(tag);
            return l;
        }

        uint64_t normalized_key(const locale& l) noexcept {
            uint64_t key = LocaleAccess::key(l);
            uint32_t language = LocaleAccess::language(key);
            size_t li = find(DataLanguages, language);
            if (li == std::size(DataLanguages)) {
                return 0;
            }
            uint32_t script = LocaleAccess::script(key);
            uint32_t region = LocaleAccess::region(key);
            if (!script && region) {
                size_t r = find(RegionScriptKeys, (uint64_t(language) << 32) | region);
                if (r != std::size(RegionScriptKeys)) {
                    script = RegionScripts[r];
                }
            }
            if (script == DefaultScripts[li]) {
                script = 0;
            }
            return LocaleAccess::compose(language, script, region);
        }

        uint32_t pack15(uint32_t language) noexcept {
            uint32_t v = 0;
            for (int shift = 16; shift >= 0; shift -= 8) {
                if (uint32_t c = (language >> shift) & 0xFF) {
                    v = (v << 5) | (c - 96);
                }
            }
            return v;
        }

        uint64_t likely_language(uint32_t language) noexcept {
            uint32_t key = pack15(language);
            size_t lo = 0, n = LikelyLanguageCount;
            while (n > 0) {
                size_t half = n / 2;
                if ((LikelyLanguages[lo + half] >> 17) < key) {
                    lo += half + 1;
                    n -= half + 1;
                } else {
                    n = half;
                }
            }
            if (lo >= LikelyLanguageCount) {
                return 0;
            }
            uint32_t w = LikelyLanguages[lo];
            if ((w >> 17) != key) {
                return 0;
            }
            return LocaleAccess::compose(language, LikelyScripts[(w >> 8) & 0xFF], LikelyRegions[w & 0xFF]);
        }

        uint64_t likely_pair(uint64_t key) noexcept {
            size_t i = find(LikelyKeys, key);
            return i == std::size(LikelyKeys) ? 0 : LikelyValues[i];
        }

        uint64_t parent(uint64_t key) noexcept {
            using A = LocaleAccess;
            size_t i = find(ParentKeys, key);
            if (i != std::size(ParentKeys)) {
                return ParentValues[i];
            }
            uint32_t language = A::language(key), script = A::script(key), region = A::region(key);
            if (region) {
                return A::compose(language, script, 0);
            }
            if (script) {
                // a script the language is not usually written in has root
                // as its parent (parentLocales' nonlikelyScript)
                uint64_t likely = likely_language(language);
                if (A::script(likely) != script) {
                    return 0;
                }
                return A::compose(language, 0, 0);
            }
            return 0;
        }
    }

    locale locale::maximize() const noexcept {
        using A = detail::cldr::LocaleAccess;
        return A::make(detail::cldr::maximize(A::key(*this)), latin_digits());
    }

    locale locale::parent() const noexcept {
        using A = detail::cldr::LocaleAccess;
        uint64_t p = detail::cldr::parent(A::key(*this));
        return p ? A::make(p, latin_digits()) : locale();
    }

    namespace detail::cldr {
        bool in_variable(uint32_t region, uint32_t variable) noexcept {
            size_t lo = MatchVariableStart[variable], hi = MatchVariableStart[variable + 1];
            size_t i = lo + lower_bound(MatchVariableRegions + lo, hi - lo, uint16_t(region));
            return i < hi && MatchVariableRegions[i] == region;
        }
    }

    namespace detail::names {
        Chain chain_of(const locale& in) noexcept {
            Chain c;
            uint64_t key = cldr::normalized_key(in);
            for (uint64_t k = key; k; k = cldr::parent(k)) {
                if (const Table* t = table_of(k)) {
                    follow(c, t);
                    return c;
                }
            }
            if (in != locale()) {
                string tag = in.to_string();
                missing(cldr::LocaleAccess::key(in), tag.as_string_view());
            }
            return c;
        }
    }
}
