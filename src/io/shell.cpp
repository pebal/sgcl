//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/shell.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/shell.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::io {
    namespace detail {
        void append_quoted(std::string& out, std::string_view arg) noexcept {
            if (arg.empty()) {
                out += "''";
                return;
            }
            bool safe = true;
            for (unsigned char c : arg) {
                safe &= shell_safe(c);
            }
            if (safe) {
                out.append(arg);
                return;
            }
            out += '\'';
            size_t from = 0;
            for (size_t q = arg.find('\''); q != std::string_view::npos; q = arg.find('\'', from)) {
                out.append(arg.substr(from, q - from));
                out += "'\"'\"'";
                from = q + 1;
            }
            out.append(arg.substr(from));
            out += '\'';
        }
    }

    string shell_quote(const vector<string>& args) noexcept {
        std::string out;
        for (size_t i = 0; i < args.size(); ++i) {
            if (i) {
                out += ' ';
            }
            detail::append_quoted(out, args[i].as_string_view());
        }
        return string(out);
    }

    expected<vector<string>, error> shell_split(string_view text) noexcept {
        const std::string_view s = text;
        vector<string> words;
        std::string word;
        bool in_word = false;
        size_t i = 0;
        auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\n'; };
        while (i < s.size()) {
            const char c = s[i];
            if (blank(c)) {
                if (in_word) {
                    words.push_back(string(word));
                    word.clear();
                    in_word = false;
                }
                ++i;
            } else if (c == '\\') {
                if (i + 1 == s.size()) {
                    return detail::fail(error(errc::invalid_argument, "shell_split", "no escaped character", i));
                }
                if (s[i + 1] != '\n') {
                    word += s[i + 1];
                    in_word = true;
                }
                i += 2;
            } else if (c == '\'') {
                const size_t close = s.find('\'', i + 1);
                if (close == std::string_view::npos) {
                    return detail::fail(error(errc::invalid_argument, "shell_split", "no closing quotation", i));
                }
                word.append(s.substr(i + 1, close - i - 1));
                in_word = true;
                i = close + 1;
            } else if (c == '"') {
                const size_t open = i;
                ++i;
                bool closed = false;
                while (i < s.size()) {
                    const char d = s[i];
                    if (d == '"') {
                        closed = true;
                        ++i;
                        break;
                    }
                    if (d == '\\' && i + 1 < s.size()) {
                        const char e = s[i + 1];
                        if (e == '$' || e == '`' || e == '"' || e == '\\') {
                            word += e;
                            i += 2;
                            continue;
                        }
                        if (e == '\n') {
                            i += 2;
                            continue;
                        }
                    }
                    word += d;
                    ++i;
                }
                if (!closed) {
                    return detail::fail(error(errc::invalid_argument, "shell_split", "no closing quotation", open));
                }
                in_word = true;
            } else {
                word += c;
                in_word = true;
                ++i;
            }
        }
        if (in_word) {
            words.push_back(string(word));
        }
        return words;
    }
}

namespace sgcl::inline v1::io {
    string shell_quote(string_view arg) noexcept {
        std::string out;
        detail::append_quoted(out, arg);
        return string(out);
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        bool shell_safe(unsigned char c) noexcept {
            static constexpr auto table = [] {
                struct Table {
                    bool safe[256] = {};
                } t;
                for (int c = '0'; c <= '9'; ++c) {
                    t.safe[c] = true;
                }
                for (int c = 'a'; c <= 'z'; ++c) {
                    t.safe[c] = true;
                    t.safe[c - 'a' + 'A'] = true;
                }
                for (char c : std::string_view("@%+=:,./-_")) {
                    t.safe[static_cast<unsigned char>(c)] = true;
                }
                return t;
            }();
            return table.safe[c];
        }
    }
}
