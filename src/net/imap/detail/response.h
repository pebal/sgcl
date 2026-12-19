//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <src/net/imap/detail/syntax.h>
#include <sgcl/net/imap/types.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A client's reading of a server's responses (RFC 9051 §7, §9): a response
// whole (its literals inline) taken apart into its kind, its tag, its
// status and response code, or its data's name and number; then each kind
// of data read into the module's values. Every function returns false
// for bytes of another shape, and the client takes that as a malformed
// response.
namespace sgcl::inline v1::net::imap::detail {
    inline string str(std::string_view s) {
        return string(s);
    }

    enum class Status : uint8_t { none, ok, no, bad, bye, preauth };

    struct Response {
        enum class Kind : uint8_t { tagged, untagged, continuation };

        Kind kind = Kind::untagged;
        std::string_view tag;          // tagged
        Status status = Status::none;  // a status response
        std::string_view code;         // the response code's atom ("UIDNEXT")
        std::string_view code_data;    // what follows it inside the brackets
        std::string_view text;         // the human-readable text (a continuation's base64)
        std::string_view name;         // a data response's name ("FETCH", "LIST")
        uint32_t number = 0;           // "* 23 EXISTS"
        bool numbered = false;
        size_t data_at = 0;            // where the data after the name begins
    };

    SGCL_API Status status_of(std::string_view w) noexcept;

    // resp-text: ["[" resp-text-code "]" SP] text, the text optional
    // (some servers send none)
    SGCL_API bool parse_resp_text(Lexer& x, Response& r) noexcept;

    // One response, its literals inline, the last CRLF off
    SGCL_API bool parse_response(std::string_view s, Response& r) noexcept;

    // --- values -------------------------------------------------------------

    // "(" flag *(SP flag) ")", an empty list allowed
    inline bool parse_flag_list(Lexer& x, vector<string>& out) {
        if (!x.eat('(')) {
            return false;
        }
        bool first = true;
        while (!x.eat(')')) {
            if (!first && !x.sp()) {
                return false;
            }
            first = false;
            std::string_view f;
            if (!x.flag(f)) {
                return false;
            }
            out.push_back(str(f));
        }
        return true;
    }

    SGCL_API bool parse_nstring_into(Lexer& x, string& out, std::string& scratch);

    // An address: "(" name SP adl SP mailbox SP host ")"
    SGCL_API bool parse_address_list(Lexer& x, vector<address>& out, std::string& scratch);

    SGCL_API bool parse_envelope(Lexer& x, envelope& e, std::string& scratch);

    // body-fld-param: "(" string SP string *(SP string SP string) ")" / nil
    SGCL_API bool parse_params(Lexer& x, vector<pair<string, string>>& out, std::string& scratch);

    SGCL_API std::string child_part(const string& prefix, size_t i);

    SGCL_API bool parse_body(Lexer& x, body_structure& b, const string& prefix, bool top, std::string& scratch, int depth);

    // body-fld-dsp, body-fld-lang, body-fld-loc, body-extension: those
    // there are of the extension data
    SGCL_API bool parse_body_ext_tail(Lexer& x, body_structure& b, std::string& scratch);

    SGCL_API bool parse_body(Lexer& x, body_structure& b, const string& prefix, bool top, std::string& scratch, int depth);

    // A section's text inside "[...]": to the "]" closing it, past strings
    // and parentheses (a header list)
    inline bool section_text(Lexer& x, std::string_view& out) noexcept {
        if (!x.eat('[')) {
            return false;
        }
        std::string_view s = x.source();
        size_t p = x.position();
        const size_t start = p;
        int depth = 0;
        bool quoted = false;
        while (p < s.size()) {
            const char c = s[p];
            if (quoted) {
                if (c == '\\') {
                    ++p;
                } else if (c == '"') {
                    quoted = false;
                }
            } else if (c == '"') {
                quoted = true;
            } else if (c == '(') {
                ++depth;
            } else if (c == ')') {
                --depth;
            } else if (c == ']' && depth <= 0) {
                out = s.substr(start, p - start);
                x.seek(p + 1);
                return true;
            } else if (c == '\r' || c == '\n') {
                return false;
            }
            ++p;
        }
        return false;
    }

    // msg-att: "(" item *(SP item) ")"
    SGCL_API bool parse_fetch(Lexer& x, message& m, std::string& scratch);

    // A mailbox name of a response: UTF-8, or modified UTF-7 for a
    // connection without UTF-8 names (a name that does not decode kept as
    // it came)
    SGCL_API string mailbox_name(std::string_view raw, bool utf8);

    // mailbox-list: "(" [mbx-list-flags] ")" SP (DQUOTE QUOTED-CHAR DQUOTE
    // / nil) SP mailbox [SP mbox-list-extended]
    SGCL_API bool parse_list(Lexer& x, list_entry& e, bool utf8, std::string& scratch);

    // STATUS's attributes: "(" [name SP number *(SP name SP number)] ")"
    SGCL_API bool parse_status_items(Lexer& x, status& s);

    SGCL_API bool parse_status(Lexer& x, string& name, status& s, bool utf8, std::string& scratch);

    // SEARCH and SORT: numbers, then "(MODSEQ n)" (CONDSTORE)
    SGCL_API bool parse_numbers(Lexer& x, vector<uint32_t>& out, uint64_t& modseq);

    struct Esearch {
        string tag;
        bool uid = false;
        uint32_t min = 0, max = 0, count = 0;
        bool has_count = false;
        sequence_set all;
        uint64_t modseq = 0;
    };

