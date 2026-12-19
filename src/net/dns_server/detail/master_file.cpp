//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/master_file.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    bool DnsLexer::next(DnsLine& out, std::string& error) {
        out.tokens.clear();
        out.blank_owner = false;
        for (;;) {
            if (_i >= _s.size() && _depth == 0) {
                return false;
            }
            out.line = _line;
            bool start = true;
            bool got = false;
            while (_i < _s.size()) {
                char c = _s[_i];
                if (c == '\n') {
                    ++_i;
                    ++_line;
                    if (_depth == 0) {
                        break;
                    }
                    start = false;
                    continue;
                }
                if (c == ' ' || c == '\t' || c == '\r') {
                    if (start && _depth == 0 && !got && c != '\r') {
                        out.blank_owner = true;
                    }
                    ++_i;
                    start = false;
                    continue;
                }
                start = false;
                if (c == ';') {
                    while (_i < _s.size() && _s[_i] != '\n') {
                        ++_i;
                    }
                    continue;
                }
                if (c == '(') {
                    ++_depth;
                    ++_i;
                    continue;
                }
                if (c == ')') {
                    if (_depth == 0) {
                        error = "a ')' without its '('";
                        return false;
                    }
                    --_depth;
                    ++_i;
                    continue;
                }
                DnsToken t;
                if (!_word(t, error)) {
                    return false;
                }
                out.tokens.push_back(t);
                got = true;
            }
            if (_i >= _s.size() && _depth != 0) {
                error = "a '(' without its ')'";
                _depth = 0;
                return false;
            }
            if (got) {
                return true;
            }
            out.blank_owner = false;
        }
    }

    bool DnsLexer::_word(DnsToken& t, std::string& error) {
        if (_s[_i] == '"') {
            size_t begin = ++_i;
            while (_i < _s.size() && _s[_i] != '"') {
                if (_s[_i] == '\n') {
                    error = "a quoted string runs past the end of its line";
                    return false;
                }
                if (_s[_i] == '\\') {
                    ++_i;
                }
                ++_i;
            }
            if (_i >= _s.size()) {
                error = "a quoted string without its closing quote";
                return false;
            }
            t.text = _s.substr(begin, _i - begin);
            t.quoted = true;
            ++_i;
            return true;
        }
        size_t begin = _i;
        while (_i < _s.size()) {
            char c = _s[_i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ';' || c == '(' || c == ')') {
                break;
            }
            if (c == '\\') {
                _i += 2;
                continue;
            }
            if (c == '"') {
                ++_i;
                while (_i < _s.size() && _s[_i] != '"' && _s[_i] != '\n') {
                    if (_s[_i] == '\\') {
                        ++_i;
                    }
                    ++_i;
                }
                if (_i >= _s.size() || _s[_i] != '"') {
                    error = "a quoted string without its closing quote";
                    return false;
                }
            }
            ++_i;
        }
        if (_i > _s.size()) {
            _i = _s.size();   // an escape at the very end
        }
        t.text = _s.substr(begin, _i - begin);
        t.quoted = false;
        return true;
    }

    int dns_class_word(std::string_view s) noexcept {
        if (dns_ascii_iequal(s, "IN") || dns_ascii_iequal(s, "CLASS1")) {
            return 1;
        }
        if (dns_ascii_iequal(s, "CH") || dns_ascii_iequal(s, "HS") || dns_ascii_iequal(s, "CS") || dns_ascii_iequal(s, "NONE") || dns_ascii_iequal(s, "ANY") ||
            (s.size() > 5 && dns_ascii_iequal(s.substr(0, 5), "CLASS"))) {
            return -1;
        }
        return 0;
    }

    bool DnsZoneRecords::add(const uint8_t* owner, size_t owner_size, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t n, size_t line, std::string& error) {
        DnsZoneRecord r;
        if (!list.empty() && list.back().owner_size == owner_size && std::memcmp(names.data() + list.back().owner_at, owner, owner_size) == 0) {
            r.owner_at = list.back().owner_at;   // the record before's owner, the same bytes: shared
        } else {
            if (owner_size > 0xFFFFFFFFu - names.size()) {
                error = "the zone's names hold more than 4 GiB";
                return false;
            }
            r.owner_at = uint32_t(names.size());
            names.insert(names.end(), owner, owner + owner_size);
        }
        if (n > 0xFFFFFFFFu - data.size()) {
            error = "the zone's records hold more than 4 GiB of data";
            return false;
        }
        if (list.size() >= 0xFFFFFFFFu - 1) {
            error = "the zone's records hold more than 4 GiB of data";
            return false;
        }
        r.data_at = uint32_t(data.size());
        data.insert(data.end(), rdata, rdata + n);
        r.ttl = ttl;
        r.type = type;
        r.data_size = uint16_t(n);
        r.owner_size = uint8_t(owner_size);
        r.line = line;
        list.push_back(r);
        return true;
    }

    bool dns_record_fields(const DnsLine& l, size_t first, DnsMasterState& st, DnsParsedRecord& r, std::string& error, bool& ttl_given) {
        size_t i = first;
        ttl_given = false;
        bool class_given = false;
        for (int k = 0; k < 2 && i < l.tokens.size(); ++k) {
            const DnsToken& t = l.tokens[i];
            if (t.quoted) {
                break;
            }
            uint32_t ttl = 0;
            int klass = dns_class_word(t.text);
            if (klass < 0) {
                error = "class " + std::string(t.text) + ": a zone is of class IN";
                return false;
            }
            if (klass > 0 && !class_given) {
                class_given = true;
                ++i;
            } else if (!ttl_given && dns_ttl_from_text(t.text, ttl) && !dns_type_from_text(t.text)) {   // a TTL first: a type's word is none, so the type is looked up once
                ttl_given = true;
                r.ttl = ttl;
                ++i;
            } else {
                break;
            }
        }
        if (i >= l.tokens.size()) {
            error = "a record without a type";
            return false;
        }
        auto type = l.tokens[i].quoted ? nullopt : dns_type_from_text(l.tokens[i].text);
        if (!type) {
            error = "an unknown type " + std::string(l.tokens[i].text);
            return false;
        }
        if (*type == dns_type::opt || *type == dns_type::tsig || *type == 249 || *type == dns_type::any || *type == dns_type::axfr || *type == dns_type::ixfr) {
            error = "type " + dns_type_text(*type) + " is no record of a zone";
            return false;
        }
        r.type = *type;
        ++i;
        if (!dns_rdata_from_text(r.type, l.tokens.data() + i, l.tokens.size() - i, st.origin, r.rdata, error)) {
            return false;
        }
        if (!dns_rdata_check(r.type, r.rdata.data(), r.rdata.size())) {
            error = dns_type_text(r.type) + ": the generic data does not fit the type";
            return false;
        }
        if (!ttl_given) {
            if (st.default_ttl) {
                r.ttl = *st.default_ttl;
            } else if (st.last_ttl) {
                r.ttl = *st.last_ttl;
            } else if (r.type == dns_type::soa && r.rdata.size() >= 20) {
                r.ttl = dns_u32(r.rdata.data() + r.rdata.size() - 4);   // the SOA's own MINIMUM
            } else {
                r.ttl = 3600;   // a record before the SOA, with no $TTL and no TTL of its own
            }
        }
        st.last_ttl = r.ttl;
        return true;
    }

    bool dns_generate_expand(std::string_view tmpl, int64_t value, std::string& out) {
        out.clear();
        for (size_t i = 0; i < tmpl.size(); ++i) {
            char c = tmpl[i];
            if (c == '\\' && i + 1 < tmpl.size() && tmpl[i + 1] == '$') {
                out += '$';
                ++i;
                continue;
            }
            if (c != '$') {
                out += c;
                continue;
            }
            int64_t offset = 0;
            uint64_t width = 0;
            char base = 'd';
            if (i + 1 < tmpl.size() && tmpl[i + 1] == '{') {
                size_t close = tmpl.find('}', i);
                if (close == std::string_view::npos) {
                    return false;
                }
                std::string_view spec = tmpl.substr(i + 2, close - i - 2);
                size_t c1 = spec.find(',');
                std::string_view off = spec.substr(0, c1);
                bool negative = !off.empty() && off[0] == '-';
                uint64_t o = 0;
                if (!dns_number(negative ? off.substr(1) : off, 65535, o)) {
                    return false;
                }
                offset = negative ? -int64_t(o) : int64_t(o);
                if (c1 != std::string_view::npos) {
                    std::string_view rest = spec.substr(c1 + 1);
                    size_t c2 = rest.find(',');
                    if (!dns_number(rest.substr(0, c2), 255, width)) {
                        return false;
                    }
                    if (c2 != std::string_view::npos) {
                        std::string_view b = rest.substr(c2 + 1);
                        if (b.size() != 1 || std::string_view("doxXnN").find(b[0]) == std::string_view::npos) {
                            return false;
                        }
                        base = b[0];
                    }
                }
                i = close;
            }
            int64_t v = value + offset;
            if (v < 0) {
                return false;
            }
            std::string digits;
            if (base == 'n' || base == 'N') {
                // nibbles, lowest first, dot-separated (a reverse IPv6 name)
                const char* hex = base == 'n' ? "0123456789abcdef" : "0123456789ABCDEF";
                uint64_t x = uint64_t(v);
                size_t count = 0;
                do {
                    if (count) {
                        digits += '.';
                    }
                    digits += hex[x & 15];
                    x >>= 4;
                    ++count;
                } while (x != 0 || count * 2 - 1 < width);
                out += digits;
                continue;
            }
            char buf[32];
            const char* fmt = base == 'o' ? "%llo" : base == 'x' ? "%llx" : base == 'X' ? "%llX" : "%lld";
            std::snprintf(buf, sizeof buf, fmt, (long long)v);
            digits = buf;
            while (digits.size() < width) {
                digits.insert(digits.begin(), '0');
            }
            out += digits;
        }
        return true;
    }

    namespace {
        // A file $INCLUDEd being read: its text (the object does not move:
        // a unique_ptr's, so the lexer over the text, in the loop's list of
        // lexers, stays valid), its state, the directory its own $INCLUDEs
        // start from, and the path and the line of the $INCLUDE that named
        // it, for its errors
        struct DnsIncluded {
            std::string text;
            DnsMasterState st;
            std::string dir;
            std::string path;
            size_t line;

            DnsIncluded(std::string t, const DnsMasterState& s, std::string d, std::string p, size_t at)
            : text(std::move(t)), st(s), dir(std::move(d)), path(std::move(p)), line(at) {
            }
        };
    }

    // The files $INCLUDEd are read by a loop over the files open, not a call
    // a file (DESIGN 545, 1213), 8 deep at most: a frame is a file's text,
    // lexer and state
    bool dns_parse_master(std::string_view text, DnsMasterState& root_st, DnsZoneRecords& out, std::string& error,
                                 const DnsIncludeReader* include, const std::string& root_dir, int depth) {
        DnsLexer root_lex(text);
        std::vector<std::unique_ptr<DnsIncluded>> open;   // the files $INCLUDEd open, outermost first
        std::vector<DnsLexer> lexers;                     // a lexer over each one's text, in the same order
        DnsLine l;
        DnsParsedRecord r;   // a line's fields and data, reused line after line; its owner is not used
        DnsName owner;
        std::string why;
        std::string where;
        auto fail = [&](size_t line) {
            error = "line " + std::to_string(line) + ": " + why;
            for (size_t k = open.size(); k-- > 0;) {
                error = "line " + std::to_string(open[k]->line) + ": " + open[k]->path + ": " + error;
            }
            return false;
        };
        for (;;) {
            DnsLexer& lex = open.empty() ? root_lex : lexers.back();
            DnsMasterState& st = open.empty() ? root_st : open.back()->st;
            const std::string& dir = open.empty() ? root_dir : open.back()->dir;
            why.clear();
            if (!lex.next(l, why)) {
                if (!why.empty()) {
                    return fail(lex.line());
                }
                if (open.empty()) {
                    break;
                }
                // the origin is restored after the file (RFC 1035 §5.1); the rest of the state goes on
                DnsMasterState& around = open.size() == 1 ? root_st : open[open.size() - 2]->st;
                around.default_ttl = st.default_ttl;
                around.last_ttl = st.last_ttl;
                around.last_owner = st.last_owner;
                around.has_owner = st.has_owner;
                around.generated = st.generated;
                around.includes = st.includes;
                around.included_bytes = st.included_bytes;
                lexers.pop_back();
                open.pop_back();
                continue;
            }
            std::string_view first = l.tokens[0].text;
            if (!l.blank_owner && !l.tokens[0].quoted && !first.empty() && first[0] == '$') {
                if (dns_ascii_iequal(first, "$ORIGIN")) {
                    DnsName o;
                    if (l.tokens.size() != 2 || !dns_name_of_text(l.tokens[1].text, st.has_origin ? st.origin : DnsName(), o)) {
                        why = "$ORIGIN takes one name";
                        return fail(l.line);
                    }
                    st.origin = o;
                    st.has_origin = true;
                    continue;
                }
                if (dns_ascii_iequal(first, "$TTL")) {
                    uint32_t ttl = 0;
                    if (l.tokens.size() != 2 || !dns_ttl_from_text(l.tokens[1].text, ttl)) {
                        why = "$TTL takes one time";
                        return fail(l.line);
                    }
                    st.default_ttl = ttl;
                    continue;
                }
                if (dns_ascii_iequal(first, "$INCLUDE")) {
                    if (!include) {
                        why = "$INCLUDE in a zone given as text (zone::load reads files)";
                        return fail(l.line);
                    }
                    if (l.tokens.size() < 2 || l.tokens.size() > 3) {
                        why = "$INCLUDE takes a file and an origin";
                        return fail(l.line);
                    }
                    if (depth + int(open.size()) >= 8) {
                        why = "$INCLUDE nested past 8 files";
                        return fail(l.line);
                    }
                    if (st.includes >= DnsMaxIncludes) {
                        why = "more than " + std::to_string(DnsMaxIncludes) + " $INCLUDEs in the file and its includes";
                        return fail(l.line);
                    }
                    ++st.includes;
                    std::string path(l.tokens[1].text);
                    if (!path.empty() && path[0] != '/' && !dir.empty()) {
                        path = dir + "/" + path;
                    }
                    std::string included;
                    if (!(*include)(path, included, why)) {
                        return fail(l.line);
                    }
                    if (included.size() > DnsMaxIncludedBytes - st.included_bytes) {
                        why = "more than " + std::to_string(DnsMaxIncludedBytes >> 20) + " MB of text $INCLUDEd in all";
                        return fail(l.line);
                    }
                    st.included_bytes += included.size();
                    DnsMasterState inner = st;
                    if (l.tokens.size() == 3) {
                        DnsName o;
                        if (!dns_name_of_text(l.tokens[2].text, st.origin, o)) {
                            why = "$INCLUDE's origin is no name";
                            return fail(l.line);
                        }
                        inner.origin = o;
                        inner.has_origin = true;
                    }
                    std::string sub_dir = path.substr(0, path.find_last_of('/') == std::string::npos ? 0 : path.find_last_of('/'));
                    open.push_back(std::make_unique<DnsIncluded>(std::move(included), inner, std::move(sub_dir), std::move(path), l.line));
                    lexers.emplace_back(open.back()->text);
                    continue;   // the file's lines, then this one's again
                }
                if (dns_ascii_iequal(first, "$GENERATE")) {
                    // $GENERATE range lhs [ttl] [class] type rhs
                    if (l.tokens.size() < 4) {
                        why = "$GENERATE takes a range, an owner, a type and data";
                        return fail(l.line);
                    }
                    std::string_view range = l.tokens[1].text;
                    size_t dash = range.find('-');
                    size_t slash = range.find('/');
                    uint64_t start = 0, stop = 0, step = 1;
                    if (dash == std::string_view::npos || !dns_number(range.substr(0, dash), 0xFFFFFFFFu, start) ||
                        !dns_number(range.substr(dash + 1, slash == std::string_view::npos ? std::string_view::npos : slash - dash - 1), 0xFFFFFFFFu, stop) ||
                        (slash != std::string_view::npos && !dns_number(range.substr(slash + 1), 0xFFFFFFFFu, step)) || step == 0 || stop < start ||
                        (stop - start) / step >= st.max_generated) {
                        why = "$GENERATE's range is start-stop[/step], at most " + std::to_string(st.max_generated) + " records";
                        return fail(l.line);
                    }
                    if ((stop - start) / step + 1 > st.max_generated - st.generated) {
                        why = "$GENERATE: more than " + std::to_string(st.max_generated) + " records in the file and its includes";
                        return fail(l.line);
                    }
                    st.generated += size_t((stop - start) / step + 1);
                    // the cap counts the names a record makes above its owner
                    // too: the zone's build gives each missing ancestor a node,
                    // and a deep owner whose varying label stands near the
                    // origin makes up to 126 new ones a record, which nothing
                    // of the line's length bounds. An ancestor the previous
                    // record of the line shares, or the origin and above,
                    // counts nothing; one an earlier record made may count
                    // again (at most what the build makes)
                    DnsName shared = st.origin;
                    std::string owner_text, data_text;
                    for (uint64_t v = start; v <= stop; v += step) {
                        if (!dns_generate_expand(l.tokens[2].text, int64_t(v), owner_text) || !dns_generate_expand(l.tokens.back().text, int64_t(v), data_text)) {
                            why = "$GENERATE: a bad ${...}";
                            return fail(l.line);
                        }
                        DnsLine g;
                        g.line = l.line;
                        g.tokens.push_back(DnsToken{owner_text, false});
                        for (size_t k = 3; k + 1 < l.tokens.size(); ++k) {
                            g.tokens.push_back(l.tokens[k]);
                        }
                        g.tokens.push_back(DnsToken{data_text, l.tokens.back().quoted});
                        if (!dns_name_of_text(owner_text, st.origin, owner)) {
                            why = "$GENERATE: no name " + owner_text;
                            return fail(l.line);
                        }
                        size_t above = dns_names_above(owner, shared, st.origin);
                        if (above > st.max_generated - st.generated) {
                            why = "$GENERATE: more than " + std::to_string(st.max_generated) + " records and names above their owners in the file and its includes";
                            return fail(l.line);
                        }
                        st.generated += above;
                        shared = owner;
                        bool ttl_given = false;
                        if (!dns_record_fields(g, 1, st, r, why, ttl_given)) {
                            why = "$GENERATE: " + why;
                            return fail(l.line);
                        }
                        if (!out.add(owner, r.type, r.ttl, r.rdata, l.line, why)) {
                            return fail(l.line);
                        }
                        if (v > 0xFFFFFFFFu - step) {
                            break;
                        }
                    }
                    continue;
                }
                why = "an unknown directive " + std::string(first);
                return fail(l.line);
            }
            size_t fields = 0;
            if (l.blank_owner) {
                if (!st.has_owner) {
                    why = "a record without an owner (the first record names one)";
                    return fail(l.line);
                }
            } else {
                if (l.tokens[0].quoted || !dns_name_of_text(first, st.origin, st.last_owner)) {
                    why = "no name: " + std::string(first);
                    return fail(l.line);
                }
                if (!st.has_origin) {
                    if (!(first.size() > 0 && first.back() == '.' && (first.size() < 2 || first[first.size() - 2] != '\\'))) {
                        why = "a relative name without an origin";
                        return fail(l.line);
                    }
                    st.origin = st.last_owner;   // the first owner, absolute: the zone's apex
                    st.has_origin = true;
                }
                st.has_owner = true;
                fields = 1;
            }
            bool ttl_given = false;
            if (!dns_record_fields(l, fields, st, r, why, ttl_given)) {
                return fail(l.line);
            }
            if (!out.add(st.last_owner, r.type, r.ttl, r.rdata, l.line, why)) {
                return fail(l.line);
            }
        }
        return true;
    }

    size_t dns_names_above(const DnsName& owner, const DnsName& previous, const DnsName& origin) noexcept {
        // each name's label starts, then the labels both end with, compared
        // from the right without regard to the case of ASCII letters
        auto starts = [](const DnsName& n, uint8_t (&at)[DnsMaxName / 2 + 1]) noexcept {
            size_t k = 0;
            for (size_t i = 0; n.bytes[i] != 0; i += size_t(n.bytes[i]) + 1) {
                at[k++] = uint8_t(i);
            }
            return k;
        };
        auto common = [](const DnsName& a, const uint8_t* at_a, size_t na, const DnsName& b, const uint8_t* at_b, size_t nb) noexcept {
            size_t k = 0;
            while (k < na && k < nb) {
                const uint8_t* x = a.bytes + at_a[na - 1 - k];
                const uint8_t* y = b.bytes + at_b[nb - 1 - k];
                if (x[0] != y[0] || !dns_ascii_iequal(std::string_view(reinterpret_cast<const char*>(x + 1), x[0]),
                                                      std::string_view(reinterpret_cast<const char*>(y + 1), y[0]))) {
                    break;
                }
                ++k;
            }
            return k;
        };
        uint8_t at_owner[DnsMaxName / 2 + 1], at_previous[DnsMaxName / 2 + 1], at_origin[DnsMaxName / 2 + 1];
        size_t n = starts(owner, at_owner);
        size_t kept = std::max(common(owner, at_owner, n, previous, at_previous, starts(previous, at_previous)),
                               common(owner, at_owner, n, origin, at_origin, starts(origin, at_origin)));
        return n > kept + 1 ? n - kept - 1 : 0;
    }

    bool dns_tokens_of(std::string_view text, std::vector<DnsToken>& out, std::string& error) {
        out.clear();
        DnsLexer lex(text);
        DnsLine l;
        while (lex.next(l, error)) {
            out.insert(out.end(), l.tokens.begin(), l.tokens.end());
        }
        return error.empty();
    }

    bool dns_record_wire(const dns::record& r, const DnsName& origin, DnsName& owner, DnsBytes& rdata, std::string& error) {
        if (!dns_name_of_text(r.name.as_string_view(), origin, owner)) {
            error = "no name: \"" + std::string(r.name.as_string_view()) + "\"";
            return false;
        }
        uint16_t type = uint16_t(r.type);
        if (type == dns_type::opt || type == dns_type::tsig || type == 249 || type == dns_type::any || type == dns_type::axfr || type == dns_type::ixfr) {
            error = "type " + dns_type_text(type) + " is no record's";
            return false;
        }
        std::vector<DnsToken> tokens;
        if (!dns_tokens_of(r.data.as_string_view(), tokens, error)) {
            return false;
        }
        if (!dns_rdata_from_text(type, tokens.data(), tokens.size(), origin, rdata, error)) {
            return false;
        }
        if (!dns_rdata_check(type, rdata.data(), rdata.size())) {
            error = dns_type_text(type) + ": the generic data does not fit the type";
            return false;
        }
        return true;
    }

    dns::record dns_record_of(const DnsName& owner, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t n) {
        std::string data;
        if (!dns_rdata_to_text(type, rdata, n, data)) {
            data = "\\# " + std::to_string(n);
            if (n) {
                data += ' ';
                dns_hex_encode(rdata, n, data);
            }
        }
        dns::record r;
        r.name = dns_name_string(owner);
        r.type = dns::type(type);
        r.ttl = ttl;
        r.data = string(std::string_view(data));
        return r;
    }
}
