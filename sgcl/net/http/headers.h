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
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/field_map.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        using namespace sgcl::detail;

        // tchar of RFC 9110 §5.6.2: the characters of a token (a method,
        // a field name, a coding)
        SGCL_INLINE_HOT constexpr bool token_char(uint8_t c) noexcept {
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                return true;
            }
            switch (c) {
                case '!': case '#': case '$': case '%': case '&': case '\'': case '*': case '+':
                case '-': case '.': case '^': case '_': case '`': case '|': case '~':
                    return true;
                default:
                    return false;
            }
        }

        inline constexpr bool is_token(string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            for (char c : s) {
                if (!token_char(uint8_t(c))) {
                    return false;
                }
            }
            return true;
        }

        SGCL_INLINE_HOT constexpr char ascii_lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }

        inline constexpr bool iequal(string_view a, string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (ascii_lower(a[i]) != ascii_lower(b[i])) {
                    return false;
                }
            }
            return true;
        }

        // OWS (SP and HTAB) off both ends
        inline constexpr string_view trim_ows(string_view s) noexcept {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
                s.remove_prefix(1);
            }
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
                s.remove_suffix(1);
            }
            return s;
        }

        // A byte a field value may hold (RFC 9110 §5.5): a visible
        // character, a space, a tab or obs-text; never CR, LF, NUL or
        // another control, so that a value cannot end its line and start
        // another (request and response splitting, obs-fold)
        SGCL_INLINE_HOT constexpr bool field_value_char(uint8_t c) noexcept {
            return c == '\t' || (c >= 0x20 && c != 0x7F);
        }

        // The name and the value as a program gave them, the bytes that
        // are not printable shown as \xHH: a message naming a field must
        // not carry the line break that made it wrong into a log
        SGCL_API std::string printable(string_view s) noexcept;

        struct HeadersAccess;
    }

    // The fields of a head: a list of (name, value) in the order of the
    // wire, a name as often as it comes (Set-Cookie). Names are compared
    // without regard to ASCII case and kept as they were written: no
    // canonical form ("content-type" is not turned into "Content-Type",
    // which would cost a string a field, and HTTP/2 writes them lower case
    // anyway). A lookup walks the list; a head is a handful of fields and
    // its size is bounded by the server's limit, so there is no hash to be
    // steered by whoever sends it.
    //
    // The fields of a parsed head are slices of the one string the head
    // was copied into: nothing is allocated a field. get() makes the
    // string it returns.
    //
    // A name and a value are kept as the program gives them. What is
    // written is checked where it is written: a name that is not a token
    // of RFC 9110, or a value with CR, LF, NUL or another control, makes
    // the client's send an error (std::errc::invalid_argument, the field
    // named) before a byte is sent, and a handler's response a 500 (see
    // response_writer), since values often come from users and neither a
    // split message nor an exception in the path of a request will do.
    class headers
    : public net::mixin::field_map<headers> {
    public:
        using families = sgcl::families<net::family::field_map>;

        headers() noexcept = default;

        // The first value of the name, or "" when there is none (contains()
        // tells the two apart). The lookups read the name where it lies, a
        // view (DESIGN 973): a literal, a string, a piece of one, a
        // std::string; what keeps a name (set, add) takes the string
        SGCL_API string get(string_view name) const noexcept;

        // Every value of the name, in their order (Set-Cookie)
        SGCL_API vector<string> get_all(string_view name) const noexcept;

        SGCL_API bool contains(string_view name) const noexcept;

        // The value in the place of the first field of the name, the
        // others of the name gone; a field at the end when there was none
        // (in place: the fields kept moved down over the ones dropped, no
        // list made)
        SGCL_API headers& set(const string& name, const string& value) noexcept;

        // A field at the end
        SGCL_INLINE_HOT headers& add(const string& name, const string& value) noexcept {
            _push(Field(name.as_slice(), value.as_slice()));
            return *this;
        }

        // Every field of the name
        SGCL_API headers& erase(string_view name) noexcept;

        // The first value of the name as a date of HTTP (RFC 9110 §5.6.7:
        // IMF-fixdate, and the obsolete RFC 850 and asctime forms a
        // recipient must take), in UTC; nullopt when there is none or it is
        // not a date (Last-Modified, If-Modified-Since, Expires, Date)
        SGCL_API optional<time::datetime> date(string_view name) const noexcept;

        // The instant as IMF-fixdate, always GMT: "Sun, 06 Nov 1994 08:49:37 GMT"
        SGCL_INLINE_HOT headers& set_date(const string& name, const time::datetime& t) noexcept {
            return set(name, t.format(time::http));
        }

        // empty(): mixin::field_map
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _fields.size();
        }

        // The fields in their order, each a pair<string, string> made as
        // it is reached
        class iterator {
        public:
            using value_type = pair<string, string>;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::input_iterator_tag;

            iterator() noexcept = default;

            SGCL_INLINE_HOT value_type operator*() const noexcept {
                return value_type(string(_at->first), string(_at->second));
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                ++_at;
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                auto was = *this;
                ++_at;
                return was;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._at == b._at;
            }

        private:
            friend class headers;
            using Base = const pair<string_slice, string_slice>*;

            SGCL_INLINE_HOT explicit iterator(Base at) noexcept
            : _at(at) {
            }

            Base _at = nullptr;
        };

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(_fields.data());
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(_fields.data() + _fields.size());
        }

    private:
        friend struct detail::HeadersAccess;
        using Field = pair<string_slice, string_slice>;

        // A field appended: room for eight at the first (a response's
        // fields, set one at a time, grew by 1, 2, 4, 8)
        SGCL_INLINE_HOT void _push(Field f) noexcept {
            if (_fields.capacity() == 0) {
                _fields.reserve(8);
            }
            _fields.push_back(std::move(f));
        }

        vector<Field> _fields;
    };

    namespace detail {
        // What the library reads a head by without making a string a field
        struct HeadersAccess {
            using Field = pair<string_slice, string_slice>;

            SGCL_INLINE_HOT static vector<Field>& fields(headers& h) noexcept {
                return h._fields;
            }

            SGCL_INLINE_HOT static const vector<Field>& fields(const headers& h) noexcept {
                return h._fields;
            }

            // The first value of the name as a view (valid while h is)
            SGCL_API static optional<string_view> find(const headers& h, string_view name) noexcept;

            SGCL_API static size_t count(const headers& h, string_view name) noexcept;

            // Whether a list-valued field (Connection, Transfer-Encoding)
            // holds the token, in any of its fields, ASCII case aside
            SGCL_API static bool has_token(const headers& h, string_view name, string_view token) noexcept;

            // A field the library itself adds, its name trusted
            SGCL_INLINE_HOT static void add(headers& h, const string_slice& name, const string_slice& value) noexcept {
                h._fields.push_back(Field(name, value));
            }
        };

        // What makes the fields unfit to be written, "invalid header name:
        // Bad Name" or "invalid header value: X-Foo"; nullopt when every
        // name is a token and no value holds a byte a field may not
        SGCL_API optional<string> invalid_field(const headers& h);

        // Vary naming the field (a token), added unless a Vary field names
        // it already or is "*" (RFC 9110 §12.5.5): a handler's own Vary, or
        // another middleware's, is not repeated
        SGCL_API void add_vary(headers& h, string_view name) noexcept;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::headers) == 24);
    static_assert(alignof(sgcl::net::http::headers) == 8);
    static_assert(sizeof(sgcl::net::http::headers::iterator) == 8);
    static_assert(alignof(sgcl::net::http::headers::iterator) == 8);
}
#endif
// ABI layout end