    // ESEARCH (RFC 4731): ["(" "TAG" SP string ")"] [SP "UID"] *(SP name SP value)
    SGCL_API bool parse_esearch(Lexer& x, Esearch& e, std::string& scratch);

    // VANISHED: ["(EARLIER)" SP] known-uids
    SGCL_API bool parse_vanished(Lexer& x, bool& earlier, sequence_set& uids);

    // NAMESPACE: three of nil or "(" 1*( "(" string SP (delimiter / nil)
    // [extension] ")" ) ")"
    SGCL_API bool parse_namespace_list(Lexer& x, vector<namespace_entry>& out, std::string& scratch);

    inline bool parse_namespace(Lexer& x, namespaces& n, std::string& scratch) {
        return parse_namespace_list(x, n.personal, scratch) && x.sp() && parse_namespace_list(x, n.other_users, scratch) && x.sp()
               && parse_namespace_list(x, n.shared, scratch);
    }

    // QUOTA: root SP "(" [name SP usage SP limit *(SP ...)] ")"
    SGCL_API bool parse_quota(Lexer& x, quota& q, std::string& scratch);

    // ID: nil or "(" string SP nstring *(SP string SP nstring) ")"
    SGCL_API bool parse_id(Lexer& x, vector<pair<string, string>>& out, std::string& scratch);

    // The deepest a thread a server sends may be, its chains and its
    // nesting counted together: each level is a node inside its parent's
    // vector, and a tree as deep as the server likes is as deep for a
    // program walking it by recursion (a chain "(1 2 3 … 200000)" in one
    // line). Past it the answer is too big for the client (errc::too_big),
    // and so are lists nested past 200 (the parser's recursion).
    inline constexpr size_t MaxThreadDepth = 1000;

    // THREAD (RFC 5256): thread-list *: "(" members [nested] ")", members
    // a chain of numbers, each the parent of the next. `depth` is the
    // depth of the node the list hangs under; `nesting` counts the
    // parentheses (the recursion of this parser). `too_deep` set when it
    // fails for the depth, not the grammar
    SGCL_API bool parse_thread_list(Lexer& x, thread& node, size_t depth, int nesting = 0, bool* too_deep = nullptr);

    // A THREAD response's threads; false for one past the grammar, or past
    // MaxThreadDepth (then *too_deep set)
    SGCL_API bool parse_threads(Lexer& x, vector<thread>& out, bool* too_deep = nullptr);

    // How many numbers the ranges of a set name, each range counted as
    // written (repeats counted again), and false for a "*" in one: what
    // expanding them in order would make, known before anything is made
    SGCL_API bool count_numbers(const sequence_set& s, uint64_t& n) noexcept;

    // The distinct numbers of a set a server sent, ascending, when there
    // are at most `most` of them; false for more, and for a "*". Counted
    // from the ranges sorted and joined before any is expanded: MODIFIED
    // 1:4294967294 is four billion numbers in twelve bytes.
    SGCL_API bool bounded_numbers(const sequence_set& s, uint64_t most, vector<uint32_t>& out);

    // What a client knows of the selected mailbox's UIDs, to hold a set a
    // server sent about them to: the set the command named (null, or "*"
    // or "$" in it: any UID), the UIDNEXT the server told (0: none told)
    // and the messages come since. UIDs ascend (RFC 9051 §2.3.1.1): the
    // messages there when UIDNEXT was told have UIDs below it, only those
    // come since have UIDs at or past it, and those may skip (a message
    // added and removed between): no ceiling on them, only their count.
    // A server tells every message come during a command before its end
    // (EXISTS, RFC 9051 §5.2), so the count read after it holds them
    struct KnownUids {
        const sequence_set* named = nullptr;
        uint32_t uid_next = 0;
        uint64_t arrivals = 0;
        bool distinct = false;   // a UID twice refused (COPYUID's source: a message is copied once)
    };

    // Whether a set a server sent (no "*") keeps to what the client knows:
    // each UID one the command named, of the UIDs at or past UIDNEXT at
    // most the arrivals, and none twice when `distinct`. Found on the
    // ranges sorted and joined, nothing expanded (8 bytes a range of the
    // set and of the command's)
    SGCL_API bool within_known(const sequence_set& answer, const KnownUids& k);

    // COPYUID (RFC 4315): uidvalidity SP source-set SP destination-set,
    // the sets kept as ranges, never expanded (DESIGN 596); false (r
    // empty) for sets of more than `most` numbers or of unequal counts,
    // counted on the ranges. `most` has no default: only the caller knows
    // how many UIDs the server can have copied (a client: the UIDs its
    // command named, at most what the mailbox holds)
    SGCL_API bool parse_copyuid(std::string_view data, copy_result& r, uint64_t most);

    // The same, its source set also held to what the client knows
    // (within_known: the UIDs the command named, of those at or past
    // UIDNEXT at most the messages come since; `known.distinct` refuses a
    // UID twice), before anything is expanded
    SGCL_API bool parse_copyuid(std::string_view data, copy_result& r, uint64_t most, const KnownUids& known);

    // APPENDUID: uidvalidity SP uid-set (one UID, or several for
    // MULTIAPPEND); false for a set of more than `most` numbers (the
    // messages appended: the caller's own count, no default), counted
    // before it is expanded
    SGCL_API bool parse_appenduid(std::string_view data, uint32_t& validity, vector<uint32_t>& uids, uint64_t most);

    // A capability list: atoms separated by spaces, upper-cased
    SGCL_API void parse_capabilities(std::string_view data, std::vector<std::string>& out);
}
