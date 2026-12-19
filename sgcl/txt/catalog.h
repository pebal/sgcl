//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// A catalog of translations the way GNU gettext keeps them: a .po file
// (text, what translators edit) or a .mo file (what msgfmt compiles it to),
// each the messages of one language, looked up by the program's own text —
// the message id — with an optional context, and plural forms chosen by the
// catalog's own rule, the C expression of its Plural-Forms header.
//
//     auto pl = txt::catalog::parse_po(text).value();
//     pl.translate("Open");                       // "Otwórz"
//     pl.translate("Open", "menu");               // pgettext: the one of the menu
//     pl.translate("file", "files", 5);           // ngettext: "plików"
//
// What gettext answers is what this answers, to the byte, and libintl
// is the oracle of the tests: a message with no translation comes back as
// its id (for a plural, the id for n == 1 and the plural id otherwise); a
// plural form the translation lacks gives its first; an entry marked fuzzy, or
// with an empty first form, is not a translation (msgfmt drops both); the
// rule of a .mo that is not one is the Germanic n != 1, as libintl takes it,
// while a .po whose rule does not parse is refused, as msgfmt --check
// refuses it.
//
// Read once, then only read: a catalog is a handle of one word to an
// immutable table, shared by copies and safe to read from any number of
// threads. A translation comes back as a string held by the catalog, so
// translate allocates nothing.
namespace sgcl::inline v1::txt {
    class catalog;

    namespace detail {
        struct CatalogData;
        struct CatalogReader;
    }

    // Where a .po or .mo stopped being one, for whoever has to fix it. A .po
    // gives the line and the column from one; a .mo, which has no lines,
    // gives 0 for both.
    class SGCL_TYPE_VISIBLE catalog_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT catalog_error(size_t offset, size_t line, size_t column, const char* reason) noexcept
        : _offset(offset)
        , _line(line)
        , _column(column)
        , _reason(reason) {
        }

        // The byte the reading stopped on
        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT size_t line() const noexcept {
            return _line;
        }

        SGCL_INLINE_HOT size_t column() const noexcept {
            return _column;
        }

        // Why, in a few words
        SGCL_INLINE_HOT string message() const noexcept {
            return string(_reason);
        }

    private:
        size_t _offset;
        size_t _line;
        size_t _column;
        const char* _reason;
    };

    class catalog {
    public:
        // An empty catalog: every id comes back as it is (n == 1: the
        // id, otherwise the plural id), with the Germanic rule
        catalog() noexcept = default;

        // A .po file as gettext writes it, UTF-8 (the bytes are kept as
        // they are, whatever the header's charset): its messages, the
        // header entry, the rule of its Plural-Forms; refused where msgfmt
        // refuses: a string or escape that is not one, a keyword out of
        // place, a message defined twice, a plural without its forms, a
        // translation whose line feeds at either end are not its id's, a
        // Plural-Forms that is not a rule (msgfmt --check)
        SGCL_API static expected<catalog, catalog_error> parse_po(string_view text) noexcept;

        // A .mo file (either byte order, revision 0 or 1): its messages
        // and its header; refused when a table or a string reaches past
        // the end. A rule that is not one is the Germanic rule, as libintl
        // takes it
        SGCL_API static expected<catalog, catalog_error> parse_mo(span<const byte> data) noexcept;

        // gettext: the translation of id, or id
        SGCL_API string translate(const string& id) const noexcept;

        // pgettext: the translation of id in a context ("menu"), or id
        SGCL_API string translate(const string& id, string_view context) const noexcept;

        // ngettext: the form of n of id's translation (its first when it
        // has no such form); with none, id when n is 1 and plural_id
        // otherwise
        SGCL_API string translate(const string& id, const string& plural_id, uint64_t n) const noexcept;

        // npgettext: the same in a context
        SGCL_API string translate(const string& id, const string& plural_id, uint64_t n,
                         string_view context) const noexcept;

        // Whether id, with no context or in a context, has a translation
        // here
        SGCL_API bool contains(string_view id) const noexcept;

        SGCL_API bool contains(string_view id, string_view context) const noexcept;

        // The messages with a translation, the header not counted
        SGCL_API size_t size() const noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size() == 0;
        }

        // A field of the header entry ("Language", "Plural-Forms",
        // "Content-Type"), its name in any case, the value without its
        // surrounding blanks; empty when there is no such field
        SGCL_API string header(string_view field) const noexcept;

        // nplurals of the rule (2 without one)
        SGCL_API uint32_t plural_forms() const noexcept;

        // The form the rule gives n (0 past nplurals or on a division by
        // zero)
        SGCL_API uint32_t plural_index(uint64_t n) const noexcept;

        // The catalog as msgfmt writes it: a .mo of revision 0 in the
        // byte order of this machine, the messages sorted by id, with
        // gettext's hash table
        SGCL_API vector<byte> to_mo() const noexcept;

        // The same catalog: a copy of it, not another of the same
        // content (RULES 4 "Shape of types")
        SGCL_INLINE_HOT friend bool operator==(const catalog& a, const catalog& b) noexcept {
            return a._data == b._data;
        }

    private:
        static constexpr uint32_t NotFound = UINT32_MAX;

        tracked_ptr<const detail::CatalogData> _data;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT catalog(sgcl::detail::FromWord, const tracked_ptr<const detail::CatalogData>& w) noexcept
        : _data(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::CatalogData>& _handle_word() noexcept {
            return _data;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::CatalogData>& _handle_word() const noexcept {
            return _data;
        }

        SGCL_INLINE_HOT explicit catalog(tracked_ptr<const detail::CatalogData> d) noexcept
        : _data(std::move(d)) {
        }

        friend struct detail::CatalogReader;

        // id_hash is string::hash_of(id): a kept string's cached hash, or
        // the view's computed for the call
        SGCL_API static uint32_t _find(const detail::CatalogData& d, std::string_view id, size_t id_hash,
                              std::string_view context, bool has_context) noexcept;

        SGCL_API string _plural(const string& id, const string& plural_id, uint64_t n, std::string_view context,
                       bool has_context) const noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::catalog_error) == 32);
    static_assert(alignof(sgcl::txt::catalog_error) == 8);
    static_assert(sizeof(sgcl::txt::catalog) == 8);
    static_assert(alignof(sgcl::txt::catalog) == 8);
}
#endif
// ABI layout end
