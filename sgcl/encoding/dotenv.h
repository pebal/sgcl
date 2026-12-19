//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/encoding/detail/view_index.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <string_view>

namespace sgcl::inline v1::encoding {
    namespace detail {
        class DotenvParser;
    }

    // The entries of a .env file (docker compose's, python-dotenv's, Go's
    // godotenv's): keys and their values in the file's order, immutable, one
    // word shared by copying. Read by parse and load, written by to_string
    // and save, put into the process environment by apply.
    class dotenv
    : public mixin::file_format<dotenv> {
    public:
        using families = sgcl::families<encoding::family::file_format>;
        using error = encoding::error;

        // An entry: a key and its value
        struct member {
            string key;
            string value;
        };

        // What a parse does
        struct options {
            bool expand = true;            // $NAME and ${NAME...} in unquoted and double-quoted values
            bool use_environment = true;   // a name not in the file looked up in the process environment
            size_t max_size = size_t(16) << 20;   // the values made together (overwritten ones too), expansions made, not the text (max_text_size): limit_exceeded past it
            size_t max_text_size = size_t(64) << 20;   // the text's bytes: limit_exceeded past it; of a stream at most max_text_size + 1 bytes read
        };

        // No entries
        dotenv() noexcept = default;

        // Of entries made in the program; a key given twice keeps its first
        // place and its last value
        SGCL_API static dotenv from(std::initializer_list<member> members) noexcept;
        SGCL_API static dotenv from(const vector<member>& members) noexcept;

        SGCL_API static expected<dotenv, error> parse(string_view text) noexcept;
        SGCL_API static expected<dotenv, error> parse(string_view text, const options& o) noexcept;
        SGCL_API static expected<dotenv, error> parse(const io::reader& in);
        SGCL_API static expected<dotenv, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<dotenv, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<dotenv, error>> async_parse(io::reader in, options o) noexcept;

        // The entries of a file: dotenv::load(".env"); to_string into a file, made or written over; the same
        // in a task. load, save, async_load and async_save are mixin::file_format's: a file that does not open
        // is errc::io, io_error() saying why

        // One KEY=value a line: a value plain when it reads back as itself,
        // else in double quotes with \\ \" \$ \n \r \t. invalid_argument for
        // a key a .env cannot hold, or a value with a null character
        SGCL_API string to_string() const;

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        bool contains(string_view key) const noexcept {
            return _find(key) != nullptr;
        }
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        bool contains(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API optional<string> get(string_view key) const noexcept;
        optional<string> get(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API string get(string_view key, const string& fallback) const noexcept;
        string get(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // The value read as a decimal integer, a float, a boolean (true,
        // yes, on, 1 and false, no, off, 0 in any case); nullopt or the
        // fallback when there is none or it does not read
        SGCL_API optional<int64_t> get_int(string_view key) const noexcept;
        optional<int64_t> get_int(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API int64_t get_int(string_view key, int64_t fallback) const noexcept;
        int64_t get_int(std::same_as<std::nullptr_t> auto, int64_t) const = delete;

        SGCL_API optional<double> get_double(string_view key) const noexcept;
        optional<double> get_double(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API double get_double(string_view key, double fallback) const noexcept;
        double get_double(std::same_as<std::nullptr_t> auto, double) const = delete;

        SGCL_API optional<bool> get_bool(string_view key) const noexcept;
        optional<bool> get_bool(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API bool get_bool(string_view key, bool fallback) const noexcept;
        bool get_bool(std::same_as<std::nullptr_t> auto, bool) const = delete;

        // In the file's order
        SGCL_API slice<const member> members() const noexcept;

        // New versions: the key set (in its place, or at the end), the key
        // taken out
        SGCL_API dotenv set(const string& key, const string& value) const noexcept;
        SGCL_API dotenv erase(string_view key) const noexcept;
        dotenv erase(std::same_as<std::nullptr_t> auto) const = delete;

        // Every entry into the process environment: a variable already set
        // kept, unless overwrite. For the start of a program, before other
        // threads read the environment (getenv and setenv are not safe
        // together). invalid_argument for a key the environment cannot hold
        SGCL_API void apply() const;
        SGCL_API void apply(bool overwrite) const;

        // The same entries in the same order
        SGCL_API friend bool operator==(const dotenv& a, const dotenv& b) noexcept;

    private:
        friend class detail::DotenvParser;

        tracked_ptr<const void> _ptr;
        size_t _size = 0;

        SGCL_INLINE_HOT const member* _data() const noexcept {
            return static_cast<const member*>(_ptr.get());
        }

        SGCL_API const member* _find(std::string_view key) const noexcept;

        SGCL_API static dotenv _of(const vector<member>& members) noexcept;
    };

    namespace detail {
        SGCL_INLINE_HOT bool dotenv_key_start(char c) noexcept {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_';
        }

        SGCL_INLINE_HOT bool dotenv_key_char(char c) noexcept {
            return dotenv_key_start(c) || (c >= '0' && c <= '9') || c == '.';
        }

        SGCL_INLINE_HOT bool dotenv_name_char(char c) noexcept {
            return dotenv_key_start(c) || (c >= '0' && c <= '9');
        }

        SGCL_API bool dotenv_valid_key(std::string_view k) noexcept;

        class DotenvParser {
        public:
            SGCL_API DotenvParser(std::string_view text, const dotenv::options& o) noexcept;

            SGCL_API expected<dotenv, error> run(std::string_view text) noexcept;

        private:
            const char* _p;
            size_t _n;
            size_t _at = 0;
            const dotenv::options& _o;
            // the members made in the result's own buffer (room for as many
            // as there are lines with a '=', the fewer of the two), not
            // staged and copied
            tracked_ptr<const void> _buffer;
            dotenv::member* _members = nullptr;
            size_t _count = 0;
            ViewIndex _index;   // the members by their keys (the members' own strings: no copy of a key)
            size_t _total = 0;   // the bytes of the values kept
            uint32_t _depth = 0;   // the ${...} open around the one being read

            // The ${...} one default may hold inside another's: each is a
            // frame of four strings, and each copies what is inside it out
            static constexpr uint32_t MaxNesting = 32;
            error _e;

            SGCL_API bool _fail(errc code, size_t at, const std::string& text) noexcept;

            SGCL_INLINE_HOT char _c(size_t k = 0) const noexcept {
                return _at + k < _n ? _p[_at + k] : '\0';
            }

            SGCL_INLINE_HOT bool _end() const noexcept {
                return _at >= _n;
            }

            SGCL_API void _blanks() noexcept;

            bool _line_end() const noexcept {
                return _end() || _c() == '\n' || (_c() == '\r' && _c(1) == '\n');
            }

            void _skip_line_end() noexcept {
                _at += _c() == '\r' ? 2 : _end() ? 0 : 1;
            }

            // After a value: blanks, a comment, the line's end
            SGCL_API bool _rest_of_line() noexcept;

            SGCL_API bool _document() noexcept;

            SGCL_API void _put(const std::string& key, const std::string& value);

            SGCL_API bool _value(std::string& out) noexcept;

            // Whether n more bytes of a value keep the values within max_size
            SGCL_API bool _room(size_t have, size_t n, size_t at) noexcept;

            // A name's value: a view of the member's string (or of the
            // environment's), appended where it lies, never copied first
            SGCL_API std::string_view _lookup(std::string_view name, bool& set) const noexcept;

            // $NAME or ${NAME}, ${NAME:-x}, ${NAME-x}, ${NAME:+x}, ${NAME+x},
            // ${NAME:?x}, ${NAME?x} at
            // _at; a '$' of none of them is kept. quote: '"' inside double
            // quotes (the default may hold escapes and ends there), 0 unquoted
            SGCL_API bool _expand(std::string& out, char quote) noexcept;
        };
    }

    inline void dotenv::apply() const {
        apply(false);
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::dotenv) == 16);
    static_assert(alignof(sgcl::encoding::dotenv) == 8);
}
#endif
// ABI layout end
