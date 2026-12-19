//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/ini.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/config_values.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/detail/view_index.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/ini.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    auto ini::sections() const noexcept -> slice<const section> {
        if (_size == 0) {
            return slice<const section>();
        }
        return slice<const section>(_ptr, _data(), _size);
    }

    bool operator==(const ini& a, const ini& b) noexcept {
        if (a._size != b._size) {
            return false;
        }
        for (size_t i = 0; i < a._size; ++i) {
            const ini::section& x = a._data()[i];
            const ini::section& y = b._data()[i];
            if (x.name != y.name || x.members.size() != y.members.size()) {
                return false;
            }
            for (size_t k = 0; k < x.members.size(); ++k) {
                if (x.members[k].key != y.members[k].key || x.members[k].value != y.members[k].value) {
                    return false;
                }
            }
        }
        return true;
    }

    auto ini::_section(std::string_view name) const noexcept -> const section* {
        const section* d = _data();
        for (size_t i = 0; i < _size; ++i) {
            if (d[i].name.as_string_view() == name) {
                return d + i;
            }
        }
        return nullptr;
    }

    auto ini::_find(std::string_view name, std::string_view key) const noexcept -> const member* {
        const section* s = _section(name);
        if (!s) {
            return nullptr;
        }
        for (const member& m : s->members) {
            if (m.key.as_string_view() == key) {
                return &m;
            }
        }
        return nullptr;
    }

    ini ini::_of(const vector<section>& sections) noexcept {
        ini r;
        r._ptr = detail::config_buffer(sections.data(), sections.size());
        r._size = sections.size();
        return r;
    }

    auto ini::_members(const vector<member>& v) noexcept -> slice<const member> {
        if (v.empty()) {
            return slice<const member>();
        }
        tracked_ptr<const void> owner = detail::config_buffer(v.data(), v.size());
        return slice<const member>(owner, static_cast<const member*>(owner.get()), v.size());
    }

    namespace detail {
        auto IniParser::run(std::string_view text) noexcept -> expected<ini, error> {
            // the places in the text are kept in 32 bits (Member), a value's
            // size of UINT32_MAX marking a joined one: a longer text refused
            if (_n >= size_t(Joined)) {
                error e(errc::out_of_range, 0, string("a text of 4 GiB or more"));
                return unexpected<error>(std::move(e.locate(text)));
            }
            if (!_document()) {
                error e = _e;
                return unexpected<error>(std::move(e.locate(text)));
            }
            vector<ini::section> sections;
            for (Section& s : _sections) {
                // the members made in place from the text: one managed buffer
                // of their count, no staging copy of them
                const size_t n = s.members.size();
                tracked_ptr<const void> owner = config_buffer_made<ini::member>(n, [&](size_t i) {
                    return ini::member{string(_key(s.members[i])), string(_value(s.members[i]))};
                });
                const auto* first = static_cast<const ini::member*>(owner.get());
                sections.push_back(ini::section{string(s.name), n ? slice<const ini::member>(owner, first, n) : slice<const ini::member>()});
            }
            return ini::_of(sections);
        }

        size_t IniParser::_section(std::string_view name, size_t at, bool header) noexcept {
            auto name_of = [this](uint32_t i) noexcept {
                return _sections[i].name;
            };
            if (const uint32_t i = _index.find(name, name_of); i != ViewIndex::None) {
                if (header && !_o.allow_duplicates) {
                    _fail(errc::duplicate_key, at, "the section [" + std::string(name) + "] given twice");
                    return size_t(-1);
                }
                return i;
            }
            _sections.push_back(Section{name, {}, {}, {}});
            _index.add(uint32_t(_sections.size() - 1), name_of);
            return _sections.size() - 1;
        }

        bool IniParser::_document() noexcept {
            size_t current = size_t(-1);
            size_t value_of = size_t(-1);   // the entry a deeper line continues
            size_t key_indent = 0;
            size_t blanks = 0;              // blank lines met in the value, joined only when a line of it follows
            while (_at < _n) {
                size_t start = _at;
                size_t end = _at;
                while (end < _n && _p[end] != '\n') {
                    ++end;
                }
                _at = end < _n ? end + 1 : end;
                std::string_view line(_p + start, end - start);
                if (!line.empty() && line.back() == '\r') {
                    line.remove_suffix(1);
                }
                size_t indent = 0;
                while (indent < line.size() && ini_blank(line[indent])) {
                    ++indent;
                }
                std::string_view text = ini_trim(line);
                if (text.empty()) {
                    if (value_of != size_t(-1) && !_sections[current].valueless[value_of]) {
                        ++blanks;
                    }
                    continue;
                }
                if (text.front() == ';' || text.front() == '#') {
                    continue;   // a comment: a value goes on after it
                }
                if (value_of != size_t(-1) && indent > key_indent) {
                    _sections[current].valueless[value_of] = false;   // a key alone given a line: a value now, which takes blank lines
                    Member& m = _sections[current].members[value_of];
                    if (m.value_size != Joined) {
                        // a value of several lines: made, the first time
                        _joined.emplace_back(_p + m.value_at, m.value_size);
                        m.value_at = uint32_t(_joined.size() - 1);
                        m.value_size = Joined;
                    }
                    auto& v = _joined[m.value_at];
                    v.append(blanks + 1, '\n');
                    v.append(text);
                    blanks = 0;
                    continue;
                }
                value_of = size_t(-1);
                blanks = 0;
                key_indent = indent;
                size_t place = start + indent;
                if (text.front() == '[') {
                    size_t close = text.rfind(']');
                    if (close != std::string_view::npos && close > 1) {
                        std::string_view after = ini_trim(text.substr(close + 1));
                        if (!after.empty() && after.front() != ';' && after.front() != '#') {
                            return _fail(errc::syntax, size_t(after.data() - _p), "more on the line after a section's ']'");
                        }
                        current = _section(text.substr(1, close - 1), place, true);
                        if (current == size_t(-1)) {
                            return false;
                        }
                        continue;
                    }
                }
                if (current == size_t(-1)) {
                    current = _section(std::string_view(), place, false);
                }
                size_t d = text.find_first_of("=:");
                std::string_view key, value;   // views of the text: staged as places in it
                if (d == std::string_view::npos) {
                    if (!_o.allow_no_value) {
                        return _fail(errc::syntax, place, "a line that is no section, no key = value and no comment");
                    }
                    key = text;
                    value = text.substr(text.size());
                } else {
                    key = ini_trim(text.substr(0, d));
                    value = ini_trim(text.substr(d + 1));
                }
                if (key.empty()) {
                    return _fail(errc::syntax, place, "a value without its key");
                }
                const Member staged{uint32_t(key.data() - _p), uint32_t(key.size()), uint32_t(value.data() - _p), uint32_t(value.size())};
                Section& s = _sections[current];
                auto key_of = [this, &s](uint32_t i) noexcept {
                    return _key(s.members[i]);
                };
                if (const uint32_t i = s.index.find(key, key_of); i != ViewIndex::None) {
                    if (!_o.allow_duplicates) {
                        return _fail(errc::duplicate_key, place, "the key " + std::string(key) + " given twice in [" + std::string(s.name) + "]");
                    }
                    s.members[i] = staged;
                    s.valueless[i] = d == std::string_view::npos;
                    value_of = i;
                    continue;
                }
                s.members.push_back(staged);
                s.valueless.push_back(d == std::string_view::npos);
                s.index.add(uint32_t(s.members.size() - 1), key_of);
                value_of = s.members.size() - 1;
            }
            return true;
        }
    }

    ini ini::set(const string& name, const string& key, const string& value) const noexcept {
        vector<section> v(sections().begin(), sections().end());
        for (section& s : v) {
            if (s.name == name) {
                vector<member> ms(s.members.begin(), s.members.end());
                bool found = false;
                for (member& m : ms) {
                    if (m.key == key) {
                        m.value = value;
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    ms.push_back(member{key, value});
                }
                s.members = _members(ms);
                return _of(v);
            }
        }
        vector<member> ms;
        ms.push_back(member{key, value});
        if (name.empty()) {
            v.insert(v.begin(), section{name, _members(ms)});   // the section "" is the file's first
        } else {
            v.push_back(section{name, _members(ms)});
        }
        return _of(v);
    }

    ini ini::erase(string_view name, string_view key) const noexcept {
        if (!contains(name, key)) {
            return *this;
        }
        vector<section> v(sections().begin(), sections().end());
        for (section& s : v) {
            if (s.name == name) {
                vector<member> ms;
                for (const member& m : s.members) {
                    if (m.key != key) {
                        ms.push_back(m);
                    }
                }
                s.members = _members(ms);
            }
        }
        return _of(v);
    }

    ini ini::erase(string_view name) const noexcept {
        if (!contains(name)) {
            return *this;
        }
        vector<section> v;
        for (const section& s : sections()) {
            if (s.name != name) {
                v.push_back(s);
            }
        }
        return _of(v);
    }

    expected<ini, ini::error> ini::parse(string_view text) noexcept {
        return parse(text, options());
    }

    expected<ini, ini::error> ini::parse(string_view text, const options& o) noexcept {
        auto v = text;
        if (v.size() > o.max_size) {
            error e(errc::limit_exceeded, 0, string("a text past max_size"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        size_t bad = v.find('\0');
        if (bad != std::string_view::npos) {
            error e(errc::invalid_character, bad, string("a null character"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        if (!detail::utf8_text_valid(v.data(), v.data() + v.size())) {
            size_t at = 0;
            while (at < v.size()) {
                int k = detail::utf8_sequence(v.data() + at, v.data() + v.size());
                if (k <= 0) {
                    break;
                }
                at += size_t(k);
            }
            error e(errc::invalid_utf8, at, string("invalid UTF-8"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        return detail::IniParser(v, o).run(text);
    }

    expected<ini, ini::error> ini::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<ini, ini::error> ini::parse(const io::reader& in, const options& o) {
        auto all = detail::read_bounded(in, o.max_size);   // max_size + 1 bytes at most read and held
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        return parse(*all, o);
    }

    async::task<expected<ini, ini::error>> ini::async_parse(io::reader in, options o) noexcept {
        auto all = co_await detail::async_read_bounded(in, o.max_size);
        if (!all) {
            co_return unexpected<error>(std::move(all.error()));
        }
        co_return parse(*all, o);
    }

    string ini::to_string() const {
        auto refuse = [](const char* what) {
            throw invalid_argument(std::string("sgcl::encoding::ini::to_string: ") + what);
        };
        // the section "" first: its keys read as no section's after a header
        std::vector<const section*> order;
        for (const section& s : sections()) {
            if (s.name.empty()) {
                order.insert(order.begin(), &s);
            } else {
                order.push_back(&s);
            }
        }
        std::string out;
        for (const section* s : order) {
            std::string_view name = s->name.as_string_view();
            if (!name.empty()) {
                if (detail::ini_has_break(name) || name.find('\0') != std::string_view::npos) {
                    refuse("a section's name with a line break");
                }
                if (!out.empty()) {
                    out += '\n';
                }
                out += '[';
                out.append(name);
                out += "]\n";
            } else if (s->members.empty()) {
                continue;
            }
            for (const member& m : s->members) {
                std::string_view k = m.key.as_string_view(), v = m.value.as_string_view();
                if (k.find('\0') != std::string_view::npos || v.find('\0') != std::string_view::npos) {
                    refuse("a null character");
                }
                if (k.empty() || detail::ini_blank(k.front()) || detail::ini_blank(k.back()) || detail::ini_has_break(k) ||
                    k.find_first_of("=:") != std::string_view::npos || k.front() == ';' || k.front() == '#') {
                    refuse("a key that does not read back (empty, blanks around it, '=' or ':' in it, a line break, ';' or '#' first)");
                }
                if (out.empty() && k.substr(0, 3) == "\xEF\xBB\xBF") {
                    refuse("a key of a byte order mark first at the start of the text (the reading passes over it)");
                }
                if (k.front() == '[') {
                    // its line would read as a header: a ']' past the second character
                    std::string_view first_line = v.substr(0, v.find('\n'));
                    if (k.rfind(']') > 1 && k.rfind(']') != std::string_view::npos) {
                        refuse("a key of '[' first on a line with a ']' (a section's header)");
                    }
                    if (first_line.find(']') != std::string_view::npos) {
                        refuse("a key of '[' first on a line with a ']' (a section's header)");
                    }
                }
                out.append(k);
                out += " =";
                // the value's lines: each trimmed when read; an empty one
                // inside the value reads back as one, an empty last one
                // (dropped by the reading, as configparser drops it) does not
                if (!v.empty() && v.back() == '\n') {
                    refuse("a value that does not read back (an empty last line)");
                }
                size_t at = 0;
                bool first = true;
                for (;;) {
                    size_t nl = v.find('\n', at);
                    std::string_view line = v.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
                    if (detail::ini_trim(line) != line || (!first && !line.empty() && (line.front() == ';' || line.front() == '#'))) {
                        refuse("a value that does not read back (white space at the ends of a line, a comment's ';' or '#' first on a line after the first)");
                    }
                    if (first) {
                        if (!line.empty()) {
                            out += ' ';
                            out.append(line);
                        }
                    } else if (line.empty()) {
                        out += '\n';   // a blank line, a line of the value all the same
                    } else {
                        out += "\n    ";
                        out.append(line);
                    }
                    first = false;
                    if (nl == std::string_view::npos) {
                        break;
                    }
                    at = nl + 1;
                }
                out += '\n';
            }
        }
        return string(out);
    }
}

namespace sgcl::inline v1::encoding {
    auto ini::get(string_view name, string_view key) const noexcept -> optional<string> {
        const member* m = _find(name, key);
        return m ? optional<string>(m->value) : nullopt;
    }

    auto ini::get(string_view name, string_view key, const string& fallback) const noexcept -> string {
        const member* m = _find(name, key);
        return m ? m->value : fallback;
    }

    auto ini::get_int(string_view name, string_view key) const noexcept -> optional<int64_t> {
        const member* m = _find(name, key);
        return m ? detail::config_int(m->value.as_string_view()) : nullopt;
    }

    int64_t ini::get_int(string_view name, string_view key, int64_t fallback) const noexcept {
        return get_int(name, key).value_or(fallback);
    }

    auto ini::get_double(string_view name, string_view key) const noexcept -> optional<double> {
        const member* m = _find(name, key);
        return m ? detail::config_double(m->value.as_string_view()) : nullopt;
    }

    double ini::get_double(string_view name, string_view key, double fallback) const noexcept {
        return get_double(name, key).value_or(fallback);
    }

    auto ini::get_bool(string_view name, string_view key) const noexcept -> optional<bool> {
        const member* m = _find(name, key);
        return m ? detail::config_bool(m->value.as_string_view()) : nullopt;
    }

    bool ini::get_bool(string_view name, string_view key, bool fallback) const noexcept {
        return get_bool(name, key).value_or(fallback);
    }

    namespace detail {
        IniParser::IniParser(std::string_view text, const ini::options& o) noexcept
        : _p(text.data()), _n(text.size()), _o(o) {
            if (text.substr(0, 3) == "\xEF\xBB\xBF") {
                _at = 3;   // a byte order mark, passed over
            }
        }

        bool IniParser::_fail(errc code, size_t at, const std::string& text) noexcept {
            _e = error(code, at, string(text));
            return false;
        }
    }
}

namespace sgcl::inline v1::encoding {
    async::task<expected<ini, ini::error>> ini::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }
}
