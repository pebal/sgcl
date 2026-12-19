//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/core/duration.h>
#include <sgcl/time/date.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap {
    class criteria;

    namespace detail {
        struct CriteriaAccess {
            static const string& text(const criteria& c) noexcept;
        };

        // A string argument inside the criteria's text: between two NUL
        // bytes (a NUL cannot be searched for, RFC 9051 §4.3), so that the
        // client writes it as its connection allows (quoted, a literal, a
        // literal after CHARSET UTF-8)
        SGCL_API void put_argument(std::string& out, std::string_view s);
    }

    // What a search looks for (RFC 9051 §6.4.4): a search key, or keys
    // combined with &&, || and !. A value: made by the static functions,
    // `imap::criteria::unseen() && imap::criteria::from("alice")`; the
    // default is every message. The strings are searched as substrings,
    // in any case, as the server matches them.
    class criteria {
    public:
        // Every message (ALL)
        criteria() noexcept = default;

        // --- flags ---
        SGCL_INLINE_HOT static criteria all() noexcept {
            return criteria();
        }

        SGCL_INLINE_HOT static criteria seen() noexcept {
            return _key("SEEN");
        }

        SGCL_INLINE_HOT static criteria unseen() noexcept {
            return _key("UNSEEN");
        }

        SGCL_INLINE_HOT static criteria answered() noexcept {
            return _key("ANSWERED");
        }

        SGCL_INLINE_HOT static criteria unanswered() noexcept {
            return _key("UNANSWERED");
        }

        SGCL_INLINE_HOT static criteria flagged() noexcept {
            return _key("FLAGGED");
        }

        SGCL_INLINE_HOT static criteria unflagged() noexcept {
            return _key("UNFLAGGED");
        }

        SGCL_INLINE_HOT static criteria deleted() noexcept {
            return _key("DELETED");
        }

        SGCL_INLINE_HOT static criteria undeleted() noexcept {
            return _key("UNDELETED");
        }

        SGCL_INLINE_HOT static criteria draft() noexcept {
            return _key("DRAFT");
        }

        SGCL_INLINE_HOT static criteria undraft() noexcept {
            return _key("UNDRAFT");
        }

        // A keyword set ("$Forwarded"), or not set
        SGCL_INLINE_HOT static criteria keyword(string_view k) noexcept {
            return _key_atom("KEYWORD", k);
        }

        SGCL_INLINE_HOT static criteria unkeyword(string_view k) noexcept {
            return _key_atom("UNKEYWORD", k);
        }

        // --- the header and the text ---
        SGCL_INLINE_HOT static criteria from(string_view s) noexcept {
            return _key_string("FROM", s);
        }

        SGCL_INLINE_HOT static criteria to(string_view s) noexcept {
            return _key_string("TO", s);
        }

        SGCL_INLINE_HOT static criteria cc(string_view s) noexcept {
            return _key_string("CC", s);
        }

        SGCL_INLINE_HOT static criteria bcc(string_view s) noexcept {
            return _key_string("BCC", s);
        }

        SGCL_INLINE_HOT static criteria subject(string_view s) noexcept {
            return _key_string("SUBJECT", s);
        }

        // The body, the text after the header
        SGCL_INLINE_HOT static criteria body(string_view s) noexcept {
            return _key_string("BODY", s);
        }

        // The header or the body
        SGCL_INLINE_HOT static criteria text(string_view s) noexcept {
            return _key_string("TEXT", s);
        }

        // A field of the header holding the value; an empty value: any
        // message with the field
        SGCL_API static criteria header(string_view field, string_view value) noexcept;

        // --- dates (of the day, the time and zone left out, RFC 9051) ---
        // INTERNALDATE: received before, on, since (on or after) the day
        SGCL_INLINE_HOT static criteria before(const time::date& d) noexcept {
            return _key_date("BEFORE", d);
        }

        SGCL_INLINE_HOT static criteria on(const time::date& d) noexcept {
            return _key_date("ON", d);
        }

        SGCL_INLINE_HOT static criteria since(const time::date& d) noexcept {
            return _key_date("SINCE", d);
        }

        // The Date: field of the header
        SGCL_INLINE_HOT static criteria sent_before(const time::date& d) noexcept {
            return _key_date("SENTBEFORE", d);
        }

        SGCL_INLINE_HOT static criteria sent_on(const time::date& d) noexcept {
            return _key_date("SENTON", d);
        }

        SGCL_INLINE_HOT static criteria sent_since(const time::date& d) noexcept {
            return _key_date("SENTSINCE", d);
        }

        // Received more (less) than the time ago (WITHIN, RFC 5032)
        SGCL_INLINE_HOT static criteria older(duration d) noexcept {
            return _key_number("OLDER", uint64_t(d.seconds() > 0 ? d.seconds() : 1));
        }

        SGCL_INLINE_HOT static criteria younger(duration d) noexcept {
            return _key_number("YOUNGER", uint64_t(d.seconds() > 0 ? d.seconds() : 1));
        }

        // --- size, numbers ---
        // RFC822.SIZE over (under) the octets
        SGCL_INLINE_HOT static criteria larger(uint64_t octets) noexcept {
            return _key_number("LARGER", octets);
        }

        SGCL_INLINE_HOT static criteria smaller(uint64_t octets) noexcept {
            return _key_number("SMALLER", octets);
        }

        // The UIDs of the set
        SGCL_INLINE_HOT static criteria uid(const sequence_set& s) noexcept {
            return criteria(string("UID " + std::string(s.to_string().as_string_view())), true);
        }

        // The message numbers of the set
        SGCL_INLINE_HOT static criteria numbers(const sequence_set& s) noexcept {
            return criteria(s.to_string(), true);
        }

        // A mod-sequence at or past n (CONDSTORE, RFC 7162)
        SGCL_INLINE_HOT static criteria modseq(uint64_t n) noexcept {
            return _key_number("MODSEQ", n);
        }

        // --- combinations ---
        // Both
        SGCL_API friend criteria operator&&(const criteria& a, const criteria& b) noexcept;

        // Either
        friend criteria operator||(const criteria& a, const criteria& b) noexcept {
            return criteria("OR " + a._single_text() + " " + b._single_text(), true);
        }

        // Not
        friend criteria operator!(const criteria& a) noexcept {
            return criteria("NOT " + a._single_text(), true);
        }

        // The search keys as the command writes them, strings quoted
        // ("UNSEEN FROM \"alice\"")
        SGCL_API string to_string() const noexcept;

    private:
        friend struct detail::CriteriaAccess;

        SGCL_INLINE_HOT criteria(const string& text, bool single) noexcept
        : _text(text)
        , _single(single) {
        }

        SGCL_INLINE_HOT static criteria _key(const char* k) noexcept {
            return criteria(string(k), true);
        }

        SGCL_API static criteria _key_string(const char* k, string_view s) noexcept;

        SGCL_API static criteria _key_atom(const char* k, string_view s) noexcept;

        SGCL_API static criteria _key_number(const char* k, uint64_t n) noexcept;

        SGCL_API static criteria _key_date(const char* k, const time::date& d) noexcept;

        SGCL_API string _single_text() const noexcept;

        string _text;          // empty: ALL
        bool _single = true;   // one search key (NOT and OR take it as it is)
    };

    namespace detail {
        SGCL_INLINE_HOT const string& CriteriaAccess::text(const criteria& c) noexcept {
            return c._text;
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::imap::criteria) == 16);
    static_assert(alignof(sgcl::net::imap::criteria) == 8);
}
#endif
// ABI layout end
