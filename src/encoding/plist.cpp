//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/plist.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <sgcl/encoding/plist.h>
#include <src/core/detail/text_simd.h>
#include <src/encoding/mixin/document_ops.h>
#include <sgcl/io/file.h>
#include <cmath>
#include <charconv>
#include <src/encoding/plist_state.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        auto PlistAccess::make(PlistData d) noexcept -> plist {
            plist p{plist::NoValue{}};
            p._data = make_tracked<PlistData>(std::move(d));
            return p;
        }

        auto PlistAccess::data(const plist& p) noexcept -> const PlistData& {
            return *p._data;
        }

        int64_t plist_date_micros(double s) noexcept {
            const int64_t near = int64_t(std::llround(s * 1e6));
            for (int64_t step : {0, -1, 1, -2, 2}) {
                if (double(near + step) / 1e6 == s) {
                    return near + step;
                }
            }
            return near;
        }

        int64_t plist_days_from_civil(int64_t y, unsigned m, unsigned d) noexcept {
            y -= m <= 2;
            const int64_t era = (y >= 0 ? y : y - 399) / 400;
            const unsigned yoe = unsigned(y - era * 400);
            const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
            const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
            return era * 146097 + int64_t(doe) - 719468;
        }

        void plist_civil_from_days(int64_t z, int64_t& y, unsigned& m, unsigned& d) noexcept {
            z += 719468;
            const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
            const unsigned doe = unsigned(z - era * 146097);
            const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
            y = int64_t(yoe) + era * 400;
            const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
            const unsigned mp = (5 * doy + 2) / 153;
            d = doy - (153 * mp + 2) / 5 + 1;
            m = mp + (mp < 10 ? 3 : -9);
            y += m <= 2;
        }

        std::string plist_date_text(int64_t ns) {
            int64_t s = ns >= 0 ? ns / 1000000000 : -((-ns + 999999999) / 1000000000);
            int64_t days = s >= 0 ? s / 86400 : -((-s + 86399) / 86400);
            int64_t rest = s - days * 86400;
            int64_t y;
            unsigned m, d;
            plist_civil_from_days(days, y, m, d);
            char buf[40];
            std::snprintf(buf, sizeof buf, "%04lld-%02u-%02uT%02lld:%02lld:%02lldZ", (long long)y, m, d, (long long)(rest / 3600),
                          (long long)(rest / 60 % 60), (long long)(rest % 60));
            return buf;
        }

        optional<int64_t> plist_date_of(std::string_view t) noexcept {
            auto num = [&](size_t at, size_t n, int64_t& v) {
                if (t.size() < at + n) {
                    return false;
                }
                v = 0;
                for (size_t k = 0; k < n; ++k) {
                    const char c = t[at + k];
                    if (c < '0' || c > '9') {
                        return false;
                    }
                    v = v * 10 + (c - '0');
                }
                return true;
            };
            while (!t.empty() && (t.front() == ' ' || t.front() == '\t' || t.front() == '\n' || t.front() == '\r')) {
                t.remove_prefix(1);
            }
            while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\n' || t.back() == '\r')) {
                t.remove_suffix(1);
            }
            if (t.empty() || t.back() != 'Z') {
                return nullopt;
            }
            t.remove_suffix(1);
            int64_t y = 0, mo = 1, d = 1, h = 0, mi = 0, s = 0;
            if (!num(0, 4, y)) {
                return nullopt;
            }
            size_t at = 4;
            int64_t* parts[] = {&mo, &d, &h, &mi, &s};
            const char seps[] = {'-', '-', 'T', ':', ':'};
            for (int k = 0; k < 5 && at < t.size(); ++k) {
                if (t[at] != seps[k] || !num(at + 1, 2, *parts[k])) {
                    return nullopt;
                }
                at += 3;
            }
            if (at != t.size() || mo < 1 || mo > 12 || d < 1 || d > plist_month_days(y, mo) || h > 23 || mi > 59 || s > 60) {
                return nullopt;   // a day past its month's (2024-02-31) is no date
            }
            const int64_t days = plist_days_from_civil(y, unsigned(mo), unsigned(d));
            const int64_t seconds = days * 86400 + h * 3600 + mi * 60 + s;
            if (seconds > PlistMaxSeconds || seconds < -PlistMaxSeconds) {
                return nullopt;   // past a datetime's nanoseconds: the years 1678 to 2261
            }
            return seconds * 1000000000;
        }

        bool plist_xml_text_ok(std::string_view s) noexcept {
            unsigned bad = 0;
            for (unsigned char c : s) {
                bad |= unsigned(c < 0x20) & ~unsigned(c == '\t' || c == '\n' || c == '\r');
            }
            return bad == 0 && utf8_text_valid(s.data(), s.data() + s.size());
        }

        void plist_escape(std::string& out, std::string_view s) {
            // the bytes kept as they are, at once, sixteen a step
            namespace text_simd = sgcl::detail::text_simd;
            const char* p = s.data();
            const char* end = p + s.size();
            for (;;) {
                const char* q = text_simd::find_first_of(p, end, text_simd::small_set('&', '<', '>', '\r'));
                out.append(p, size_t(q - p));
                if (q == end) {
                    return;
                }
                switch (*q) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    default: out += "&#13;"; break;   // '\r', kept: a reader of XML turns a bare one into \n
                }
                p = q + 1;
            }
        }

        std::string plist_real_text(double d) {
            if (std::isnan(d)) {
                return "nan";
            }
            if (std::isinf(d)) {
                return d > 0 ? "inf" : "-inf";
            }
            char buf[40];
            auto r = std::to_chars(buf, buf + sizeof buf, d);
            std::string s(buf, size_t(r.ptr - buf));
            if (s.find_first_of(".en") == std::string::npos) {
                s += ".0";
            }
            return s;
        }

        bool plist_xml_open(std::string& out, const PlistData& d, size_t level, bool& ok) {
            out.append(level, '\t');
            switch (d.kind) {
                case plist::kind::dictionary:
                    if (d.members.empty()) {
                        out += "<dict/>\n";
                        return false;
                    }
                    out += "<dict>\n";
                    return true;
                case plist::kind::array:
                    if (d.elements.empty()) {
                        out += "<array/>\n";
                        return false;
                    }
                    out += "<array>\n";
                    return true;
                case plist::kind::string:
                    out += "<string>";
                    ok &= plist_xml_text_ok(d.s.as_string_view());
                    plist_escape(out, d.s.as_string_view());
                    out += "</string>\n";
                    return false;
                case plist::kind::integer:
                    out += "<integer>";
                    out += d.big ? std::to_string(d.u) : std::to_string(d.i);
                    out += "</integer>\n";
                    return false;
                case plist::kind::real:
                    out += "<real>";
                    out += plist_real_text(d.d);
                    out += "</real>\n";
                    return false;
                case plist::kind::boolean:
                    out += d.b ? "<true/>\n" : "<false/>\n";
                    return false;
                case plist::kind::date:
                    out += "<date>";
                    out += plist_date_text(d.ns);
                    out += "</date>\n";
                    return false;
                case plist::kind::data: {
                    // base64 in lines of 76, at the level's indentation
                    out += "<data>\n";
                    const string b = base64::standard.encode(d.bytes);
                    const std::string_view v = b.as_string_view();
                    for (size_t i = 0; i < v.size(); i += 76) {
                        out.append(level, '\t');
                        out.append(v.substr(i, 76));
                        out += '\n';
                    }
                    out.append(level, '\t');
                    out += "</data>\n";
                    return false;
                }
                case plist::kind::uid:
                    // XML has no UID: a dictionary of CF$UID, as CoreFoundation writes it
                    out += "<dict>\n";
                    out.append(level, '\t');
                    out += "\t<key>CF$UID</key>\n";
                    out.append(level, '\t');
                    out += "\t<integer>" + std::to_string(d.u) + "</integer>\n";
                    out.append(level, '\t');
                    out += "</dict>\n";
                    return false;
            }
            return false;
        }

        void plist_xml(std::string& out, const plist& p, int level, bool& ok) {
            struct Open {
                const PlistData* d;
                size_t next;    // the member or element written next
                size_t level;
            };
            std::vector<Open> stack;
            if (plist_xml_open(out, PlistAccess::data(p), size_t(level), ok)) {
                stack.push_back(Open{&PlistAccess::data(p), 0, size_t(level)});
            }
            while (!stack.empty()) {
                const Open at = stack.back();
                const PlistData& d = *at.d;
                const bool dict = d.kind == plist::kind::dictionary;
                const size_t count = dict ? d.members.size() : d.elements.size();
                if (at.next == count) {
                    out.append(at.level, '\t');
                    out += dict ? "</dict>\n" : "</array>\n";
                    stack.pop_back();
                    continue;
                }
                ++stack.back().next;
                const plist* child;
                if (dict) {
                    const auto& m = d.members[at.next];
                    out.append(at.level, '\t');
                    out += "\t<key>";
                    ok &= plist_xml_text_ok(m.key.as_string_view());
                    plist_escape(out, m.key.as_string_view());
                    out += "</key>\n";
                    child = &m.value;
                } else {
                    child = &d.elements[at.next];
                }
                const PlistData& c = PlistAccess::data(*child);
                if (plist_xml_open(out, c, at.level + 1, ok)) {
                    stack.push_back(Open{&c, 0, at.level + 1});
                }
            }
        }

        bool plist_xml_document(const plist& p, std::string& out) {
            out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                  "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n"
                  "<plist version=\"1.0\">\n";
            bool ok = true;
            plist_xml(out, p, 0, ok);
            out += "</plist>\n";
            return ok;
        }

        void PlistXmlScan::_reach_deep(size_t index, bool dict) {
            // the first time past the inline levels: room for as many
            // levels as the depth limit allows and the rest of the text
            // holds (a level takes a start and an end tag, 13 bytes at
            // least), so that a deep document moves no slot and no frame
            // again
            const size_t room = std::min<size_t>(513 - PlistInlineLevels, size_t(_e - _p) / 13 + 1);
            if (index == 0 && _frames.capacity() < PlistInlineLevels + room) {
                _frames.reserve(PlistInlineLevels + room);
            }
            if (dict) {
                if (_members_deep.empty()) {
                    _members_deep.reserve(room);
                }
                while (_members_deep.size() <= index) {
                    _members_deep.emplace_back();
                }
            } else {
                if (_elements_deep.empty()) {
                    _elements_deep.reserve(room);
                }
                while (_elements_deep.size() <= index) {
                    _elements_deep.emplace_back();
                }
            }
        }

        bool PlistXmlScan::document(plist& out) {
            if (!utf8_text_valid(_b, _e)) {
                return _fail(errc::invalid_utf8, _b, "the text is no UTF-8");
            }
            if (_e - _p >= 3 && std::memcmp(_p, "\xEF\xBB\xBF", 3) == 0) {
                _p += 3;
            }
            if (!_misc()) {
                return false;
            }
            if (_starts("<!DOCTYPE")) {
                if (!_doctype() || !_misc()) {
                    return false;
                }
            }
            if (_p == _e) {
                return _fail(errc::unexpected_end, _p, "no root element");
            }
            std::string_view name;
            bool empty = false;
            const char* at = _p;
            if (*_p != '<' || !_start_tag(name, empty)) {
                return failure ? false : _fail(errc::syntax, at, "expected the root element");
            }
            if (name != "plist") {
                return _fail(errc::syntax, at, "the root is no <plist>");
            }
            out = plist();   // an empty <plist/>: an empty dictionary
            if (!empty) {
                if (!_between("a <plist>")) {
                    return false;
                }
                if (!_starts("</")) {
                    if (!value(out, 0) || !_between("a <plist>")) {
                        return false;
                    }
                    if (!_starts("</")) {
                        return _fail(errc::syntax, _p, "a <plist> of more than one value");
                    }
                }
                if (!_end_tag("plist")) {
                    return false;
                }
            }
            if (!_misc()) {
                return false;
            }
            if (_p != _e) {
                return _fail(errc::syntax, _p, "content after the root element");
            }
            return true;
        }

        bool PlistXmlScan::value(plist& out, uint32_t depth) {
            const size_t floor = _frames.size();
            // a dictionary's keys past 16 by level, made only for a level
            // that reaches them (unused: the set of the levels under 16)
            std::vector<PlistKeySet> seen_at;
            PlistKeySet unused;
            plist v = PlistAccess::none();
            int step = _start(v, depth);
            if (step == 0) {
                return false;
            }
            while (_frames.size() > floor) {
                const size_t level = _frames.size() - 1;
                if (step == 1) {
                    if (level < seen_at.size()) {
                        seen_at[level].clear();
                    }
                } else if (step == 2) {
                    // a container read whole: into the one it lies in (a
                    // dictionary's member waits for it with its key)
                    if (_frames[_frames.size() - 1].dict) {
                        _members_at(level).back().value = std::move(v);
                    } else {
                        _elements_at(level).push_back(std::move(v));
                    }
                }
                const Open f = _frames[_frames.size() - 1];
                if (f.dict) {
                    if (!_between("a <dict>")) {
                        return false;
                    }
                    if (_starts("</")) {
                        if (!_end_tag("dict")) {
                            return false;
                        }
                        v = _close();
                        step = 2;
                        continue;
                    }
                    const char* key_at = _p;
                    std::string_view kn;
                    bool key_empty = false;
                    if (!_start_tag(kn, key_empty)) {
                        return false;
                    }
                    if (kn != "key") {
                        return _fail(errc::syntax, key_at, "expected a <key> in a <dict>");
                    }
                    if (key_empty) {
                        _text.clear();
                    } else if (!_content("key")) {
                        return false;
                    }
                    string key(_text);
                    if (!_between("a <dict>")) {
                        return false;
                    }
                    if (_starts("</")) {
                        return _fail(errc::syntax, _p, "a <key> without its value");
                    }
                    PlistKeySet* seen = &unused;
                    if (_members_at(level).size() >= 16) {
                        if (seen_at.size() <= level) {
                            seen_at.resize(level + 1);
                        }
                        seen = &seen_at[level];
                    }
                    if (_has_key(_members_at(level), key, *seen)) {
                        return _fail(errc::duplicate_key, key_at, "the key \"" + std::string(key.as_string_view()) + "\" given twice");
                    }
                    v = PlistAccess::none();
                    step = _start(v, f.depth + 1);
                    if (step == 0) {
                        return false;
                    }
                    // a value read whole makes the member at once; a
                    // container opened leaves it waiting (its level's slots
                    // read again: the open may have grown them)
                    vector<plist::member>& members = _members_at(level);
                    if (step == 2) {
                        members.emplace_back(key, v);   // made in place: one store of each word
                    } else {
                        members.emplace_back(key, PlistAccess::none());
                    }
                    if (!seen->empty()) {
                        seen->insert(members.back().key.as_string_view());
                    }
                    step = step == 2 ? 3 : 1;   // 3: taken
                    continue;
                }
                if (!_between("an <array>")) {
                    return false;
                }
                if (_starts("</")) {
                    if (!_end_tag("array")) {
                        return false;
                    }
                    v = _close();
                    step = 2;
                    continue;
                }
                v = PlistAccess::none();
                step = _start(v, f.depth + 1);
                if (step == 0) {
                    return false;
                }
            }
            out = std::move(v);
            return true;
        }

        int PlistXmlScan::_start(plist& out, uint32_t depth) {
            if (depth > 512) {
                _fail(errc::depth_limit, _p, "nesting deeper than 512");
                return 0;
            }
            const char* at = _p;
            std::string_view n;
            bool empty = false;
            if (!_start_tag(n, empty)) {
                return 0;
            }
            if (n == "dict" || n == "array") {
                const bool dict = n == "dict";
                if (empty) {
                    tracked_ptr<PlistData> made = make_tracked<PlistData>();
                    made->kind = dict ? plist::kind::dictionary : plist::kind::array;
                    out = PlistAccess::adopt(std::move(made));
                    return 2;
                }
                const size_t level = _frames.size();
                _frames.push_back(Open{depth, dict});
                _reach(level, dict);
                if (dict) {
                    _members_at(level).clear();
                } else {
                    _elements_at(level).clear();
                }
                return 1;
            }
            tracked_ptr<PlistData> made = make_tracked<PlistData>();   // filled in place
            PlistData& d = *made;
            const std::string name(n);
            _text.clear();
            if (!empty && !_content(name)) {
                return 0;
            }
            if (name == "string") {
                d.kind = plist::kind::string;
                d.s = string(_text);
            } else if (name == "integer") {
                d.kind = plist::kind::integer;
                if (!_integer(_text, d)) {
                    _fail(errc::syntax, at, "an <integer> that is no integer");
                    return 0;
                }
            } else if (name == "real") {
                d.kind = plist::kind::real;
                if (!_real(_text, d.d)) {
                    _fail(errc::syntax, at, "a <real> that is no number");
                    return 0;
                }
            } else if (name == "true" || name == "false") {
                d.kind = plist::kind::boolean;
                d.b = name == "true";
            } else if (name == "date") {
                d.kind = plist::kind::date;
                auto ns = plist_date_of(_text);
                if (!ns) {
                    _fail(errc::syntax, at, "a <date> that is no YYYY-MM-DDTHH:MM:SSZ of the years 1678 to 2261");
                    return 0;
                }
                d.ns = *ns;
            } else if (name == "data") {
                d.kind = plist::kind::data;
                std::string t;
                t.reserve(_text.size());
                for (char c : _text) {
                    if (!_space(c)) {
                        t += c;
                    }
                }
                auto b = base64::standard.lenient().decode(std::string_view(t));
                if (!b) {
                    _fail(errc::invalid_character, at, "<data> that is no base64");
                    return 0;
                }
                d.bytes = std::move(*b);
            } else {
                _fail(errc::syntax, at, "an element no property list has: <" + name + ">");
                return 0;
            }
            out = PlistAccess::adopt(std::move(made));
            return 2;
        }

        plist PlistXmlScan::_close() {
            const size_t level = _frames.size() - 1;
            tracked_ptr<PlistData> made = make_tracked<PlistData>();
            PlistData& d = *made;
            if (_frames[_frames.size() - 1].dict) {
                d.kind = plist::kind::dictionary;
                d.members = sgcl::detail::VectorRelease::release(_members_at(level));   // their buffer the data's (DESIGN 1069)
            } else {
                d.kind = plist::kind::array;
                d.elements = sgcl::detail::VectorRelease::release(_elements_at(level));
            }
            _frames.resize(_frames.size() - 1);
            return PlistAccess::adopt(std::move(made));
        }

        bool PlistXmlScan::_skip_past(std::string_view end, const char* what) {
            const char* from = _p;
            std::string_view rest(_p, size_t(_e - _p));
            const size_t k = rest.find(end);
            if (k == std::string_view::npos) {
                return _fail(errc::unexpected_end, from, std::string("an unterminated ") + what);
            }
            _p += k + end.size();
            return true;
        }

        bool PlistXmlScan::_misc() {
            for (;;) {
                while (_p != _e && _space(*_p)) {
                    ++_p;
                }
                if (_starts("<!--")) {
                    _p += 4;
                    if (!_skip_past("-->", "comment")) {
                        return false;
                    }
                } else if (_starts("<?")) {
                    if (!_skip_past("?>", "instruction")) {
                        return false;
                    }
                } else {
                    return true;
                }
            }
        }

        bool PlistXmlScan::_between(const char* where) {
            for (;;) {
                if (!_misc()) {
                    return false;
                }
                if (_p == _e) {
                    return _fail(errc::unexpected_end, _p, std::string("the end inside ") + where);
                }
                if (_starts("<![CDATA[")) {
                    const char* at = _p;
                    _p += 9;
                    const char* from = _p;
                    if (!_skip_past("]]>", "CDATA section")) {
                        return false;
                    }
                    for (const char* c = from; c < _p - 3; ++c) {
                        if (!_space(*c)) {
                            return _fail(errc::syntax, at, std::string("text between the entries of ") + where);
                        }
                    }
                    continue;
                }
                if (*_p != '<') {
                    return _fail(errc::syntax, _p, std::string("text between the entries of ") + where);
                }
                return true;
            }
        }

        bool PlistXmlScan::_doctype() {
            const char* at = _p;
            int depth = 0;
            char quote = 0;
            for (_p += 9; _p != _e; ++_p) {
                const char c = *_p;
                if (quote) {
                    quote = c == quote ? 0 : quote;
                } else if (c == '"' || c == '\'') {
                    quote = c;
                } else if (c == '[') {
                    ++depth;
                } else if (c == ']') {
                    --depth;
                } else if (c == '>' && depth <= 0) {
                    ++_p;
                    return true;
                }
            }
            return _fail(errc::unexpected_end, at, "an unterminated DOCTYPE");
        }

        bool PlistXmlScan::_start_tag(std::string_view& name, bool& empty) {
            const char* at = _p;
            ++_p;
            const char* n = _p;
            while (_p != _e && _name_char(*_p)) {
                ++_p;
            }
            if (_p == n) {
                return _fail(_p == _e ? errc::unexpected_end : errc::syntax, at, "expected an element");
            }
            name = std::string_view(n, size_t(_p - n));
            for (;;) {
                const char* before = _p;
                while (_p != _e && _space(*_p)) {
                    ++_p;
                }
                if (_p == _e) {
                    return _fail(errc::unexpected_end, at, "an unterminated start tag");
                }
                if (*_p == '>') {
                    ++_p;
                    empty = false;
                    return true;
                }
                if (*_p == '/') {
                    if (_e - _p < 2) {
                        return _fail(errc::unexpected_end, at, "an unterminated start tag");
                    }
                    if (_p[1] != '>') {
                        return _fail(errc::syntax, _p, "expected /> to end the tag");
                    }
                    _p += 2;
                    empty = true;
                    return true;
                }
                // an attribute: name = "value"
                const char* a = _p;
                while (_p != _e && _name_char(*_p)) {
                    ++_p;
                }
                if (_p == a || _p == before) {
                    return _fail(errc::syntax, _p, "expected an attribute");
                }
                while (_p != _e && _space(*_p)) {
                    ++_p;
                }
                if (_p == _e || *_p != '=') {
                    return _fail(_p == _e ? errc::unexpected_end : errc::syntax, _p, "expected = after an attribute's name");
                }
                ++_p;
                while (_p != _e && _space(*_p)) {
                    ++_p;
                }
                if (_p == _e || (*_p != '"' && *_p != '\'')) {
                    return _fail(_p == _e ? errc::unexpected_end : errc::syntax, _p, "expected an attribute's quoted value");
                }
                const char q = *_p++;
                while (_p != _e && *_p != q) {
                    if (*_p == '<') {
                        return _fail(errc::syntax, _p, "a < in an attribute's value");
                    }
                    ++_p;
                }
                if (_p == _e) {
                    return _fail(errc::unexpected_end, at, "an unterminated attribute's value");
                }
                ++_p;
            }
        }

        bool PlistXmlScan::_end_tag(std::string_view name) {
            const char* at = _p;
            _p += 2;
            const char* n = _p;
            while (_p != _e && _name_char(*_p)) {
                ++_p;
            }
            if (std::string_view(n, size_t(_p - n)) != name) {
                return _fail(_p == _e ? errc::unexpected_end : errc::syntax, at, "expected </" + std::string(name) + ">");
            }
            while (_p != _e && _space(*_p)) {
                ++_p;
            }
            if (_p == _e) {
                return _fail(errc::unexpected_end, at, "an unterminated end tag");
            }
            if (*_p != '>') {
                return _fail(errc::syntax, _p, "expected > to end the tag");
            }
            ++_p;
            return true;
        }

        bool PlistXmlScan::_content(std::string_view name) {
            _text.clear();
            for (;;) {
                const char* lt = static_cast<const char*>(std::memchr(_p, '<', size_t(_e - _p)));
                if (!lt) {
                    return _fail(errc::unexpected_end, _p, "the end inside <" + std::string(name) + ">");
                }
                if (!_chars(lt)) {
                    return false;
                }
                if (_starts("</")) {
                    return _end_tag(name);
                }
                if (_starts("<!--")) {
                    _p += 4;
                    if (!_skip_past("-->", "comment")) {
                        return false;
                    }
                } else if (_starts("<![CDATA[")) {
                    _p += 9;
                    const char* from = _p;
                    if (!_skip_past("]]>", "CDATA section")) {
                        return false;
                    }
                    _raw(from, _p - 3);
                } else if (_starts("<?")) {
                    if (!_skip_past("?>", "instruction")) {
                        return false;
                    }
                } else {
                    return _fail(errc::syntax, _p, "an element inside <" + std::string(name) + ">");
                }
            }
        }

        bool PlistXmlScan::_chars(const char* end) {
            namespace text_simd = sgcl::detail::text_simd;
            const char* run = _p;
            while (_p != end) {
                // the plain bytes (none under 0x20, no '&') at once
                _p = text_simd::find_if(_p, end,
#if defined(SGCL_TEXT_SIMD)
                                        [](text_simd::Bytes16 v) { return v.below(0x20) | v.eq('&'); },
#else
                                        nullptr,
#endif
                                        [](uint8_t b) { return b < 0x20 || b == '&'; });
                if (_p == end) {
                    break;
                }
                const uint8_t c = uint8_t(*_p);
                _text.append(run, size_t(_p - run));
                if (c == '&') {
                    if (!_reference(end)) {
                        return false;
                    }
                } else if (c == '\r') {
                    _text += '\n';
                    ++_p;
                    if (_p != end && *_p == '\n') {
                        ++_p;
                    }
                } else if (c == '\n' || c == '\t') {
                    _text += char(c);
                    ++_p;
                } else {
                    return _fail(errc::invalid_character, _p, "a control character in the text");
                }
                run = _p;
            }
            _text.append(run, size_t(_p - run));
            return true;
        }

        void PlistXmlScan::_raw(const char* from, const char* to) {
            for (const char* c = from; c < to; ++c) {
                if (*c == '\r') {
                    _text += '\n';
                    if (c + 1 < to && c[1] == '\n') {
                        ++c;
                    }
                } else {
                    _text += *c;
                }
            }
        }

        bool PlistXmlScan::_reference(const char* end) {
            const char* at = _p;
            const char* semi = static_cast<const char*>(std::memchr(_p, ';', size_t(std::min<ptrdiff_t>(end - _p, 12))));
            if (!semi) {
                return _fail(errc::syntax, at, "an unterminated reference");
            }
            const std::string_view r(_p + 1, size_t(semi - _p - 1));
            _p = semi + 1;
            if (r == "lt") {
                _text += '<';
            } else if (r == "gt") {
                _text += '>';
            } else if (r == "amp") {
                _text += '&';
            } else if (r == "quot") {
                _text += '"';
            } else if (r == "apos") {
                _text += '\'';
            } else if (r.size() >= 2 && r[0] == '#') {
                const bool hex = r[1] == 'x';
                const std::string_view digits = r.substr(hex ? 2 : 1);
                uint32_t cp = 0;
                auto res = std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
                if (digits.empty() || res.ec != std::errc() || res.ptr != digits.data() + digits.size() ||
                    !(cp == 0x9 || cp == 0xA || cp == 0xD || (cp >= 0x20 && cp <= 0xD7FF) || (cp >= 0xE000 && cp <= 0xFFFD) || (cp >= 0x10000 && cp <= 0x10FFFF))) {
                    return _fail(errc::syntax, at, "a character reference to no character of XML");
                }
                if (cp < 0x80) {
                    _text += char(cp);
                } else if (cp < 0x800) {
                    _text += char(0xC0 | (cp >> 6));
                    _text += char(0x80 | (cp & 0x3F));
                } else if (cp < 0x10000) {
                    _text += char(0xE0 | (cp >> 12));
                    _text += char(0x80 | ((cp >> 6) & 0x3F));
                    _text += char(0x80 | (cp & 0x3F));
                } else {
                    _text += char(0xF0 | (cp >> 18));
                    _text += char(0x80 | ((cp >> 12) & 0x3F));
                    _text += char(0x80 | ((cp >> 6) & 0x3F));
                    _text += char(0x80 | (cp & 0x3F));
                }
            } else {
                return _fail(errc::syntax, at, "a reference to an entity XML has not declared");
            }
            return true;
        }

        bool PlistXmlScan::_has_key(const vector<plist::member>& members, const string& key, PlistKeySet& seen) {
            if (members.size() < 16) {
                for (const auto& m : members) {
                    if (m.key == key) {
                        return true;
                    }
                }
                return false;
            }
            if (seen.empty()) {
                for (const auto& m : members) {
                    seen.insert(m.key.as_string_view());
                }
            }
            return seen.count(key.as_string_view()) != 0;
        }

        bool PlistXmlScan::_fail(errc code, const char* at, const std::string& words) {
            if (!failure) {
                failure = error(code, uint64_t(at - _b), string(words));
            }
            return false;
        }

        bool PlistXmlScan::_integer(std::string_view t, PlistData& d) {
            while (!t.empty() && _space(t.back())) {
                t.remove_suffix(1);
            }
            while (!t.empty() && _space(t.front())) {
                t.remove_prefix(1);
            }
            return plist_integer(t, d);
        }

        bool plist_integer(std::string_view t, PlistData& d) noexcept {
            if (t.empty()) {
                return false;
            }
            const bool negative = t[0] == '-';
            std::string_view digits(t);
            if (negative || t[0] == '+') {
                digits.remove_prefix(1);
            }
            int base = 10;
            if (digits.size() > 2 && digits[0] == '0' && (digits[1] == 'x' || digits[1] == 'X')) {
                digits.remove_prefix(2);
                base = 16;
            }
            uint64_t v = 0;
            auto r = std::from_chars(digits.data(), digits.data() + digits.size(), v, base);
            if (digits.empty() || r.ec != std::errc() || r.ptr != digits.data() + digits.size()) {
                return false;
            }
            if (negative) {
                if (v > uint64_t(INT64_MAX) + 1) {
                    return false;
                }
                d.i = v == uint64_t(INT64_MAX) + 1 ? INT64_MIN : -int64_t(v);
            } else if (v > uint64_t(INT64_MAX)) {
                d.big = true;
                d.u = v;
            } else {
                d.i = int64_t(v);
            }
            return true;
        }

        bool PlistXmlScan::_real(std::string_view t, double& out) {
            while (!t.empty() && _space(t.back())) {
                t.remove_suffix(1);
            }
            return plist_real(t, out);
        }

        bool plist_real(std::string_view t, double& out) noexcept {
            if (t == "nan" || t == "NaN") {
                out = std::numeric_limits<double>::quiet_NaN();
                return true;
            }
            if (t == "inf" || t == "+inf" || t == "infinity") {
                out = std::numeric_limits<double>::infinity();
                return true;
            }
            if (t == "-inf" || t == "-infinity") {
                out = -std::numeric_limits<double>::infinity();
                return true;
            }
            const char* b = t.data() + (t.size() && t[0] == '+');
            auto r = std::from_chars(b, t.data() + t.size(), out);
            return !t.empty() && r.ec == std::errc() && r.ptr == t.data() + t.size();
        }

        void PlistBinaryReader::_reach_deep(size_t index, bool dict) {
            // the first time past the inline levels: room for as many
            // levels as the depth limit allows and the objects hold (a
            // level is a container of its own: none holds itself), so
            // that a deep document moves no slot and no frame again
            const size_t room = std::min<size_t>(513 - PlistInlineLevels, size_t(_count));
            if (index == 0 && _frames.capacity() < PlistInlineLevels + room) {
                _frames.reserve(PlistInlineLevels + room);
            }
            if (dict) {
                if (_members_deep.empty()) {
                    _members_deep.reserve(room);
                }
                while (_members_deep.size() <= index) {
                    _members_deep.emplace_back();
                }
            } else {
                if (_elements_deep.empty()) {
                    _elements_deep.reserve(room);
                }
                while (_elements_deep.size() <= index) {
                    _elements_deep.emplace_back();
                }
            }
        }

        bool PlistBinaryReader::read(plist& out) {
            if (_n < 8 + 32 || std::memcmp(_p, "bplist00", 8) != 0) {
                return _fail(errc::syntax, 0, "no bplist00 header and trailer");
            }
            const uint8_t* t = _p + _n - 32;
            _offset_size = t[6];
            _ref_size = t[7];
            _count = _be(t + 8, 8);
            const uint64_t top = _be(t + 16, 8);
            _table = _be(t + 24, 8);
            if (_offset_size < 1 || _offset_size > 8 || _ref_size < 1 || _ref_size > 8) {
                return _fail(errc::syntax, _n - 32, "a trailer of sizes past 8 bytes");
            }
            if (_count == 0 || top >= _count || _table < 8 || _table > _n - 32 || _count > (_n - 32 - _table) / _offset_size) {
                return _fail(errc::syntax, _n - 32, "a trailer whose offset table does not lie in the bytes");
            }
            _open.assign(size_t(_count), false);
            _weight.assign(size_t(_count), 0);
            _height.assign(size_t(_count), 0);
            _made.reserve(size_t(_count));
            for (uint64_t i = 0; i < _count; ++i) {
                _made.push_back(PlistAccess::none());
            }
            // the values the whole tree holds, a shared object counted
            // at each place it is reached: at most PlistExpansion a byte
            // (a tree without shared containers holds fewer values
            // than the bytes of its references)
            _budget = uint64_t(_n) * PlistExpansion + PlistExpansionSlack;
            return _object(top, out, 0);
        }

        bool PlistBinaryReader::_fail(errc code, uint64_t at, const std::string& words) {
            if (!failure) {
                failure = error(code, at, string(words));
            }
            return false;
        }

        uint64_t PlistBinaryReader::_be(const uint8_t* p, size_t k) const noexcept {
            uint64_t v = 0;
            for (size_t i = 0; i < k; ++i) {
                v = v << 8 | p[i];
            }
            return v;
        }

        bool PlistBinaryReader::_length(uint64_t& at, uint8_t low, uint64_t& n) {
            if (low != 0xF) {
                n = low;
                return true;
            }
            if (at >= _table) {
                return _fail(errc::unexpected_end, at, "a length past the objects");
            }
            const uint8_t m = _p[at];
            if ((m >> 4) != 1 || (m & 0xF) > 3) {
                return _fail(errc::syntax, at, "a length that is no integer");
            }
            const size_t k = size_t(1) << (m & 0xF);
            if (at + 1 + k > _table) {
                return _fail(errc::unexpected_end, at, "a length past the objects");
            }
            n = _be(_p + at + 1, k);
            at += 1 + k;
            return true;
        }

        int PlistBinaryReader::_start(uint64_t ref, plist& out, uint32_t depth) {
            if (ref >= _count) {
                _fail(errc::syntax, 0, "a reference to no object");
                return 0;
            }
            if (depth > 512) {
                _fail(errc::depth_limit, 0, "nesting deeper than 512");
                return 0;
            }
            // an object referred to again (a key, a string, a number
            // written once; a container plistlib wrote once for an
            // object it holds twice): the value read the first time,
            // shared as the values are immutable. Read once, an object
            // costs its bytes once: a few hundred bytes of arrays
            // each holding the next twice were 2^n readings. Its
            // height, kept when it was read, holds the nesting below
            // this place to 512 as a fresh reading would: a chain of
            // 500 reached again from the bottom of another was 1000
            if (!PlistAccess::is_none(_made[size_t(ref)])) {
                if (depth + _height[size_t(ref)] > 513) {
                    _fail(errc::depth_limit, 0, "nesting deeper than 512");
                    return 0;
                }
                out = _made[size_t(ref)];
                return 2;
            }
            uint64_t at = _be(_p + _table + ref * _offset_size, _offset_size);
            if (at < 8 || at >= _table) {
                _fail(errc::syntax, _table + ref * _offset_size, "an object's offset out of the objects");
                return 0;
            }
            const uint64_t start = at;
            const uint8_t m = _p[at++];
            const uint8_t hi = m >> 4, lo = m & 0xF;
            if (hi == 0xA || hi == 0xD) {
                uint64_t n = 0;
                if (!_length(at, lo, n)) {
                    return 0;
                }
                const uint64_t refs = hi == 0xD ? n * 2 : n;
                if (n > _table || refs > (_table - at) / _ref_size) {
                    _fail(errc::unexpected_end, start, "a container's references past the objects");
                    return 0;
                }
                if (_open[size_t(ref)]) {
                    _fail(errc::syntax, start, "a container that holds itself");
                    return 0;
                }
                _open[size_t(ref)] = true;
                // read by frames (DESIGN 1456): its children in the
                // slots of its level, which are kept for the next
                // container of the level
                const size_t level = _frames.size();
                _frames.push_back(Open{ref, start, at, n, 0, 1, 0, depth, 1, hi == 0xD, false});
                _reach(level, hi == 0xD);
                if (hi == 0xA) {
                    _elements_at(level).clear();
                    _elements_at(level).reserve(size_t(n));
                } else {
                    _members_at(level).clear();
                    _members_at(level).reserve(size_t(n));
                }
                return 1;
            }
            tracked_ptr<PlistData> made = make_tracked<PlistData>();   // filled in place
            PlistData& d = *made;
            switch (hi) {
                case 0x0:
                    if (m == 0x08 || m == 0x09) {
                        d.kind = plist::kind::boolean;
                        d.b = m == 0x09;
                        break;
                    }
                    _fail(errc::syntax, start, "a null or a fill, which no value is");
                    return 0;
                case 0x1: {
                    if (lo > 4) {
                        _fail(errc::syntax, start, "an integer of more than 16 bytes");
                        return 0;
                    }
                    const size_t k = size_t(1) << lo;
                    if (at + k > _table) {
                        _fail(errc::unexpected_end, start, "an integer past the objects");
                        return 0;
                    }
                    d.kind = plist::kind::integer;
                    if (k == 16) {
                        // 16 bytes: an unsigned 64-bit value in the low half
                        if (_be(_p + at, 8) != 0) {
                            _fail(errc::out_of_range, start, "an integer past 64 bits");
                            return 0;
                        }
                        const uint64_t v = _be(_p + at + 8, 8);
                        if (v > uint64_t(INT64_MAX)) {
                            d.big = true;
                            d.u = v;
                        } else {
                            d.i = int64_t(v);
                        }
                    } else {
                        const uint64_t v = _be(_p + at, k);
                        d.i = k == 8 ? int64_t(v) : int64_t(v);   // 1, 2 and 4 bytes are unsigned; 8 signed
                    }
                    break;
                }
                case 0x2: {
                    if (lo != 2 && lo != 3) {
                        _fail(errc::syntax, start, "a real of other than 4 or 8 bytes");
                        return 0;
                    }
                    const size_t k = size_t(1) << lo;
                    if (at + k > _table) {
                        _fail(errc::unexpected_end, start, "a real past the objects");
                        return 0;
                    }
                    d.kind = plist::kind::real;
                    if (k == 4) {
                        const uint32_t b = uint32_t(_be(_p + at, 4));
                        float f;
                        std::memcpy(&f, &b, 4);
                        d.d = f;
                    } else {
                        const uint64_t b = _be(_p + at, 8);
                        std::memcpy(&d.d, &b, 8);
                    }
                    break;
                }
                case 0x3: {
                    if (m != 0x33 || at + 8 > _table) {
                        _fail(errc::syntax, start, "a date that is no 8-byte real");
                        return 0;
                    }
                    const uint64_t b = _be(_p + at, 8);
                    double s;
                    std::memcpy(&s, &b, 8);
                    if (!std::isfinite(s) || std::fabs(s + double(PlistEpoch)) > double(PlistMaxSeconds)) {
                        _fail(errc::out_of_range, start, "a date out of range");
                        return 0;
                    }
                    d.kind = plist::kind::date;
                    d.ns = (plist_date_micros(s) + PlistEpoch * 1000000) * 1000;   // microseconds counted from 2001 first, then moved
                    break;
                }
                case 0x4:
                case 0x5:
                case 0x6: {
                    uint64_t n = 0;
                    if (!_length(at, lo, n)) {
                        return 0;
                    }
                    const uint64_t bytes = hi == 0x6 ? n * 2 : n;
                    if (n > _table || bytes > _table - at) {
                        _fail(errc::unexpected_end, start, "a value past the objects");
                        return 0;
                    }
                    if (hi == 0x4) {
                        d.kind = plist::kind::data;
                        VectorOverwrite::resize(d.bytes, size_t(bytes));
                        copy_bytes(d.bytes.data(), _p + at, size_t(bytes));
                    } else if (hi == 0x5) {
                        d.kind = plist::kind::string;
                        for (uint64_t i = 0; i < n; ++i) {
                            if (_p[at + i] >= 0x80) {
                                _fail(errc::invalid_utf8, start, "an ASCII string with a byte past ASCII");
                                return 0;
                            }
                        }
                        d.s = string(std::string_view(reinterpret_cast<const char*>(_p + at), size_t(n)));
                    } else {
                        d.kind = plist::kind::string;
                        std::string s;
                        for (uint64_t i = 0; i < n; ++i) {
                            uint32_t u = uint32_t(_p[at + 2 * i] << 8 | _p[at + 2 * i + 1]);
                            if (u >= 0xD800 && u <= 0xDBFF && i + 1 < n) {
                                const uint32_t lo2 = uint32_t(_p[at + 2 * i + 2] << 8 | _p[at + 2 * i + 3]);
                                if (lo2 >= 0xDC00 && lo2 <= 0xDFFF) {
                                    u = 0x10000 + ((u - 0xD800) << 10) + (lo2 - 0xDC00);
                                    ++i;
                                }
                            }
                            if (u >= 0xD800 && u <= 0xDFFF) {
                                _fail(errc::invalid_utf8, start, "a UTF-16 string with a lone surrogate");
                                return 0;
                            }
                            _utf8(s, u);
                        }
                        d.s = string(s);
                    }
                    break;
                }
                case 0x8: {
                    const size_t k = size_t(lo) + 1;
                    if (k > 8 || at + k > _table) {
                        _fail(errc::syntax, start, "a UID of more than 8 bytes");
                        return 0;
                    }
                    d.kind = plist::kind::uid;
                    d.u = _be(_p + at, k);
                    break;
                }
                default:
                    _fail(errc::syntax, start, "a marker no property list has");
                    return 0;
            }
            _weight[size_t(ref)] = 1;
            _height[size_t(ref)] = 1;
            out = PlistAccess::adopt(std::move(made));
            _made[size_t(ref)] = out;
            return 2;
        }

        bool PlistBinaryReader::_object(uint64_t ref, plist& out, uint32_t depth) {
            const size_t floor = _frames.size();
            // a dictionary's keys past 16 by level, made only for a level
            // that reaches them (unused: the set of the levels under 16)
            std::vector<PlistKeySet> seen_at;
            PlistKeySet unused;
            plist v = PlistAccess::none();
            // the value just read: v, or an object read before held where
            // it lies in _made (a key written once), not copied (the
            // reader keeps _made, which no step below resizes)
            const plist* held = &v;
            uint64_t v_ref = ref;
            int step = _start(ref, v, depth);
            if (step == 0) {
                return false;
            }
            while (_frames.size() > floor) {
                const size_t level = _frames.size() - 1;
                if (step == 1) {
                    if (level < seen_at.size()) {
                        seen_at[level].clear();
                    }
                } else {
                    PlistKeySet* seen = &unused;
                    if (_frames[_frames.size() - 1].dict && _members_at(level).size() >= 16) {
                        if (seen_at.size() <= level) {
                            seen_at.resize(level + 1);
                        }
                        seen = &seen_at[level];
                    }
                    if (!_held(*held, v_ref, *seen)) {
                        return false;
                    }
                    held = &v;
                }
                Open& f = _frames[_frames.size() - 1];
                if (f.next == f.n) {
                    v_ref = f.ref;
                    v = _close();
                    step = 2;
                    continue;
                }
                const uint64_t i = f.dict && f.on_value ? f.n + f.next : f.next;
                v_ref = _be(_p + f.at + i * _ref_size, _ref_size);
                const uint32_t child_depth = f.depth + 1;
                if (v_ref < _count && child_depth <= 512 && !PlistAccess::is_none(_made[size_t(v_ref)]) &&
                    child_depth + _height[size_t(v_ref)] <= 513) {
                    // read before and within the depth: what _start would
                    // give, without its copy (each other case goes there,
                    // which refuses it as before)
                    held = &_made[size_t(v_ref)];
                    step = 2;
                    continue;
                }
                v = PlistAccess::none();
                step = _start(v_ref, v, child_depth);   // f is not read after a push
                if (step == 0) {
                    return false;
                }
            }
            out = std::move(v);
            return true;
        }

        bool PlistBinaryReader::_held(const plist& child, uint64_t child_ref, PlistKeySet& seen) {
            const size_t level = _frames.size() - 1;
            Open& f = _frames[_frames.size() - 1];
            f.height = std::max(f.height, uint16_t(_height[size_t(child_ref)] + 1));
            f.weight += _weight[size_t(child_ref)];   // each at most _budget + 1: no overflow
            if (f.weight > _budget) {
                return _fail(errc::limit_exceeded, f.start, "shared containers that hold more values than " + std::to_string(PlistExpansion) +
                                                              " a byte of the input");
            }
            if (!f.dict) {
                _elements_at(level).push_back(child);
                ++f.next;
                return true;
            }
            vector<plist::member>& members = _members_at(level);
            if (f.on_value) {
                members.emplace_back(PlistAccess::data(_made[size_t(f.key)]).s, child);   // made in place: one store of each word
                f.on_value = false;
                ++f.next;
                return true;
            }
            const PlistData& kd = PlistAccess::data(child);
            if (kd.kind != plist::kind::string) {
                return _fail(errc::syntax, f.start, "a dictionary's key that is no string");
            }
            bool twice = false;
            if (members.size() < 16) {
                for (const auto& mm : members) {
                    twice |= mm.key == kd.s;
                }
            } else {
                if (seen.empty()) {   // past 16 keys
                    for (const auto& mm : members) {
                        seen.insert(mm.key.as_string_view());
                    }
                }
                twice = !seen.insert(kd.s.as_string_view()).second;
            }
            if (twice) {
                return _fail(errc::duplicate_key, f.start, "the key \"" + std::string(kd.s.as_string_view()) + "\" given twice");
            }
            f.key = child_ref;   // the member made once its value is read
            f.on_value = true;
            return true;
        }

        plist PlistBinaryReader::_close() {
            const size_t level = _frames.size() - 1;
            const Open f = _frames[_frames.size() - 1];
            _frames.resize(_frames.size() - 1);
            tracked_ptr<PlistData> made = make_tracked<PlistData>();
            PlistData& d = *made;
            if (f.dict) {
                d.kind = plist::kind::dictionary;
                d.members = sgcl::detail::VectorRelease::release(_members_at(level));   // their buffer the data's (DESIGN 1069)
            } else {
                d.kind = plist::kind::array;
                d.elements = sgcl::detail::VectorRelease::release(_elements_at(level));
            }
            _open[size_t(f.ref)] = false;
            _weight[size_t(f.ref)] = f.weight;
            _height[size_t(f.ref)] = f.height;
            plist out = PlistAccess::adopt(std::move(made));
            _made[size_t(f.ref)] = out;
            return out;
        }

        void PlistBinaryReader::_utf8(std::string& out, uint32_t u) {
            if (u < 0x80) {
                out += char(u);
            } else if (u < 0x800) {
                out += char(0xC0 | (u >> 6));
                out += char(0x80 | (u & 0x3F));
            } else if (u < 0x10000) {
                out += char(0xE0 | (u >> 12));
                out += char(0x80 | ((u >> 6) & 0x3F));
                out += char(0x80 | (u & 0x3F));
            } else {
                out += char(0xF0 | (u >> 18));
                out += char(0x80 | ((u >> 12) & 0x3F));
                out += char(0x80 | ((u >> 6) & 0x3F));
                out += char(0x80 | (u & 0x3F));
            }
        }

        auto PlistBinaryWriter::write(const plist& top) -> std::string {
            _share = true;
            std::string out = _write(top);
            // shared containers that hold more values, counted at each
            // place, than the reader takes from these bytes: written
            // again with copies, which read back (the tree's values are
            // at most the copies' bytes), while the copies stay small
            const uint64_t tree = _weights[_top];
            if (tree > uint64_t(out.size()) * PlistExpansion + PlistExpansionSlack && tree <= PlistCopyLimit) {
                _share = false;
                out = _write(top);
            }
            return out;
        }

        auto PlistBinaryWriter::_write(const plist& top) -> std::string {
            _objects.clear();
            _weights.clear();
            _unique.clear();
            _containers.clear();
            _top = _flatten(top);
            const size_t count = _objects.size();
            _ref = count < 256 ? 1 : count < 65536 ? 2 : 4;
            std::string out = "bplist00";
            std::vector<uint64_t> offsets(count);
            for (size_t i = 0; i < count; ++i) {
                offsets[i] = out.size();
                _object(out, i);
            }
            const uint64_t table = out.size();
            const uint64_t last = offsets.empty() ? 0 : offsets.back();
            const size_t osize = last < 256 ? 1 : last < 65536 ? 2 : last < (uint64_t(1) << 32) ? 4 : 8;
            for (uint64_t o : offsets) {
                _be(out, o, osize);
            }
            out.append(6, '\0');
            out += char(osize);
            out += char(_ref);
            _be(out, count, 8);
            _be(out, 0, 8);
            _be(out, table, 8);
            return out;
        }

        void PlistBinaryWriter::_be(std::string& out, uint64_t v, size_t k) {
            for (size_t i = k; i-- > 0;) {
                out += char(v >> (8 * i));
            }
        }

        size_t PlistBinaryWriter::_flatten(const plist& top) {
            struct Open {
                const PlistData* d;
                size_t index;
                size_t next;                // the element or member's value taken next
                uint64_t weight;            // the values it holds, itself among them
                std::vector<size_t> refs;   // an array's elements; a dict's keys, then values
            };
            std::vector<Open> stack;
            // the values it holds, itself among them and a shared one at
            // each place, as the reader counts them (saturated: a chain
            // of arrays each holding the next twice is 2^n)
            auto held = [&](Open& o, size_t child) {
                o.refs.push_back(child);
                o.weight = std::min(o.weight + _weights[child], PlistCopyLimit + 1);
            };
            // a value's object when it is one already (a scalar, a
            // container written before); else its container entered
            auto enter = [&](const plist& p, size_t& index) -> bool {
                const PlistData& d = PlistAccess::data(p);
                if (d.kind != plist::kind::array && d.kind != plist::kind::dictionary) {
                    // a scalar equal to one written before is that object
                    // (plistlib and CoreFoundation write each once)
                    std::string id = _identity(d);
                    auto [it, fresh] = _unique.try_emplace(std::move(id), _objects.size());
                    if (fresh) {
                        _objects.push_back(Object{&d, {}, {}, false});
                        _weights.push_back(1);
                    }
                    index = it->second;
                    return true;
                }
                // a container held in several places (a value shared, a
                // property list read with shared containers): one object,
                // as plistlib writes it, not a copy at each place
                if (_share) {
                    auto [seen, first] = _containers.try_emplace(&d, _objects.size());
                    if (!first) {
                        index = seen->second;
                        return true;
                    }
                }
                Open o{&d, _objects.size(), 0, 1, {}};
                _objects.push_back(Object{&d, {}, {}, false});
                _weights.push_back(1);
                if (d.kind == plist::kind::dictionary) {
                    for (const auto& m : d.members) {
                        std::string id = "s";
                        id += m.key.as_string_view();
                        auto [it, fresh] = _unique.try_emplace(std::move(id), _objects.size());
                        if (fresh) {
                            _objects.push_back(Object{nullptr, {}, std::string(m.key.as_string_view()), true});
                            _weights.push_back(1);
                        }
                        held(o, it->second);
                    }
                }
                stack.push_back(std::move(o));
                return false;
            };
            size_t index = 0;
            if (enter(top, index)) {
                return index;
            }
            for (;;) {
                Open& o = stack.back();
                const PlistData& d = *o.d;
                const bool dict = d.kind == plist::kind::dictionary;
                const size_t count = dict ? d.members.size() : d.elements.size();
                if (o.next < count) {
                    const plist& child = dict ? d.members[o.next].value : d.elements[o.next];
                    ++o.next;
                    if (enter(child, index)) {   // o may have moved only when this is false
                        held(stack.back(), index);
                    }
                    continue;
                }
                _objects[o.index].refs = std::move(o.refs);
                _weights[o.index] = o.weight;
                index = o.index;
                stack.pop_back();
                if (stack.empty()) {
                    return index;
                }
                held(stack.back(), index);
            }
        }

        auto PlistBinaryWriter::_identity(const PlistData& d) -> std::string {
            std::string id;
            auto word = [&](uint64_t v) {
                for (int k = 0; k < 8; ++k) {
                    id += char(v >> (8 * k));
                }
            };
            switch (d.kind) {
                case plist::kind::string:
                    id = "s";
                    id += d.s.as_string_view();
                    break;
                case plist::kind::integer:
                    id = d.big ? "I" : "i";
                    word(d.big ? d.u : uint64_t(d.i));
                    break;
                case plist::kind::real:
                    id = "r";
                    word(std::bit_cast<uint64_t>(d.d));
                    break;
                case plist::kind::boolean:
                    id = d.b ? "T" : "F";
                    break;
                case plist::kind::date:
                    id = "d";
                    word(uint64_t(d.ns));
                    break;
                case plist::kind::data:
                    id = "D";
                    id.append(reinterpret_cast<const char*>(d.bytes.data()), d.bytes.size());
                    break;
                case plist::kind::uid:
                    id = "u";
                    word(d.u);
                    break;
                default:
                    break;
            }
            return id;
        }

        void PlistBinaryWriter::_marker(std::string& out, uint8_t hi, uint64_t n) {
            if (n < 15) {
                out += char(hi << 4 | uint8_t(n));
                return;
            }
            out += char(hi << 4 | 0xF);
            _int(out, n);
        }

        void PlistBinaryWriter::_int(std::string& out, uint64_t v) {
            if (v <= 0xFF) {
                out += char(0x10);
                _be(out, v, 1);
            } else if (v <= 0xFFFF) {
                out += char(0x11);
                _be(out, v, 2);
            } else if (v <= 0xFFFFFFFFu) {
                out += char(0x12);
                _be(out, v, 4);
            } else {
                out += char(0x13);
                _be(out, v, 8);
            }
        }

        void PlistBinaryWriter::_string(std::string& out, std::string_view s) {
            bool ascii = true;
            for (char c : s) {
                ascii &= uint8_t(c) < 0x80;
            }
            if (ascii) {
                _marker(out, 0x5, s.size());
                out.append(s);
                return;
            }
            // UTF-16BE, surrogate pairs past the BMP
            std::string u;
            size_t units = 0;
            for (size_t i = 0; i < s.size();) {
                const uint8_t b = uint8_t(s[i]);
                uint32_t c;
                size_t k = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
                c = k == 1 ? b : k == 2 ? b & 0x1F : k == 3 ? b & 0x0F : b & 0x07;
                for (size_t j = 1; j < k && i + j < s.size(); ++j) {
                    c = c << 6 | (uint8_t(s[i + j]) & 0x3F);
                }
                i += k;
                if (c >= 0x10000) {
                    c -= 0x10000;
                    const uint32_t hi = 0xD800 + (c >> 10), lo = 0xDC00 + (c & 0x3FF);
                    u += char(hi >> 8);
                    u += char(hi);
                    u += char(lo >> 8);
                    u += char(lo);
                    units += 2;
                } else {
                    u += char(c >> 8);
                    u += char(c);
                    ++units;
                }
            }
            _marker(out, 0x6, units);
            out += u;
        }

        void PlistBinaryWriter::_object(std::string& out, size_t i) {
            const Object& o = _objects[i];
            if (o.is_key) {
                _string(out, o.key);
                return;
            }
            const PlistData& d = *o.data;
            switch (d.kind) {
                case plist::kind::boolean:
                    out += char(d.b ? 0x09 : 0x08);
                    return;
                case plist::kind::integer:
                    if (d.big) {
                        out += char(0x14);
                        _be(out, 0, 8);
                        _be(out, d.u, 8);
                    } else if (d.i < 0) {
                        out += char(0x13);
                        _be(out, uint64_t(d.i), 8);
                    } else {
                        _int(out, uint64_t(d.i));
                    }
                    return;
                case plist::kind::real: {
                    out += char(0x23);
                    uint64_t b;
                    std::memcpy(&b, &d.d, 8);
                    _be(out, b, 8);
                    return;
                }
                case plist::kind::date: {
                    out += char(0x33);
                    const int64_t us = d.ns >= 0 ? (d.ns + 500) / 1000 : -((-d.ns + 500) / 1000);   // the nearest microsecond
                    const double s = double(us - PlistEpoch * 1000000) / 1e6;   // since 2001 exactly, then one division
                    uint64_t b;
                    std::memcpy(&b, &s, 8);
                    _be(out, b, 8);
                    return;
                }
                case plist::kind::data:
                    _marker(out, 0x4, d.bytes.size());
                    out.append(reinterpret_cast<const char*>(d.bytes.data()), d.bytes.size());
                    return;
                case plist::kind::string:
                    _string(out, d.s.as_string_view());
                    return;
                case plist::kind::uid: {
                    const size_t k = d.u <= 0xFF ? 1 : d.u <= 0xFFFF ? 2 : d.u <= 0xFFFFFFFFu ? 4 : 8;
                    out += char(0x80 | (k - 1));
                    _be(out, d.u, k);
                    return;
                }
                case plist::kind::array:
                    _marker(out, 0xA, o.refs.size());
                    for (size_t r : o.refs) {
                        _be(out, r, _ref);
                    }
                    return;
                case plist::kind::dictionary:
                    _marker(out, 0xD, o.refs.size() / 2);
                    for (size_t r : o.refs) {
                        _be(out, r, _ref);
                    }
                    return;
            }
        }
    }

    plist::plist() noexcept
    : _data(make_tracked<detail::PlistData>()) {
    }

    plist::plist(Boolean b) noexcept
    : plist(detail::PlistAccess::make([&] { detail::PlistData d; d.kind = kind::boolean; d.b = b.value; return d; }())) {
    }

    plist::plist(int64_t v) noexcept
    : plist(detail::PlistAccess::make([&] { detail::PlistData d; d.kind = kind::integer; d.i = v; return d; }())) {
    }

    plist::plist(uint64_t v) noexcept
    : plist(detail::PlistAccess::make([&] {
          detail::PlistData d;
          d.kind = kind::integer;
          if (v > uint64_t(INT64_MAX)) {
              d.big = true;
              d.u = v;
          } else {
              d.i = int64_t(v);
          }
          return d;
      }())) {
    }

    plist::plist(double v) noexcept
    : plist(detail::PlistAccess::make([&] { detail::PlistData d; d.kind = kind::real; d.d = v; return d; }())) {
    }

    plist::plist(const string& s) noexcept
    : plist(detail::PlistAccess::make([&] { detail::PlistData d; d.kind = kind::string; d.s = s; return d; }())) {
    }

    plist::plist(const time::datetime& t) noexcept
    : plist(detail::PlistAccess::make([&] { detail::PlistData d; d.kind = kind::date; d.ns = t.unix_nano(); return d; }())) {
    }

    plist plist::data(span<const byte> bytes) noexcept {
        detail::PlistData d;
        d.kind = kind::data;
        d.bytes = vector<byte>(bytes.begin(), bytes.end());
        return detail::PlistAccess::make(std::move(d));
    }

    plist plist::uid(uint64_t v) noexcept {
        detail::PlistData d;
        d.kind = kind::uid;
        d.u = v;
        return detail::PlistAccess::make(std::move(d));
    }

    plist plist::array(const vector<plist>& elements) noexcept {
        detail::PlistData d;
        d.kind = kind::array;
        vector<plist> copy(elements);
        d.elements = sgcl::detail::VectorRelease::release(copy);
        return detail::PlistAccess::make(std::move(d));
    }

    plist plist::dictionary(const vector<member>& members) noexcept {
        // a key given twice: the last value in the first place
        detail::PlistData d;
        d.kind = kind::dictionary;
        vector<member> kept;
        for (const auto& m : members) {
            bool set = false;
            for (auto& x : kept) {
                if (x.key == m.key) {
                    x.value = m.value;
                    set = true;
                }
            }
            if (!set) {
                kept.push_back(m);
            }
        }
        d.members = sgcl::detail::VectorRelease::release(kept);
        return detail::PlistAccess::make(std::move(d));
    }

    expected<plist, plist::error> plist::parse(span<const byte> bytes) noexcept {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(bytes.data());
        if (bytes.size() >= 8 && std::memcmp(p, "bplist00", 8) == 0) {
            detail::PlistBinaryReader r(p, bytes.size());
            plist out;
            if (!r.read(out)) {
                return unexpected<error>(std::move(*r.failure));
            }
            return out;
        }
        detail::PlistXmlScan r(reinterpret_cast<const char*>(p), bytes.size());
        plist out;
        if (!r.document(out)) {
            return unexpected<error>(std::move(*r.failure));
        }
        return out;
    }

    expected<plist, plist::error> plist::parse(string_view text) noexcept {
        return parse(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    }

    expected<plist, plist::error> plist::load(string_view path) {
        auto bytes = io::read_file(path);
        if (!bytes) {
            return unexpected<error>(detail::file_error(bytes.error()));
        }
        return parse(*bytes);
    }

    expected<void, plist::error> plist::save(string_view path, format f) const {
        if (f == format::binary) {
            const auto b = to_binary();
            if (auto w = io::write_file(path, slice<const byte>(b)); !w) {
                return unexpected<error>(detail::file_error(w.error()));
            }
            return {};
        }
        std::string xml;
        if (!detail::plist_xml_document(*this, xml)) {
            error e(errc::unsupported_value, 0, string("a string with a control character or no UTF-8, which XML cannot hold (the binary form holds a control character)"));
            return unexpected<error>(std::move(detail::ErrorAccess::without_place(e)));
        }
        return detail::save_document(path, string(xml));
    }

    plist::kind plist::type() const noexcept {
        return _data->kind;
    }

    encoding::value_kind plist::value_kind() const noexcept {
        switch (_data->kind) {
            case kind::dictionary: return encoding::value_kind::map;
            case kind::array: return encoding::value_kind::array;
            case kind::string: return encoding::value_kind::string;
            case kind::integer:
            case kind::real: return encoding::value_kind::number;
            case kind::boolean: return encoding::value_kind::boolean;
            case kind::data: return encoding::value_kind::bytes;
            case kind::date:
            case kind::uid: return encoding::value_kind::other;
        }
        return encoding::value_kind::other;
    }

    detail::DocumentNumber plist::_number() const noexcept {
        switch (_data->kind) {
            case kind::boolean: return detail::DocumentNumber::of_bool(_data->b);
            case kind::integer: return _data->big ? detail::DocumentNumber::of_uint(_data->u) : detail::DocumentNumber::of_int(_data->i);
            case kind::real: return detail::DocumentNumber::of_double(_data->d);
            default: return {};
        }
    }

    detail::DocumentNumber plist::_read_number(std::string_view text) noexcept {
        detail::PlistData d;
        if (detail::plist_integer(text, d)) {
            return d.big ? detail::DocumentNumber::of_uint(d.u) : detail::DocumentNumber::of_int(d.i);
        }
        double v;
        if (!detail::plist_real(text, v)) {
            return {};
        }
        if (!std::isfinite(v)) {
            return detail::DocumentNumber::of_double(v);   // nan, inf
        }
        // a sign and decimal digits plist_integer refused: an integer past
        // 64 bits; a real's decimal the integer it is, else its double
        // rounded (DESIGN 720)
        // the sign is the value's: plist_real reads a '+' and then a '-'
        // ("+-5" is -5, as the reader has it), so not the text's first
        std::string_view digits = text;
        const bool negative = std::signbit(v);
        if (!digits.empty() && (digits[0] == '-' || digits[0] == '+')) {
            digits.remove_prefix(1);
        }
        if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string_view::npos) {
            return detail::DocumentNumber::of_wide_integer(v);
        }
        return detail::decimal_document_number(negative, digits, v);
    }

    bool plist::_string_equals(const string& b) const noexcept {
        return _data->kind == kind::string && _data->s == b;
    }

    string plist::as_string() const {
        const detail::PlistData& d = *_data;
        switch (d.kind) {
            case kind::string: return d.s;
            case kind::integer: return string(d.big ? std::to_string(d.u) : std::to_string(d.i));
            case kind::real: return string(detail::plist_real_text(d.d));
            case kind::boolean: return string(d.b ? "true" : "false");
            case kind::date: return string(detail::plist_date_text(d.ns));
            case kind::data: return base64::standard.encode(slice<const byte>(d.bytes));
            case kind::uid: return string(std::to_string(d.u));
            case kind::dictionary:
            case kind::array: return string(to_xml());
        }
        return string();
    }

    optional<time::datetime> plist::as_date() const noexcept {
        if (_data->kind != kind::date) {
            return nullopt;
        }
        return time::datetime::from_unix_nano(_data->ns, time::zone::utc());
    }

    optional<slice<const byte>> plist::as_data() const noexcept {
        if (_data->kind != kind::data) {
            return nullopt;
        }
        return slice<const byte>(_data->bytes);
    }

    optional<uint64_t> plist::as_uid() const noexcept {
        return _data->kind == kind::uid ? optional<uint64_t>(_data->u) : nullopt;
    }

    plist plist::operator[](string_view key) const noexcept {
        if (_data->kind == kind::dictionary) {
            for (const auto& m : _data->members) {
                if (m.key == key) {
                    return m.value;
                }
            }
        }
        return plist();
    }

    plist plist::operator[](size_t index) const noexcept {
        if (_data->kind == kind::array && index < _data->elements.size()) {
            return _data->elements[index];
        }
        return plist();
    }

    bool plist::contains(string_view key) const noexcept {
        if (_data->kind != kind::dictionary) {
            return false;
        }
        for (const auto& m : _data->members) {
            if (m.key == key) {
                return true;
            }
        }
        return false;
    }

    size_t plist::size() const noexcept {
        return _data->kind == kind::array ? _data->elements.size() : _data->kind == kind::dictionary ? _data->members.size() : 0;
    }

    slice<const plist> plist::elements() const noexcept {
        if (_data->kind != kind::array) {
            return {};
        }
        return _data->elements;   // the buffer's: the elements live as long as the slice
    }

    slice<const plist::member> plist::members() const noexcept {
        if (_data->kind != kind::dictionary) {
            return {};
        }
        return _data->members;   // the buffer's: the members live as long as the slice
    }

    plist plist::set(const string& key, const plist& value) const noexcept {
        vector<member> m = _data->kind == kind::dictionary ? vector<member>(_data->members.begin(), _data->members.end()) : vector<member>();
        m.push_back(member{key, value});
        return dictionary(m);
    }

    plist plist::erase(string_view key) const noexcept {
        if (_data->kind != kind::dictionary) {
            return *this;
        }
        vector<member> m;
        for (const auto& x : _data->members) {
            if (x.key != key) {
                m.push_back(x);
            }
        }
        return dictionary(m);
    }

    plist plist::push_back(const plist& value) const noexcept {
        vector<plist> e = _data->kind == kind::array ? vector<plist>(_data->elements.begin(), _data->elements.end()) : vector<plist>();
        e.push_back(value);
        return array(e);
    }

    string plist::to_xml() const {
        std::string out;
        if (!detail::plist_xml_document(*this, out)) {
            throw invalid_argument("sgcl::encoding::plist::to_xml: a string with a control character or no UTF-8, which XML cannot hold");
        }
        return string(out);
    }

    namespace detail {
        bool plist_scalar_equal(const PlistData& x, const PlistData& y) noexcept {
            switch (x.kind) {
                case plist::kind::string:
                    return x.s == y.s;
                case plist::kind::integer:
                    return x.big == y.big && x.i == y.i && x.u == y.u;
                case plist::kind::real:
                    return x.d == y.d || (std::isnan(x.d) && std::isnan(y.d));
                case plist::kind::boolean:
                    return x.b == y.b;
                case plist::kind::date:
                    return x.ns == y.ns;
                case plist::kind::data:
                    return x.bytes.size() == y.bytes.size() && (x.bytes.empty() || std::memcmp(x.bytes.data(), y.bytes.data(), x.bytes.size()) == 0);
                case plist::kind::uid:
                    return x.u == y.u;
                default:
                    return false;
            }
        }

        bool PlistCompare::equal(const PlistData& x, const PlistData& y) {
            frames.clear();
            matches.clear();
            if (!_child(x, y)) {
                return false;
            }
            while (!frames.empty()) {
                // the top frame's children compared in a loop, its
                // state in registers, until one opens a frame of its own
                Frame& f = frames[frames.size() - 1];
                const PlistData* fx = f.x;
                const PlistData* fy = f.y;
                const size_t match = f.match;
                const bool array = fx->kind == plist::kind::array;
                const size_t count = array ? fx->elements.size() : fx->members.size();
                size_t i = f.next;
                const PlistData* cx = nullptr;
                const PlistData* cy = nullptr;
                for (; i < count; ++i) {
                    if (array) {
                        cx = &PlistAccess::data(fx->elements[i]);
                        cy = &PlistAccess::data(fy->elements[i]);
                    } else {
                        const plist::member& m = fx->members[i];
                        cx = &PlistAccess::data(m.value);
                        if (match != npos) {
                            cy = &PlistAccess::data(fy->members[matches[match + i]].value);
                        } else {
                            cy = nullptr;
                            for (const auto& n : fy->members) {
                                if (n.key == m.key) {
                                    cy = &PlistAccess::data(n.value);
                                    break;
                                }
                            }
                            if (!cy) {
                                return false;
                            }
                        }
                    }
                    if (cx->kind != cy->kind) {
                        return false;
                    }
                    if (cx->kind == plist::kind::array || cx->kind == plist::kind::dictionary) {
                        break;
                    }
                    if (!plist_scalar_equal(*cx, *cy)) {
                        return false;
                    }
                }
                if (i == count) {
                    if (match != npos) {
                        matches.resize(match);
                    }
                    frames.resize(frames.size() - 1);
                    continue;
                }
                f.next = i + 1;
                if (!_child(*cx, *cy)) {   // f may move: not used again
                    return false;
                }
            }
            return true;
        }

        bool PlistCompare::_child(const PlistData& x, const PlistData& y) {
            if (x.kind != y.kind) {
                return false;
            }
            if (x.kind == plist::kind::array) {
                if (x.elements.size() != y.elements.size()) {
                    return false;
                }
                frames.push_back({&x, &y, 0, npos});
                return true;
            }
            if (x.kind != plist::kind::dictionary) {
                return plist_scalar_equal(x, y);
            }
            if (x.members.size() != y.members.size()) {
                return false;
            }
            size_t match = npos;
            if (x.members.size() > 16) {
                std::unordered_map<std::string_view, size_t, sgcl::detail::KeyedHash, std::equal_to<>> index;
                index.reserve(y.members.size());
                for (size_t i = 0; i < y.members.size(); ++i) {
                    index.emplace(y.members[i].key.as_string_view(), i);
                }
                match = matches.size();
                for (const auto& m : x.members) {
                    auto it = index.find(m.key.as_string_view());
                    if (it == index.end()) {
                        return false;
                    }
                    matches.push_back(it->second);
                }
            }
            frames.push_back({&x, &y, 0, match});
            return true;
        }
    }

    bool operator==(const plist& a, const plist& b) noexcept {
        const auto& x = *a._data;
        const auto& y = *b._data;
        if (x.kind != y.kind) {
            return false;
        }
        if (x.kind != plist::kind::dictionary && x.kind != plist::kind::array) {
            return detail::plist_scalar_equal(x, y);
        }
        detail::PlistCompare c;
        return c.equal(x, y);
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        auto PlistAccess::adopt(tracked_ptr<PlistData> d) noexcept -> plist {
            plist p{plist::NoValue{}};
            p._data = std::move(d);
            return p;
        }

        int64_t plist_month_days(int64_t y, int64_t m) noexcept {
            static constexpr int64_t days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
            const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
            return days[m - 1] + (m == 2 && leap);
        }
    }

    vector<byte> plist::to_binary() const noexcept {
        detail::PlistBinaryWriter w;
        const std::string b = w.write(*this);
        return vector<byte>(reinterpret_cast<const byte*>(b.data()), reinterpret_cast<const byte*>(b.data() + b.size()));
    }
}
