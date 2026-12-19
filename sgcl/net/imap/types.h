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
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/error.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap {
    // The system flags (RFC 9051 §2.3.2), as a message's flags hold them:
    // `m.has_flag(imap::flag::seen)`, `c.add_flags(uids, {imap::flag::deleted})`
    namespace flag {
        inline constexpr char seen[] = "\\Seen";
        inline constexpr char answered[] = "\\Answered";
        inline constexpr char flagged[] = "\\Flagged";
        inline constexpr char deleted[] = "\\Deleted";
        inline constexpr char draft[] = "\\Draft";
        inline constexpr char recent[] = "\\Recent";   // IMAP4rev1's, read only
    }

    // The attributes of a special-use mailbox (RFC 6154), as a LIST entry
    // holds them and create() takes one
    namespace special_use {
        inline constexpr char all[] = "\\All";
        inline constexpr char archive[] = "\\Archive";
        inline constexpr char drafts[] = "\\Drafts";
        inline constexpr char flagged[] = "\\Flagged";
        inline constexpr char junk[] = "\\Junk";
        inline constexpr char sent[] = "\\Sent";
        inline constexpr char trash[] = "\\Trash";
    }

    class sequence_set;

    namespace detail {
        class Lexer;   // src/net/imap/detail/syntax.h (the library's alone)

        struct SequenceAccess {
            static bool read(sequence_set& s, Lexer& x);
        };
    }

    // "*" in a sequence set: the largest number in use (the last message,
    // the highest UID)
    inline constexpr uint32_t last = 0;

    // A set of message numbers or UIDs (RFC 9051 §9 sequence-set): ranges,
    // "1:4,7,10:*", kept as written (ranges in their order, "*" as
    // imap::last). A value: a copy is the same set. Made from a number, a
    // range, a list of numbers (search() gives one), or the text.
    class sequence_set {
    public:
        // An empty set
        sequence_set() noexcept = default;

        // One number
        SGCL_INLINE_HOT sequence_set(uint32_t n) noexcept {
            add(n);
        }

        // first:last ("*" as imap::last at either end)
        SGCL_INLINE_HOT sequence_set(uint32_t first, uint32_t last) noexcept {
            add(first, last);
        }

        // Every number of the list, consecutive ones joined into ranges
        SGCL_API sequence_set(const vector<uint32_t>& numbers) noexcept;

        // The text "1:4,7,10:*" (or "$", the saved search result, RFC
        // 5182); invalid_argument for one that is not
        SGCL_API explicit sequence_set(string_view text);

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit sequence_set(const char (&text)[N])
        : sequence_set(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text: refused, never read at address 0 (a
        // string_view takes one in C++20). A template, so that a literal 0
        // stays the number it was (imap::last), not a tie with nullptr_t
        template<std::same_as<std::nullptr_t> N>
        sequence_set(N) = delete;

        // The text read, or nullopt
        static optional<sequence_set> parse(string_view text) noexcept {
            return _parse(text);
        }

        // Every message: "1:*"
        SGCL_INLINE_HOT static sequence_set all() noexcept {
            return sequence_set(1, last);
        }

        // "$": the result a search saved (SEARCHRES, RFC 5182)
        SGCL_INLINE_HOT static sequence_set saved() noexcept {
            sequence_set s;
            s._saved = true;
            return s;
        }

        // A number or a range added at the end
        SGCL_INLINE_HOT void add(uint32_t n) noexcept {
            add(n, n);
        }

        SGCL_API void add(uint32_t first, uint32_t last) noexcept;

        // Whether n is in the set, "*" standing for largest
        SGCL_API bool contains(uint32_t n, uint32_t largest = UINT32_MAX) const noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _ranges.empty() && !_saved;
        }

        // Whether it is "$"
        SGCL_INLINE_HOT bool is_saved() const noexcept {
            return _saved;
        }

        // The numbers, in ascending order without repeats, "*" standing for
        // largest; those past largest left out. The ranges are sorted and
        // joined first: the result is at most `largest` numbers, however
        // many ranges repeat them, and each is made once
        SGCL_API vector<uint32_t> expand(uint32_t largest) const noexcept;

        // The text, "1:4,7,10:*"; empty for an empty set
        SGCL_API string to_string() const noexcept;

        // The ranges as pairs (imap::last for "*"), in their order
        SGCL_API vector<pair<uint32_t, uint32_t>> ranges() const noexcept;

        SGCL_API friend bool operator==(const sequence_set& a, const sequence_set& b) noexcept;

    private:
        friend struct detail::SequenceAccess;
        friend struct copy_result;   // destination_of walks the ranges without a copy of them

        struct Range {
            uint32_t first;
            uint32_t last;
        };

        SGCL_API static optional<sequence_set> _parse(std::string_view text) noexcept;

        SGCL_API static void _put(std::string& out, uint32_t n);

        // The set at the lexer's position: number or "*", ":" and another,
        // "," between them
        SGCL_API bool _read(detail::Lexer& x);

        SGCL_API static bool _one(detail::Lexer& x, uint32_t& n);

        vector<Range> _ranges;
        bool _saved = false;
    };

    namespace detail {
        SGCL_INLINE_HOT bool SequenceAccess::read(sequence_set& s, Lexer& x) {
            return s._read(x);
        }
    }

    // An address of an envelope (RFC 9051 §7.5.2): the display name, the
    // mailbox (the part before "@") and the host. Encoded words in the
    // name (RFC 2047) are decoded by the client.
    struct address {
        string name;
        string mailbox;
        string host;

        // "mailbox@host"; the mailbox alone for one without a host
        SGCL_API string email() const noexcept;
    };

    // The envelope of a message (RFC 9051 §7.5.2): its fields as the
    // server parsed them. The date and the ids are as written; the subject
    // and the names are decoded from RFC 2047 by the client. Groups are
    // flattened into their members.
    struct envelope {
        string date;
        string subject;
        vector<address> from;
        vector<address> sender;
        vector<address> reply_to;
        vector<address> to;
        vector<address> cc;
        vector<address> bcc;
        string in_reply_to;
        string message_id;
    };

    // The MIME structure of a message (BODYSTRUCTURE, RFC 9051 §7.5.2): a
    // part with its type, its parameters and its size, and the parts of a
    // multipart; a message/rfc822 part has the envelope of the message it
    // holds and that message's structure as its one part. part is the
    // section number to fetch it by ("1", "2.1"; empty for the message
    // itself). Types and subtypes in lower case.
    struct body_structure {
        string type;                                // "text", "multipart", "message", "image" ...
        string subtype;                             // "plain", "mixed", "rfc822" ...
        vector<pair<string, string>> parameters;    // the parameters of Content-Type, names in lower case
        string id;                                  // Content-ID
        string description;                         // Content-Description
        string encoding;                            // Content-Transfer-Encoding, lower case ("7bit", "base64")
        uint64_t size = 0;                          // the octets of the body as it is encoded
        uint64_t lines = 0;                         // text/* and message/rfc822: the lines of the body
        string md5;                                 // Content-MD5
        string disposition;                         // Content-Disposition, lower case ("attachment", "inline")
        vector<pair<string, string>> disposition_parameters;
        vector<string> language;                    // Content-Language
        string location;                            // Content-Location
        vector<body_structure> parts;               // a multipart's parts; a message/rfc822's message
        optional<imap::envelope> envelope;          // a message/rfc822's
        string part;                                // the section number: "1.2"; empty for the whole message

        // A parameter of Content-Type ("charset", "boundary", "name"),
        // the name in any case; empty when there is none
        SGCL_API string parameter(string_view name) const noexcept;

        SGCL_INLINE_HOT bool is_multipart() const noexcept {
            return type == "multipart";
        }

        // The file name of an attachment: the disposition's "filename",
        // else the type's "name"; empty when neither
        SGCL_API string filename() const noexcept;
    };

    // A message as FETCH gave it: the items asked for (the UID always),
    // the rest left at their defaults
    struct message {
        uint32_t seq = 0;                                   // the message sequence number
        uint32_t uid = 0;
        vector<string> flags;                               // "\\Seen", "$Forwarded" ...
        optional<time::datetime> internal_date;             // INTERNALDATE: when the server received it
        uint64_t size = 0;                                  // RFC822.SIZE
        uint64_t modseq = 0;                                // MODSEQ (CONDSTORE)
        optional<imap::envelope> envelope;
        optional<imap::body_structure> body_structure;
        vector<pair<string, string>> sections;              // BODY[section] and BINARY[section]: the section ("", "HEADER", "1.2") and its bytes
        vector<pair<string, uint64_t>> binary_sizes;        // BINARY.SIZE[section]

        // The bytes of a section fetched ("" the whole message, "HEADER",
        // "TEXT", "1.2"); nullopt for one not fetched
        SGCL_API optional<string> section(string_view part) const noexcept;

        // The whole message ("" fetched); empty when it was not
        SGCL_API string text() const noexcept;

        // The whole message ("" fetched) parsed by encoding::email: its
        // header, text, HTML and attachments; a message whose whole was
        // not fetched parses as an empty one, without fields or text
        expected<encoding::email, encoding::error> email() const {
            return encoding::email::parse(text());
        }

        expected<encoding::email, encoding::error> email(const encoding::email::limits& l) const {
            return encoding::email::parse(text(), l);
        }

        SGCL_API bool has_flag(string_view f) const noexcept;
    };

    // What STATUS tells of a mailbox (RFC 9051 §6.3.11, CONDSTORE's
    // HIGHESTMODSEQ, RFC 8438's SIZE): the items asked for; the rest 0
    struct status {
        uint32_t messages = 0;
        uint32_t recent = 0;            // IMAP4rev1's
        uint32_t uid_next = 0;
        uint32_t uid_validity = 0;
        uint32_t unseen = 0;
        uint32_t deleted = 0;
        uint64_t size = 0;              // the octets of every message together
        uint64_t highest_modseq = 0;
    };

    // A mailbox as LIST gave it (RFC 9051 §7.3.1): its name in UTF-8, the
    // hierarchy delimiter, the attributes ("\\HasChildren", "\\Noselect",
    // "\\Subscribed", "\\Sent" ...) and, for LIST-STATUS, its status. A
    // backend gives its mailboxes as list entries too.
    struct list_entry {
        string name;
        char delimiter = '/';           // 0 for a flat namespace
        vector<string> attributes;
        optional<imap::status> status;

        SGCL_API bool has_attribute(string_view a) const noexcept;
    };

    // What SELECT or EXAMINE said of the mailbox opened (RFC 9051
    // §6.3.2): the counts, the UIDs, the flags; with QRESYNC (RFC 7162
    // §3.2.5) the UIDs expunged since the state given and the messages
    // changed since
    struct selected {
        string name;
        bool read_only = false;
        uint32_t exists = 0;
        uint32_t recent = 0;            // IMAP4rev1's
        uint32_t uid_validity = 0;
        uint32_t uid_next = 0;
        uint32_t first_unseen = 0;      // IMAP4rev1's UNSEEN: the number of the first unseen message
        uint64_t highest_modseq = 0;    // 0: the mailbox keeps no mod-sequences (NOMODSEQ)
        vector<string> flags;
        vector<string> permanent_flags; // "\\*": new keywords may be made
        sequence_set vanished;          // QRESYNC: the UIDs expunged since
        vector<message> changed;        // QRESYNC: the messages changed since (UID, FLAGS, MODSEQ)
    };

    // What the server answered a COPY or MOVE (UIDPLUS's COPYUID, RFC
    // 4315): the destination's UIDVALIDITY and the two sets of UIDs as the
    // server wrote them, ranges kept (DESIGN 596): the n-th UID of source,
    // its ranges in their order and each ascending, became the n-th of
    // destination; empty when the server gave none
    struct copy_result {
        uint32_t uid_validity = 0;
        sequence_set source;
        sequence_set destination;

        // The UID the message of source UID `uid` got: its place in
        // source (the first, if source names it twice) taken in
        // destination, found on the ranges, nothing expanded; nullopt for
        // a UID source does not name, or a pair the sets do not hold (a
        // "*" or "$" in a set made by the program, a destination too short)
        SGCL_API optional<uint32_t> destination_of(uint32_t uid) const noexcept;
    };

    // A quota root's resources (RFC 9208): what is used and the limit, the
    // storage in KiB; a limit of 0 is none
    struct quota {
        string root;
        uint64_t storage_used = 0;      // KiB
        uint64_t storage_limit = 0;
        uint64_t messages_used = 0;
        uint64_t messages_limit = 0;
    };

    // One namespace (RFC 2342): its prefix and delimiter
    struct namespace_entry {
        string prefix;
        char delimiter = '/';
    };

    // The namespaces of the server: the user's own, other users', shared
    struct namespaces {
        vector<namespace_entry> personal;
        vector<namespace_entry> other_users;
        vector<namespace_entry> shared;
    };

    // What happened in the selected mailbox while the client was not
    // asking: a message arrived (exists, the new count), one was expunged
    // (expunge: its number, the numbers after it moving down), UIDs vanished
    // (QRESYNC), a message's flags changed (fetch: its number, UID when the
    // server sent it, flags, modseq), the mailbox's flags changed, the
    // server's alert, the server's goodbye
    struct update {
        enum class kind : uint8_t { exists, recent, expunge, vanished, fetch, flags, alert, bye };

        update::kind kind = kind::exists;
        uint32_t number = 0;            // exists, recent: the count; expunge, fetch: the message's number
        uint32_t uid = 0;               // fetch: when sent
        vector<string> flags;           // fetch, flags
        uint64_t modseq = 0;            // fetch: when sent
        sequence_set uids;              // vanished
        string text;                    // alert, bye
    };

    // A thread (THREAD, RFC 5256): a message (its UID; 0 for a missing
    // parent the algorithm put in) and the threads under it
    struct thread {
        uint32_t uid = 0;
        vector<thread> children;
    };

    // The data a backend gives of a message: its UID, flags, mod-sequence,
    // when it was received and its size (the server keeps them while the
    // mailbox is open). An append or a copy also gives the mailbox's
    // revision just before and just after it, read under the lock the
    // change held (every message of one copy the same): the server takes
    // the change in without reading the mailbox again when nothing else
    // came between. 0 and 0 in open's contents, and from a backend without
    // revisions; an `after` of 0: read the mailbox again
    struct stored_message {
        uint32_t uid = 0;
        vector<string> flags;
        uint64_t modseq = 1;
        time::datetime internal_date;
        uint64_t size = 0;
        uint64_t revision_before = 0;
        uint64_t revision_after = 0;
        uint32_t uid_validity = 0;   // append, copy: the UIDVALIDITY of the mailbox it went into (0: not given)
    };

    // What a backend's store or expunge gives back: the mod-sequence of
    // the change, and the mailbox's revision just before and just after
    // it, read under the lock the change held (as stored_message's).
    // `return change_result{modseq, before, after};`, or a plain
    // mod-sequence from a backend without revisions
    struct change_result {
        uint64_t modseq = 0;
        uint64_t revision_before = 0;
        uint64_t revision_after = 0;
    };

    // A mailbox as a backend opens it: UIDVALIDITY, the next UID, the
    // highest mod-sequence and the messages in ascending order of UID
    struct mailbox_contents {
        uint32_t uid_validity = 1;
        uint32_t uid_next = 1;
        uint64_t highest_modseq = 1;
        vector<stored_message> messages;
    };

    // The new flags of a message, as the server asks a backend to store
    // them
    struct flag_update {
        uint32_t uid = 0;
        vector<string> flags;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::imap::sequence_set) == 32);
    static_assert(alignof(sgcl::net::imap::sequence_set) == 8);
    static_assert(sizeof(sgcl::net::imap::address) == 24);
    static_assert(alignof(sgcl::net::imap::address) == 8);
    static_assert(sizeof(sgcl::net::imap::envelope) == 176);
    static_assert(alignof(sgcl::net::imap::envelope) == 8);
    static_assert(sizeof(sgcl::net::imap::body_structure) == 368);
    static_assert(alignof(sgcl::net::imap::body_structure) == 8);
    static_assert(sizeof(sgcl::net::imap::message) == 680);
    static_assert(alignof(sgcl::net::imap::message) == 8);
    static_assert(sizeof(sgcl::net::imap::status) == 40);
    static_assert(alignof(sgcl::net::imap::status) == 8);
    static_assert(sizeof(sgcl::net::imap::list_entry) == 88);
    static_assert(alignof(sgcl::net::imap::list_entry) == 8);
    static_assert(sizeof(sgcl::net::imap::selected) == 144);
    static_assert(alignof(sgcl::net::imap::selected) == 8);
    static_assert(sizeof(sgcl::net::imap::copy_result) == 72);
    static_assert(alignof(sgcl::net::imap::copy_result) == 8);
    static_assert(sizeof(sgcl::net::imap::quota) == 40);
    static_assert(alignof(sgcl::net::imap::quota) == 8);
    static_assert(sizeof(sgcl::net::imap::namespace_entry) == 16);
    static_assert(alignof(sgcl::net::imap::namespace_entry) == 8);
    static_assert(sizeof(sgcl::net::imap::namespaces) == 72);
    static_assert(alignof(sgcl::net::imap::namespaces) == 8);
    static_assert(sizeof(sgcl::net::imap::update) == 88);
    static_assert(alignof(sgcl::net::imap::update) == 8);
    static_assert(sizeof(sgcl::net::imap::thread) == 32);
    static_assert(alignof(sgcl::net::imap::thread) == 8);
    static_assert(sizeof(sgcl::net::imap::stored_message) == 88);
    static_assert(alignof(sgcl::net::imap::stored_message) == 8);
    static_assert(sizeof(sgcl::net::imap::change_result) == 24);
    static_assert(alignof(sgcl::net::imap::change_result) == 8);
    static_assert(sizeof(sgcl::net::imap::mailbox_contents) == 40);
    static_assert(alignof(sgcl::net::imap::mailbox_contents) == 8);
    static_assert(sizeof(sgcl::net::imap::flag_update) == 32);
    static_assert(alignof(sgcl::net::imap::flag_update) == 8);
}
#endif
// ABI layout end
