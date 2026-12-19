//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/dotenv.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/config_values.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/detail/view_index.h>
#include <sgcl/encoding/dotenv.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/reader.h>
#include <src/core/detail/depth_guard.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::encoding {
    auto dotenv::members() const noexcept -> slice<const member> {
        if (_size == 0) {
            return slice<const member>();
        }
        return slice<const member>(_ptr, _data(), _size);
    }

    bool operator==(const dotenv& a, const dotenv& b) noexcept {
        if (a._size != b._size) {
            return false;
        }
        for (size_t i = 0; i < a._size; ++i) {
            if (a._data()[i].key != b._data()[i].key || a._data()[i].value != b._data()[i].value) {
                return false;
            }
        }
        return true;
    }

    auto dotenv::_find(std::string_view key) const noexcept -> const member* {
        const member* d = _data();
        for (size_t i = 0; i < _size; ++i) {
            if (d[i].key.as_string_view() == key) {
                return d + i;
            }
        }
        return nullptr;
    }

    dotenv dotenv::_of(const vector<member>& members) noexcept {
        dotenv d;
        d._ptr = detail::config_buffer(members.data(), members.size());
        d._size = members.size();
        return d;
    }

    namespace detail {
        bool dotenv_valid_key(std::string_view k) noexcept {
            if (k.empty() || !dotenv_key_start(k[0])) {
                return false;
            }
            for (char c : k) {
                if (!dotenv_key_char(c)) {
                    return false;
                }
            }
            return true;
        }

        auto DotenvParser::run(std::string_view text) noexcept -> expected<dotenv, error> {
            // the members' room made once: a member is a line with a '=', so
            // there are at most as many as the fewer of the two (a staging
            // vector grown by doubling allocated about twice its members)
            const std::string_view t(_p, _n);
            const size_t room = std::min<size_t>(size_t(std::count(t.begin(), t.end(), '\n')) + 1, size_t(std::count(t.begin(), t.end(), '=')));
            _buffer = config_buffer_made<dotenv::member>(room, [](size_t) { return dotenv::member{}; });
            _members = const_cast<dotenv::member*>(static_cast<const dotenv::member*>(_buffer.get()));
            if (!_document()) {
                error e = _e;
                return unexpected<error>(std::move(e.locate(text)));
            }
            dotenv d;
            if (_count) {
                d._ptr = _buffer;
                d._size = _count;
            }
            return d;
        }

        bool DotenvParser::_rest_of_line() noexcept {
            _blanks();
            if (_c() == '#') {
                while (!_end() && _c() != '\n') {
                    ++_at;
                }
            }
            if (!_line_end()) {
                return _fail(errc::syntax, _at, "more on the line after the value");
            }
            _skip_line_end();
            return true;
        }

        bool DotenvParser::_document() noexcept {
            for (;;) {
                _blanks();
                if (_end()) {
                    return true;
                }
                if (_line_end()) {
                    _skip_line_end();
                    continue;
                }
                if (_c() == '#') {
                    while (!_end() && _c() != '\n') {
                        ++_at;
                    }
                    continue;
                }
                if (std::string_view(_p + _at, std::min<size_t>(7, _n - _at)) == "export " ||
                    std::string_view(_p + _at, std::min<size_t>(7, _n - _at)) == "export\t") {
                    _at += 7;
                    _blanks();
                }
                size_t start = _at;
                if (!dotenv_key_start(_c())) {
                    return _fail(errc::syntax, _at, "a key expected (a letter or '_', then letters, digits, '_' and '.')");
                }
                while (dotenv_key_char(_c())) {
                    ++_at;
                }
                std::string key(_p + start, _at - start);
                _blanks();
                if (_c() != '=') {
                    return _fail(errc::syntax, _at, "no '=' after the key " + key);
                }
                ++_at;
                _blanks();
                std::string value;
                if (!_value(value)) {
                    return false;
                }
                _put(key, value);
            }
        }

        // The values made counted in all, an overwritten one too (max_size
        // bounds the work, not only what is kept: lines that set a key
        // again from its own value, A=$A, made a value of up to max_size a
        // line of five bytes and dropped it, DESIGN 581)
        void DotenvParser::_put(const std::string& key, const std::string& value) {
            _total += value.size();
            auto key_of = [this](uint32_t i) noexcept {
                return _members[i].key.as_string_view();
            };
            if (const uint32_t at = _index.find(key, key_of); at != ViewIndex::None) {
                _members[at].value = string(value);
                return;
            }
            _members[_count] = dotenv::member{string(key), string(value)};   // a line with a '=': within the room
            _index.add(uint32_t(_count++), key_of);
        }

        bool DotenvParser::_value(std::string& out) noexcept {
            char q = _c();
            if (q == '\'') {
                size_t start = _at++;
                size_t from = _at;
                while (!_end() && _c() != '\'') {
                    ++_at;
                }
                if (_end()) {
                    return _fail(errc::unexpected_end, start, "a value without its closing quote");
                }
                out.assign(_p + from, _at - from);
                ++_at;
                return _rest_of_line();
            }
            if (q == '"') {
                size_t start = _at++;
                for (;;) {
                    if (_end()) {
                        return _fail(errc::unexpected_end, start, "a value without its closing quote");
                    }
                    char c = _c();
                    if (c == '"') {
                        ++_at;
                        break;
                    }
                    if (c == '\\') {
                        char e = _c(1);
                        switch (e) {
                            case 'n': out += '\n'; break;
                            case 'r': out += '\r'; break;
                            case 't': out += '\t'; break;
                            case '\\': out += '\\'; break;
                            case '"': out += '"'; break;
                            case '$': out += '$'; break;
                            default:
                                out += '\\';   // kept as written
                                ++_at;
                                continue;
                        }
                        _at += 2;
                        continue;
                    }
                    if (c == '$' && _o.expand) {
                        if (!_expand(out, '"')) {
                            return false;
                        }
                        continue;
                    }
                    out += c;
                    ++_at;
                }
                return _rest_of_line();
            }
            // unquoted: to the line's end or a comment after a blank, trimmed
            for (;;) {
                if (_line_end()) {
                    break;
                }
                char c = _c();
                if (c == '#' && (_p[_at - 1] == ' ' || _p[_at - 1] == '\t')) {
                    while (!_end() && _c() != '\n') {
                        ++_at;
                    }
                    break;
                }
                if (c == '$' && _o.expand) {
                    if (!_expand(out, 0)) {
                        return false;
                    }
                    continue;
                }
                out += c;
                ++_at;
            }
            while (!out.empty() && (out.back() == ' ' || out.back() == '\t' || out.back() == '\r')) {
                out.pop_back();
            }
            if (!_line_end()) {
                return _fail(errc::syntax, _at, "more on the line after the value");
            }
            _skip_line_end();
            return true;
        }

        bool DotenvParser::_room(size_t have, size_t n, size_t at) noexcept {
            if (_total + have + n > _o.max_size) {
                return _fail(errc::limit_exceeded, at, "the values past max_size, their expansions made");
            }
            return true;
        }

        auto DotenvParser::_lookup(std::string_view name, bool& set) const noexcept -> std::string_view {
            const uint32_t at = _index.find(name, [this](uint32_t i) noexcept { return _members[i].key.as_string_view(); });
            if (at != ViewIndex::None) {
                set = true;
                return _members[at].value.as_string_view();
            }
            if (_o.use_environment) {
                if (const char* v = std::getenv(std::string(name).c_str())) {
                    set = true;
                    return v;
                }
            }
            set = false;
            return {};
        }

        bool DotenvParser::_expand(std::string& out, char quote) noexcept {
            size_t start = _at;
            if (_c(1) != '{') {
                if (!dotenv_key_start(_c(1))) {
                    out += '$';
                    ++_at;
                    return true;
                }
                ++_at;
                size_t from = _at;
                while (dotenv_name_char(_c())) {
                    ++_at;
                }
                bool set;
                const std::string_view v = _lookup(std::string_view(_p + from, _at - from), set);
                if (!_room(out.size(), v.size(), start)) {
                    return false;
                }
                out += v;
                return true;
            }
            _at += 2;
            sgcl::detail::DepthGuard guard(_depth, MaxNesting);
            if (!guard) {
                return _fail(errc::depth_limit, start, "a ${...} nested deeper than 32 inside the defaults of others");
            }
            size_t from = _at;
            while (dotenv_name_char(_c())) {
                ++_at;
            }
            std::string name(_p + from, _at - from);
            if (name.empty() || !dotenv_key_start(name[0])) {
                return _fail(errc::syntax, start, "a ${...} without a name");
            }
            bool set;
            const std::string_view value = _lookup(name, set);
            if (_c() == '}') {
                ++_at;
                if (!_room(out.size(), value.size(), start)) {
                    return false;
                }
                out += value;
                return true;
            }
            if (_end() || (quote == 0 && _line_end()) || (quote && _c() == quote)) {
                return _fail(errc::unexpected_end, start, "a ${" + name + " without its '}'");
            }
            bool colon = _c() == ':';
            char op = _c(colon ? 1 : 0);
            if (op != '-' && op != '?' && op != '+') {
                return _fail(errc::syntax, _at, "a ${" + name + "...} of an operator but :-, -, :+, +, :? and ?");
            }
            _at += colon ? 2 : 1;
            // the word, expanded itself, to the matching '}'
            std::string word;
            for (;;) {
                if (_end() || (quote == 0 && _line_end()) || (quote && _c() == quote)) {
                    return _fail(errc::unexpected_end, start, "a ${" + name + "...} without its '}'");
                }
                char c = _c();
                if (c == '}') {
                    ++_at;
                    break;
                }
                if (c == '$') {
                    if (!_expand(word, quote)) {
                        return false;
                    }
                    if (!_room(out.size(), word.size(), start)) {
                        return false;
                    }
                    continue;
                }
                if (c == '\\' && quote && (_c(1) == '"' || _c(1) == '\\' || _c(1) == '$' || _c(1) == '}')) {
                    word += _c(1);
                    _at += 2;
                    continue;
                }
                word += c;
                ++_at;
            }
            bool use_word = colon ? (!set || value.empty()) : !set;
            if (op == '?' && use_word) {
                return _fail(errc::missing_field, start, name + ": " + (word.empty() ? std::string("required") : word));
            }
            const std::string_view piece = op == '+' ? (!use_word ? std::string_view(word) : std::string_view()) : op == '-' && use_word ? std::string_view(word) : value;
            if (!_room(out.size(), piece.size(), start)) {
                return false;
            }
            out += piece;
            return true;
        }
    }

    dotenv dotenv::from(std::initializer_list<member> members) noexcept {
        dotenv d;
        for (const member& m : members) {
            d = d.set(m.key, m.value);
        }
        return d;
    }

    dotenv dotenv::from(const vector<member>& members) noexcept {
        dotenv d;
        for (const member& m : members) {
            d = d.set(m.key, m.value);
        }
        return d;
    }

    dotenv dotenv::set(const string& key, const string& value) const noexcept {
        vector<member> v(members().begin(), members().end());
        for (member& m : v) {
            if (m.key == key) {
                m.value = value;
                return _of(v);
            }
        }
        v.push_back(member{key, value});
        return _of(v);
    }

    dotenv dotenv::erase(string_view key) const noexcept {
        if (!contains(key)) {
            return *this;
        }
        vector<member> v;
        for (const member& m : members()) {
            if (m.key != key) {
                v.push_back(m);
            }
        }
        return _of(v);
    }

    expected<dotenv, dotenv::error> dotenv::parse(string_view text) noexcept {
        return parse(text, options());
    }

    namespace detail {
        // read_bounded's error with the field's name: dotenv's text bound is
        // max_text_size, max_size its values' (an io error kept as it is)
        static error dotenv_read_error(error e) noexcept {
            if (e.code() != errc::limit_exceeded || e.io_error()) {
                return e;
            }
            error t(errc::limit_exceeded, 0, string("a text past max_text_size"));
            return std::move(ErrorAccess::without_place(t));
        }
    }

    expected<dotenv, dotenv::error> dotenv::parse(string_view text, const options& o) noexcept {
        auto v = text;
        if (v.size() > o.max_text_size) {
            error e(errc::limit_exceeded, 0, string("a text past max_text_size"));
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
        return detail::DotenvParser(v, o).run(text);
    }

    expected<dotenv, dotenv::error> dotenv::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<dotenv, dotenv::error> dotenv::parse(const io::reader& in, const options& o) {
        auto all = detail::read_bounded(in, o.max_text_size);   // max_text_size + 1 bytes at most read and held
        if (!all) {
            return unexpected<error>(detail::dotenv_read_error(std::move(all.error())));
        }
        return parse(*all, o);
    }

    async::task<expected<dotenv, dotenv::error>> dotenv::async_parse(io::reader in, options o) noexcept {
        auto all = co_await detail::async_read_bounded(in, o.max_text_size);
        if (!all) {
            co_return unexpected<error>(detail::dotenv_read_error(std::move(all.error())));
        }
        co_return parse(*all, o);
    }

    string dotenv::to_string() const {
        std::string out;
        for (const member& m : members()) {
            std::string_view k = m.key.as_string_view(), v = m.value.as_string_view();
            if (!detail::dotenv_valid_key(k)) {
                throw invalid_argument("sgcl::encoding::dotenv::to_string: a key a .env cannot hold");
            }
            if (v.find('\0') != std::string_view::npos) {
                throw invalid_argument("sgcl::encoding::dotenv::to_string: a value with a null character");
            }
            bool plain = v.empty() || (v.front() != ' ' && v.front() != '\t' && v.back() != ' ' && v.back() != '\t');
            for (char c : v) {
                auto b = uint8_t(c);
                plain = plain && b >= 0x20 && b != 0x7F && c != '"' && c != '\'' && c != '#' && c != '$' && c != '\\';
            }
            out.append(k);
            out += '=';
            if (plain) {
                out.append(v);
            } else {
                out += '"';
                for (char c : v) {
                    switch (c) {
                        case '\\': out += "\\\\"; break;
                        case '"': out += "\\\""; break;
                        case '$': out += "\\$"; break;
                        case '\n': out += "\\n"; break;
                        case '\r': out += "\\r"; break;
                        case '\t': out += "\\t"; break;
                        default: out += c;
                    }
                }
                out += '"';
            }
            out += '\n';
        }
        return string(out);
    }

    void dotenv::apply(bool overwrite) const {
        for (const member& m : members()) {
            std::string k(m.key.as_string_view()), v(m.value.as_string_view());
            if (k.empty() || k.find('=') != std::string::npos || k.find('\0') != std::string::npos || v.find('\0') != std::string::npos) {
                throw invalid_argument("sgcl::encoding::dotenv::apply: a key or a value the environment cannot hold");
            }
#if defined(_WIN32)
            if (overwrite || !std::getenv(k.c_str())) {
                _putenv_s(k.c_str(), v.c_str());
            }
#else
            ::setenv(k.c_str(), v.c_str(), overwrite ? 1 : 0);
#endif
        }
    }
}

