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
#include <sgcl/encoding/detail/config_values.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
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
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        class IniParser;
    }

    // The sections of an INI file and their keys and values, in the file's
    // order, immutable, one word shared by copying: the INI of Python's
    // configparser (interpolation off, keys in their case, strict), keys
    // before the first section in the section "". Read by parse and load,
    // written by to_string and save.
    class ini
    : public mixin::file_format<ini> {
    public:
        using families = sgcl::families<encoding::family::file_format>;
        using error = encoding::error;

        // An entry of a section: a key and its value
        struct member {
            string key;
            string value;
        };

        // A section: its name ("" for the keys before the first header) and
        // its entries
        struct section {
            string name;
            slice<const member> members;
        };

        // What a parse accepts
        struct options {
            bool allow_duplicates = false;   // a section or a key twice: merged, the last value winning
            bool allow_no_value = false;     // a line of a key alone: the key with an empty value
            size_t max_size = size_t(64) << 20;   // the text's bytes: limit_exceeded past it; of a stream at most max_size + 1 bytes read
        };

        // No sections
        ini() noexcept = default;

        SGCL_API static expected<ini, error> parse(string_view text) noexcept;
        SGCL_API static expected<ini, error> parse(string_view text, const options& o) noexcept;
        SGCL_API static expected<ini, error> parse(const io::reader& in);
        SGCL_API static expected<ini, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<ini, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<ini, error>> async_parse(io::reader in, options o) noexcept;

        // The sections of a file: ini::load("app.ini"); to_string into a file, made or written over; the same
        // in a task. load, save, async_load and async_save are mixin::file_format's: a file that does not open
        // is errc::io, io_error() saying why

        // The section "" first, without a header, then every section as
        // [name] and its key = value lines, a blank line between them; a
        // value of several lines on indented lines after its key.
        // invalid_argument for what would read back otherwise
        SGCL_API string to_string() const;

        // The sections
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_API slice<const section> sections() const noexcept;

        bool contains(string_view name) const noexcept {
            return _section(name) != nullptr;
        }
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        bool contains(std::same_as<std::nullptr_t> auto) const = delete;

        bool contains(string_view name, string_view key) const noexcept {
            return _find(name, key) != nullptr;
        }
        bool contains(std::same_as<std::nullptr_t> auto, string_view) const = delete;
        bool contains(string_view, std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API optional<string> get(string_view name, string_view key) const noexcept;
        optional<string> get(std::same_as<std::nullptr_t> auto, string_view) const = delete;
        optional<string> get(string_view, std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API string get(string_view name, string_view key, const string& fallback) const noexcept;
        string get(std::same_as<std::nullptr_t> auto, string_view, const string&) const = delete;
        string get(string_view, std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // The value read as a decimal integer, a float, a boolean (true,
        // yes, on, 1 and false, no, off, 0 in any case); nullopt or the
        // fallback when there is none or it does not read
        SGCL_API optional<int64_t> get_int(string_view name, string_view key) const noexcept;
        optional<int64_t> get_int(std::same_as<std::nullptr_t> auto, string_view) const = delete;
        optional<int64_t> get_int(string_view, std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API int64_t get_int(string_view name, string_view key, int64_t fallback) const noexcept;
        int64_t get_int(std::same_as<std::nullptr_t> auto, string_view, int64_t) const = delete;
        int64_t get_int(string_view, std::same_as<std::nullptr_t> auto, int64_t) const = delete;

        SGCL_API optional<double> get_double(string_view name, string_view key) const noexcept;
        optional<double> get_double(std::same_as<std::nullptr_t> auto, string_view) const = delete;
        optional<double> get_double(string_view, std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API double get_double(string_view name, string_view key, double fallback) const noexcept;
        double get_double(std::same_as<std::nullptr_t> auto, string_view, double) const = delete;
        double get_double(string_view, std::same_as<std::nullptr_t> auto, double) const = delete;

        SGCL_API optional<bool> get_bool(string_view name, string_view key) const noexcept;
        optional<bool> get_bool(std::same_as<std::nullptr_t> auto, string_view) const = delete;
        optional<bool> get_bool(string_view, std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API bool get_bool(string_view name, string_view key, bool fallback) const noexcept;
        bool get_bool(std::same_as<std::nullptr_t> auto, string_view, bool) const = delete;
        bool get_bool(string_view, std::same_as<std::nullptr_t> auto, bool) const = delete;

        // New versions: the key set in the section (in its place, or at the
        // end; the section made at the end when there is none), the key
        // taken out, the section taken out
        SGCL_API ini set(const string& name, const string& key, const string& value) const noexcept;
        SGCL_API ini erase(string_view name, string_view key) const noexcept;
        ini erase(std::same_as<std::nullptr_t> auto, string_view) const = delete;
        ini erase(string_view, std::same_as<std::nullptr_t> auto) const = delete;
        SGCL_API ini erase(string_view name) const noexcept;
        ini erase(std::same_as<std::nullptr_t> auto) const = delete;

        // The same sections with the same entries, in the same order
        SGCL_API friend bool operator==(const ini& a, const ini& b) noexcept;

    private:
        friend class detail::IniParser;

        tracked_ptr<const void> _ptr;
        size_t _size = 0;

        SGCL_INLINE_HOT const section* _data() const noexcept {
            return static_cast<const section*>(_ptr.get());
        }

        SGCL_API const section* _section(std::string_view name) const noexcept;

        SGCL_API const member* _find(std::string_view name, std::string_view key) const noexcept;

        SGCL_API static ini _of(const vector<section>& sections) noexcept;

        SGCL_API static slice<const member> _members(const vector<member>& v) noexcept;
    };

    namespace detail {
        // configparser's white space at a line's ends and before its text,
        // Python's ASCII white space: space, tab, carriage return, form
        // feed, vertical tab, and the separators 0x1C to 0x1F
        SGCL_INLINE_HOT bool ini_blank(char c) noexcept {
            return c == ' ' || (c >= '\t' && c <= '\r' && c != '\n') || (c >= '\x1c' && c <= '\x1f');
        }

        SGCL_INLINE_HOT std::string_view ini_trim(std::string_view s) noexcept {
            while (!s.empty() && ini_blank(s.front())) {
                s.remove_prefix(1);
            }
            while (!s.empty() && ini_blank(s.back())) {
                s.remove_suffix(1);
            }
            return s;
        }

        class IniParser {
        public:
            SGCL_API IniParser(std::string_view text, const ini::options& o) noexcept;

            SGCL_API expected<ini, error> run(std::string_view text) noexcept;

        private:
            // A member staged: its key and its value as places in the text,
            // which outlives the parse (value_size Joined: a value that went
            // on over lines, _joined[value_at]); made managed once, at the end
            struct Member {
                uint32_t key_at;
                uint32_t key_size;
                uint32_t value_at;
                uint32_t value_size;
            };

            static constexpr uint32_t Joined = UINT32_MAX;

            struct Section {
                std::string_view name;   // in the text
                std::vector<Member> members;
                std::vector<bool> valueless;   // a key alone (allow_no_value): no blank line joins its value
                ViewIndex index;               // the members by their keys, views of the text
            };

            const char* _p;
            size_t _n;
            size_t _at = 0;
            const ini::options& _o;
            std::vector<Section> _sections;
            ViewIndex _index;                  // the sections by their names
            std::vector<std::string> _joined;  // the values made of several lines
            error _e;

            SGCL_INLINE_HOT std::string_view _key(const Member& m) const noexcept {
                return std::string_view(_p + m.key_at, m.key_size);
            }

            SGCL_INLINE_HOT std::string_view _value(const Member& m) const noexcept {
                return m.value_size == Joined ? std::string_view(_joined[m.value_at]) : std::string_view(_p + m.value_at, m.value_size);
            }

            SGCL_API bool _fail(errc code, size_t at, const std::string& text) noexcept;

            SGCL_API size_t _section(std::string_view name, size_t at, bool header) noexcept;

            // As configparser reads (empty_lines_in_values, the default): a
            // value goes on over a comment line, and a blank line inside it
            // is an empty line of it; blank lines at its end are dropped
            SGCL_API bool _document() noexcept;
        };
    }

    namespace detail {
        SGCL_INLINE_HOT bool ini_has_break(std::string_view s) noexcept {
            return s.find('\n') != std::string_view::npos;
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::ini) == 16);
    static_assert(alignof(sgcl::encoding::ini) == 8);
}
#endif
// ABI layout end
