//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct VcardNode;
        struct VcardAccess;
    }

    // One vCard (RFC 6350, 4.0; 3.0 of RFC 2426 read as well): its
    // properties in order, groups and parameters kept. Immutable, one word
    // shared by copying. Read by parse (one card) and parse_all (an address
    // book), written by to_string.
    class vcard
    : public mixin::file_format<vcard> {
    public:
        using families = sgcl::families<encoding::family::file_format>;
        using error = encoding::error;
        using property = content_line;

        // What a parse accepts
        struct options {
            size_t max_size = size_t(64) << 20;   // the text's bytes
        };

        // A card of VERSION:4.0 alone
        SGCL_API vcard() noexcept;

        // A text of exactly one card
        SGCL_API static expected<vcard, error> parse(string_view text) noexcept;
        SGCL_API static expected<vcard, error> parse(string_view text, const options& o) noexcept;
        SGCL_API static expected<vcard, error> parse(const io::reader& in);
        SGCL_API static expected<vcard, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<vcard, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<vcard, error>> async_parse(io::reader in, options o) noexcept;

        // Every card of a text: an address book
        SGCL_API static expected<vector<vcard>, error> parse_all(string_view text) noexcept;
        SGCL_API static expected<vector<vcard>, error> parse_all(string_view text, const options& o) noexcept;

        // The card of a file: vcard::load("card.vcf"); to_string into a file, made or written over; the same
        // in a task. load, save, async_load and async_save are mixin::file_format's: a file that does not open
        // is errc::io, io_error() saying why. Every card of a file: load_all
        SGCL_API static expected<vector<vcard>, error> load_all(string_view path);

        // BEGIN:VCARD, VERSION first, the other properties in order,
        // END:VCARD, each line folded at 75 octets and ended by CRLF
        SGCL_API string to_string() const;

        // VERSION's value: "4.0", "3.0"; empty without one
        SGCL_API string version() const noexcept;

        // FN's text: the name to show
        string formatted_name() const noexcept;

        slice<const property> properties() const noexcept;

        // The first property of the name (in any case), every one
        SGCL_API optional<property> property_of(string_view name) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        optional<property> property_of(std::same_as<std::nullptr_t> auto) const = delete;
        SGCL_API vector<property> properties_of(string_view name) const noexcept;
        vector<property> properties_of(std::same_as<std::nullptr_t> auto) const = delete;

        // The first property's text() (FN, ORG, NOTE), or the fallback
        SGCL_API string text(string_view name, const string& fallback) const noexcept;
        string text(std::same_as<std::nullptr_t> auto, const string&) const = delete;

        // New versions: a property added at the end, every property of a
        // line's name replaced by it, every property of a name taken out
        SGCL_API vcard add(const property& p) const noexcept;
        SGCL_API vcard set(const property& p) const noexcept;
        SGCL_API vcard erase(string_view name) const noexcept;
        vcard erase(std::same_as<std::nullptr_t> auto) const = delete;

        // The same properties in the same order
        friend bool operator==(const vcard& a, const vcard& b) noexcept;

    private:
        friend struct detail::VcardAccess;

        tracked_ptr<const detail::VcardNode> _node;

        const detail::VcardNode& _n() const noexcept;
    };

    namespace detail {
        struct VcardNode {
            // the lines' vector's buffer taken over, the elements dying with
            // it: a slice properties() gave outlives the card
            // (detail::VectorRelease, DESIGN 1069)
            slice<const content_line> properties;
        };

        struct VcardAccess {
            SGCL_API static vcard make(vector<content_line> properties) noexcept;
        };
    }

    // rules-lint: ok never empty: every constructor makes the state, the default one in src/encoding/vcard.cpp, and a move copies the word (H3 cannot see that body)
    inline const detail::VcardNode& vcard::_n() const noexcept {
        return *_node;
    }

    inline slice<const vcard::property> vcard::properties() const noexcept {
        return _n().properties;   // the buffer's: the properties live as long as the slice
    }

    inline string vcard::formatted_name() const noexcept {
        return text("FN", string());
    }

    SGCL_API bool operator==(const vcard& a, const vcard& b) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::vcard) == 8);
    static_assert(alignof(sgcl::encoding::vcard) == 8);
}
#endif
// ABI layout end
