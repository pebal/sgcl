//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/net/http/headers.h>
#include <src/net/http/detail/negotiate.h>

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::net::http::detail {
    namespace {
        // The next piece of s up to `sep` outside a quoted-string (RFC 9110
        // §5.6.4: a backslash escapes the next byte); s left after it
        std::string_view next_piece(std::string_view& s, char sep) noexcept {
            bool quoted = false;
            size_t i = 0;
            for (; i < s.size(); ++i) {
                const char c = s[i];
                if (quoted) {
                    if (c == '\\') {
                        ++i;
                    } else if (c == '"') {
                        quoted = false;
                    }
                } else if (c == '"') {
                    quoted = true;
                } else if (c == sep) {
                    break;
                }
            }
            const std::string_view piece = s.substr(0, i < s.size() ? i : s.size());
            s = i < s.size() ? s.substr(i + 1) : std::string_view();
            return piece;
        }

        // A parameter's value without its quotes (the escapes left in: two
        // values are compared as written)
        std::string_view unquoted(std::string_view v) noexcept {
            v = trim_ows(v);
            if (v.size() >= 2 && v.front() == '"' && v.back() == '"') {
                return v.substr(1, v.size() - 2);
            }
            return v;
        }

        // One element read into r: false for an empty one or a bad q. The
        // parameters are all of them, q's among them wherever it stands
        // (RFC 9110 §12.5.1: a parameter named q is the weight)
        bool read_element(std::string_view item, AcceptRange& r) noexcept {
            std::string_view rest = item;
            const std::string_view value = trim_ows(next_piece(rest, ';'));
            if (value.empty()) {
                return false;
            }
            r.value = value;
            r.q = 1000;
            r.params = rest;
            std::string_view scan = rest;
            while (!scan.empty()) {
                const std::string_view p = trim_ows(next_piece(scan, ';'));
                const size_t eq = p.find('=');
                const std::string_view pname = trim_ows(p.substr(0, eq));
                if (pname.size() == 1 && (pname[0] == 'q' || pname[0] == 'Q')) {
                    r.q = eq == std::string_view::npos ? -1 : parse_qvalue(trim_ows(p.substr(eq + 1)));
                    if (r.q < 0) {
                        return false;
                    }
                }
            }
            return true;
        }

        // Whether every parameter of the range is the offer's (names without
        // regard to case, values too: charset's are, and a server's own
        // offers are what is compared): the count of them, -1 when one is not
        int params_match(std::string_view range_params, std::string_view offer_params) noexcept {
            int n = 0;
            std::string_view rp = range_params;
            while (!rp.empty()) {
                const std::string_view p = trim_ows(next_piece(rp, ';'));
                if (p.empty()) {
                    continue;
                }
                const size_t eq = p.find('=');
                const std::string_view name = trim_ows(p.substr(0, eq));
                if (name.size() == 1 && (name[0] == 'q' || name[0] == 'Q')) {
                    continue;   // the weight, no parameter of the type
                }
                const std::string_view value = eq == std::string_view::npos ? std::string_view() : unquoted(p.substr(eq + 1));
                bool found = false;
                std::string_view op = offer_params;
                while (!op.empty() && !found) {
                    const std::string_view o = trim_ows(next_piece(op, ';'));
                    const size_t oeq = o.find('=');
                    if (iequal(trim_ows(o.substr(0, oeq)), name)) {
                        found = iequal(oeq == std::string_view::npos ? std::string_view() : unquoted(o.substr(oeq + 1)), value);
                    }
                }
                if (!found) {
                    return -1;
                }
                ++n;
            }
            return n;
        }

        // type and subtype of "type/subtype;params", the params after
        struct MediaType {
            std::string_view type;
            std::string_view subtype;
            std::string_view params;
        };

        bool split_media(std::string_view s, MediaType& m) noexcept {
            std::string_view rest = s;
            const std::string_view whole = trim_ows(next_piece(rest, ';'));
            const size_t slash = whole.find('/');
            if (slash == std::string_view::npos || slash == 0 || slash + 1 == whole.size()) {
                return false;
            }
            m.type = trim_ows(whole.substr(0, slash));
            m.subtype = trim_ows(whole.substr(slash + 1));
            m.params = rest;
            return true;
        }
    }

    int parse_qvalue(std::string_view v) noexcept {
        // qvalue = ( "0" [ "." 0*3DIGIT ] ) / ( "1" [ "." 0*3("0") ] )
        if (v.empty() || (v[0] != '0' && v[0] != '1')) {
            return -1;
        }
        int value = (v[0] - '0') * 1000;
        if (v.size() == 1) {
            return value;
        }
        if (v[1] != '.' || v.size() > 5) {
            return -1;
        }
        int scale = 100;
        for (size_t i = 2; i < v.size(); ++i) {
            if (v[i] < '0' || v[i] > '9') {
                return -1;
            }
            value += (v[i] - '0') * scale;
            scale /= 10;
        }
        return value > 1000 ? -1 : value;
    }

    int accept_ranges(const http::headers& h, std::string_view name, AcceptRange (&out)[AcceptRangesMax]) noexcept {
        const auto& fields = HeadersAccess::fields(h);
        size_t bytes = 0;
        bool any = false;
        for (auto& f : fields) {
            if (iequal(f.first.as_string_view(), name)) {
                any = true;
                bytes += f.second.size();
            }
        }
        if (!any || bytes > AcceptFieldMax) {
            return -1;
        }
        int n = 0;
        for (auto& f : fields) {
            if (!iequal(f.first.as_string_view(), name)) {
                continue;
            }
            std::string_view list = f.second.as_string_view();
            while (!list.empty() && n < int(AcceptRangesMax)) {
                const std::string_view item = next_piece(list, ',');
                if (read_element(item, out[n])) {
                    ++n;
                }
            }
        }
        return n;
    }

    namespace {
        SGCL_INLINE_HOT std::string_view view_of(const std::string_view& s) noexcept {
            return s;
        }

        SGCL_INLINE_HOT std::string_view view_of(const string& s) noexcept {
            return s.as_string_view();
        }

        template<class S>
        int best_media_of(const http::headers& h, const S* offered, size_t n) noexcept {
            if (n == 0) {
                return -1;
            }
            AcceptRange ranges[AcceptRangesMax];
            const int count = accept_ranges(h, "accept", ranges);
            if (count < 0) {
                return 0;
            }
            // the ranges split once: type, subtype, parameters (a range that
            // is none left out)
            MediaType split[AcceptRangesMax];
            int levels[AcceptRangesMax];
            int m = 0;
            for (int k = 0; k < count; ++k) {
                MediaType range;
                if (!split_media(ranges[k].value, range)) {
                    continue;
                }
                if (range.type == "*" && range.subtype != "*") {
                    continue;   // "*/html" is no media range
                }
                range.params = ranges[k].params;
                levels[m] = range.type == "*" ? 0 : range.subtype == "*" ? 1 : 2;
                ranges[m].q = ranges[k].q;
                split[m++] = range;
            }
            int best = -1;
            int best_q = 0;
            for (size_t i = 0; i < n; ++i) {
                MediaType offer;
                const bool parsed = split_media(view_of(offered[i]), offer);
                int specificity = -1;
                int q = 0;
                for (int k = 0; k < m; ++k) {
                    const MediaType& range = split[k];
                    const int level = levels[k];
                    if (level >= 1 && (!parsed || !iequal(range.type, offer.type))) {
                        continue;
                    }
                    if (level == 2 && !iequal(range.subtype, offer.subtype)) {
                        continue;
                    }
                    if (level * 1000 + 999 <= specificity) {
                        continue;   // a match could not be more specific than the one found
                    }
                    int matched = 0;
                    if (!range.params.empty()) {
                        matched = params_match(range.params, parsed ? offer.params : std::string_view());
                        if (matched < 0) {
                            continue;
                        }
                    }
                    const int sp = level * 1000 + matched;
                    if (sp > specificity) {
                        specificity = sp;
                        q = ranges[k].q;
                    }
                }
                if (q > best_q) {
                    best_q = q;
                    best = int(i);
                }
            }
            return best;
        }
    }

    int best_media(const http::headers& h, const std::string_view* offered, size_t n) noexcept {
        return best_media_of(h, offered, n);
    }

    int best_media(const http::headers& h, const string* offered, size_t n) noexcept {
        return best_media_of(h, offered, n);
    }

    int best_language(const http::headers& h, const string* offered, size_t n) noexcept {
        if (n == 0) {
            return -1;
        }
        AcceptRange ranges[AcceptRangesMax];
        const int count = accept_ranges(h, "accept-language", ranges);
        if (count < 0) {
            return 0;
        }
        // the ranges by weight, the heaviest first, equal ones in their
        // order: an insertion sort of at most 64 indices
        int order[AcceptRangesMax];
        int m = 0;
        for (int k = 0; k < count; ++k) {
            if (ranges[k].q <= 0) {
                continue;
            }
            int j = m++;
            while (j > 0 && ranges[order[j - 1]].q < ranges[k].q) {
                order[j] = order[j - 1];
                --j;
            }
            order[j] = k;
        }
        for (int i = 0; i < m; ++i) {
            std::string_view range = ranges[order[i]].value;
            if (range == "*") {
                continue;   // "*" says nothing lookup can use: skipped (RFC 4647 §3.4), the default when nothing else matches
            }
            while (!range.empty()) {
                for (size_t t = 0; t < n; ++t) {
                    if (iequal(offered[t].as_string_view(), range)) {
                        return int(t);
                    }
                }
                size_t dash = range.rfind('-');
                if (dash == std::string_view::npos) {
                    break;
                }
                range = range.substr(0, dash);
                // a single-letter subtag left at the end goes too ("en-a" of
                // "en-a-bbb")
                dash = range.rfind('-');
                if (dash != std::string_view::npos && dash + 2 == range.size()) {
                    range = range.substr(0, dash);
                }
            }
        }
        return -1;
    }

    int best_languages(const http::headers& h, const string* offered, size_t n, int* out) noexcept {
        AcceptRange ranges[AcceptRangesMax];
        const int count = accept_ranges(h, "accept-language", ranges);
        int m = 0;
        if (count < 0) {
            for (size_t i = 0; i < n; ++i) {
                out[m++] = int(i);   // no field: every language acceptable, in the offers' order
            }
            return m;
        }
        // each offer's weight: the q of the longest range that matches it by
        // RFC 4647 §3.3.1 (the range itself, or a prefix of the tag up to a
        // "-"; "*" every tag, the least specific), 0 when none does
        int weight[AcceptRangesMax * 4];
        const size_t limit = std::min(n, sizeof weight / sizeof weight[0]);
        for (size_t t = 0; t < limit; ++t) {
            const std::string_view tag = offered[t].as_string_view();
            int best_len = -1;
            int q = 0;
            for (int k = 0; k < count; ++k) {
                const std::string_view r = ranges[k].value;
                int len;
                if (r == "*") {
                    len = 0;
                } else if (iequal(r, tag) || (tag.size() > r.size() && tag[r.size()] == '-' && iequal(tag.substr(0, r.size()), r))) {
                    len = int(r.size());
                } else {
                    continue;
                }
                if (len > best_len) {
                    best_len = len;
                    q = ranges[k].q;
                }
            }
            weight[t] = q;
        }
        // the acceptable offers by weight, equal ones in the offers' order
        for (size_t t = 0; t < limit; ++t) {
            if (weight[t] <= 0) {
                continue;
            }
            int j = m++;
            while (j > 0 && weight[out[j - 1]] < weight[t]) {
                out[j] = out[j - 1];
                --j;
            }
            out[j] = int(t);
        }
        return m;
    }

    CodingWeights coding_weights(const http::headers& h) noexcept {
        CodingWeights w;
        AcceptRange ranges[AcceptRangesMax];
        const int count = accept_ranges(h, "accept-encoding", ranges);
        if (count <= 0) {
            return w;   // no field: identity is what a client without one takes (RFC 9110 §12.5.3)
        }
        int star = -1;
        for (int k = 0; k < count; ++k) {
            const std::string_view v = ranges[k].value;
            const int q = ranges[k].q;
            if (v == "*") {
                star = q;
            } else if (iequal(v, "identity")) {
                w.identity = q;
            } else if (iequal(v, "br")) {
                w.br = q;
            } else if (iequal(v, "zstd")) {
                w.zstd = q;
            } else if (iequal(v, "gzip") || iequal(v, "x-gzip")) {
                w.gzip = std::max(w.gzip, q);
            }
        }
        // a coding not named takes "*"'s weight
        w.br = w.br >= 0 ? w.br : star;
        w.zstd = w.zstd >= 0 ? w.zstd : star;
        w.gzip = w.gzip >= 0 ? w.gzip : star;
        w.acceptable = (w.br > 0 ? CodingBr : 0u) | (w.zstd > 0 ? CodingZstd : 0u) | (w.gzip > 0 ? CodingGzip : 0u);
        return w;
    }

    unsigned choose_coding(const CodingWeights& w, unsigned available) noexcept {
        unsigned chosen = 0;
        int chosen_q = 0;
        const unsigned codings[3] = {CodingBr, CodingZstd, CodingGzip};
        const int weights[3] = {w.br, w.zstd, w.gzip};
        for (int i = 0; i < 3; ++i) {
            if ((available & codings[i]) && weights[i] > chosen_q) {
                chosen_q = weights[i];
                chosen = codings[i];
            }
        }
        if (chosen && w.identity > chosen_q) {
            return 0;
        }
        return chosen;
    }

    unsigned best_coding(const http::headers& h, unsigned available) noexcept {
        if (!available) {
            return 0;
        }
        return choose_coding(coding_weights(h), available);
    }

    std::string_view coding_name(unsigned c) noexcept {
        return c == CodingBr ? "br" : c == CodingZstd ? "zstd" : c == CodingGzip ? "gzip" : "identity";
    }

    std::string_view coding_suffix(unsigned c) noexcept {
        return c == CodingBr ? ".br" : c == CodingZstd ? ".zst" : c == CodingGzip ? ".gz" : "";
    }
}