namespace sgcl::inline v1::encoding {
    auto dotenv::get(string_view key) const noexcept -> optional<string> {
        const member* m = _find(key);
        return m ? optional<string>(m->value) : nullopt;
    }

    auto dotenv::get(string_view key, const string& fallback) const noexcept -> string {
        const member* m = _find(key);
        return m ? m->value : fallback;
    }

    auto dotenv::get_int(string_view key) const noexcept -> optional<int64_t> {
        const member* m = _find(key);
        return m ? detail::config_int(m->value.as_string_view()) : nullopt;
    }

    int64_t dotenv::get_int(string_view key, int64_t fallback) const noexcept {
        return get_int(key).value_or(fallback);
    }

    auto dotenv::get_double(string_view key) const noexcept -> optional<double> {
        const member* m = _find(key);
        return m ? detail::config_double(m->value.as_string_view()) : nullopt;
    }

    double dotenv::get_double(string_view key, double fallback) const noexcept {
        return get_double(key).value_or(fallback);
    }

    auto dotenv::get_bool(string_view key) const noexcept -> optional<bool> {
        const member* m = _find(key);
        return m ? detail::config_bool(m->value.as_string_view()) : nullopt;
    }

    bool dotenv::get_bool(string_view key, bool fallback) const noexcept {
        return get_bool(key).value_or(fallback);
    }

    namespace detail {
        DotenvParser::DotenvParser(std::string_view text, const dotenv::options& o) noexcept
        : _p(text.data()), _n(text.size()), _o(o) {
            if (text.substr(0, 3) == "\xEF\xBB\xBF") {
                _at = 3;   // a byte order mark, passed over
            }
        }

        bool DotenvParser::_fail(errc code, size_t at, const std::string& text) noexcept {
            _e = error(code, at, string(text));
            return false;
        }

        void DotenvParser::_blanks() noexcept {
            while (_c() == ' ' || _c() == '\t') {
                ++_at;
            }
        }
    }
}

namespace sgcl::inline v1::encoding {
    async::task<expected<dotenv, dotenv::error>> dotenv::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }
}
