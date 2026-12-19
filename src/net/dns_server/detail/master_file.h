//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/rdata.h>
#include <sgcl/core/function.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Master files (RFC 1035 §5.1; RFC 2308 §4's $TTL; RFC 3597 §5's generic
// form; BIND's TTL units and $GENERATE): the text cut into logical lines
// of words (parentheses join physical lines, ';' starts a comment, '"'
// quotes, '\' escapes the next byte or \DDD), each line a directive or a
// record. A record's owner is the line's first word, or, when the line
// starts with white space, the previous record's; its TTL and class come
// in either order and are optional; its type, then its data in the type's
// words (rdata.h). Names without a final dot are relative to the origin,
// "@" is the origin. A record without a TTL takes the last $TTL, else the
// previous record's, else (the SOA itself) its MINIMUM, else 3600. Without
// an origin given or set by $ORIGIN, the first record's owner, absolute,
// is the origin (a file that starts with its SOA).
namespace sgcl::inline v1::net::detail {
    // A logical line: its words, whether it started with white space (the
    // owner left out), the physical line it started on
    struct DnsLine {
        std::vector<DnsToken> tokens;
        bool blank_owner = false;
        size_t line = 0;
    };

    // The words of a text, a logical line at a time
    class DnsLexer {
    public:
        explicit DnsLexer(std::string_view text) noexcept
        : _s(text) {
        }

        // The next logical line with words: false at the end of the text,
        // or for an error (then `error` says it, and line() where)
        SGCL_API bool next(DnsLine& out, std::string& error);

        size_t line() const noexcept {
            return _line;
        }

    private:
        // One word at _i: quoted (to its closing quote, on one line), or
        // up to white space, ';', a parenthesis or the end; an escape takes
        // the byte after it; a quote inside a word (svcb's key="a b") runs
        // to its closing one, kept in the word
        SGCL_API bool _word(DnsToken& t, std::string& error);

        std::string_view _s;
        size_t _i = 0;
        size_t _line = 1;
        int _depth = 0;
    };

    // A record of a master file, its data in wire form
    struct DnsParsedRecord {
        DnsName owner;
        uint16_t type = 0;
        uint32_t ttl = 0;
        DnsBytes rdata;
        size_t line = 0;
    };

    // A record of a zone being built: its owner and its data ranges of the
    // list's two buffers of bytes (DnsZoneRecords), so that a record is 32 B
    // whatever its names, and the list's growth copies those 32 B, never a
    // name's 258. No initializers: a trivial type
    struct DnsZoneRecord {
        uint32_t owner_at;     // its owner, absolute, in wire form: names [owner_at, owner_at + owner_size)
        uint32_t data_at;      // its data in wire form: data [data_at, data_at + data_size)
        uint32_t ttl;
        uint16_t type;
        uint16_t data_size;    // at most 65535 (RFC 1035 §3.2.1's RDLENGTH)
        uint8_t owner_size;    // at most DnsMaxName, 255
        size_t line;           // its line in the master file, or its index in the records given
    };

    // The records a zone is built of (a master file's, a program's, a
    // version's to be changed): a record's owner and data lie in two
    // buffers of the list's, back to back, and a record whose owner is the
    // one before it (a blank owner, a name's lines together) shares that
    // record's bytes, so that a parse costs a name's run of lines its bytes
    // once (DESIGN 926). Offsets of 32 bits: more than 4 GiB of names or of
    // data is refused, as a version refuses it (DESIGN 921). Lives where
    // a tracked word may (RULES 3.1): a frame's local, handed to the build
    struct DnsZoneRecords {
        vector<uint8_t> names;
        // plain: the call's (DESIGN 681), and a managed buffer's doubling
        // keeps its old copies until a collection (4 x a record's data, 1 015
        // B a record, at the build's peak): a line of 6 bytes under a long
        // origin 1 456 -> 947 B at the peak (the dns_zone fuzz row's class)
        std::vector<uint8_t> data;
        std::vector<DnsZoneRecord> list;   // plain: 32 B a record, no tracked word, the call's (DESIGN 681)

        // A record put at the end; false with the reason past 4 GiB of names
        // or data, or 2^32 - 1 records
        SGCL_API bool add(const uint8_t* owner, size_t owner_size, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t n, size_t line, std::string& error);

        bool add(const DnsName& owner, uint16_t type, uint32_t ttl, const DnsBytes& rdata, size_t line, std::string& error) {
            return add(owner.bytes, owner.size, type, ttl, rdata.data(), rdata.size(), line, error);
        }

        size_t size() const noexcept {
            return list.size();
        }

        const uint8_t* owner_bytes(const DnsZoneRecord& r) const noexcept {
            return names.data() + r.owner_at;
        }

        // A record's owner, copied (the checks' and the errors' form)
        DnsName owner(const DnsZoneRecord& r) const noexcept {
            DnsName out;
            dns_wire_name_read(names.data() + r.owner_at, r.owner_size, out);
            return out;
        }

        const uint8_t* data_of(const DnsZoneRecord& r) const noexcept {
            return data.data() + r.data_at;
        }

        uint8_t* data_of(const DnsZoneRecord& r) noexcept {
            return data.data() + r.data_at;
        }
    };

    // Reads an $INCLUDEd file by its path (relative to the including
    // file's directory already joined); false with the reason
    using DnsIncludeReader = function<bool(const std::string& path, std::string& text, std::string& error)>;

    // The records $GENERATE may make in one master file and its $INCLUDEs
    // together by default (BIND's 65536), each name it makes above a record's
    // owner counted as one more (dns_names_above); a line of 30 bytes makes up
    // to this many, and at the peak of a zone's build a record costs about
    // 200 B (its parsed form, its key and its share of the version; DESIGN
    // 926, measured in Debug with the managed parts) and a name above it about
    // 40 B (its node, its slots and hash in the index: DESIGN 921), so a
    // caller reading untrusted text lowers it (dns::zone::options)
    inline constexpr size_t DnsMaxGenerated = 65536;

    struct DnsMasterState {
        DnsName origin;
        bool has_origin = false;
        optional<uint32_t> default_ttl;      // $TTL
        optional<uint32_t> last_ttl;         // the previous record's
        DnsName last_owner;
        bool has_owner = false;
        size_t generated = 0;                // the records $GENERATE made so far and the names above them, its $INCLUDEs' too
        size_t max_generated = DnsMaxGenerated;   // their cap: dns::zone::options::max_generated
        size_t includes = 0;                 // the $INCLUDEs read so far, at any depth
        size_t included_bytes = 0;           // their text's bytes
    };

    // What a master file may $INCLUDE in all, at any depth: files and their
    // bytes. Without them a few lines of $INCLUDE nested eight deep read a
    // file k^8 times (k lines a level)
    inline constexpr size_t DnsMaxIncludes = 1024;
    inline constexpr size_t DnsMaxIncludedBytes = size_t(64) << 20;


    // A class word: IN (or CLASS1); another class is an error, any other word no class
    SGCL_API int dns_class_word(std::string_view s) noexcept;

    // One record line's fields after the owner (tokens from `first`): its
    // TTL and class in either order, its type and its data
    SGCL_API bool dns_record_fields(const DnsLine& l, size_t first, DnsMasterState& st, DnsParsedRecord& r, std::string& error, bool& ttl_given);

    // The names above a $GENERATE record's owner that its node in the zone's
    // build may need and neither the previous record's owner (with its
    // ancestors) nor the origin (with its own) is: the owner's labels beyond
    // the longer suffix it shares with either, less the owner's own
    SGCL_API size_t dns_names_above(const DnsName& owner, const DnsName& previous, const DnsName& origin) noexcept;

    // $GENERATE's template expanded for one value (BIND: $, ${offset,width,base}, \$)
    SGCL_API bool dns_generate_expand(std::string_view tmpl, int64_t value, std::string& out);

    // The master file's text into records; `include` reads $INCLUDE's
    // files (none: $INCLUDE refused), `dir` is the directory relative
    // paths start from. False with "line N: why" in error
    SGCL_API bool dns_parse_master(std::string_view text, DnsMasterState& st, DnsZoneRecords& out, std::string& error,
                                 const DnsIncludeReader* include = nullptr, const std::string& dir = {}, int depth = 0);

    // ------------------------------------------------------------ dns::record (sgcl/net/dns_server/record.h)
        inline io::error zone_error(const std::string& op, const std::string& why) noexcept {
            return net_error(errc::malformed_zone, string(std::string_view(op)), string(std::string_view(why)));
        }

        // The words of a record's data
        SGCL_API bool dns_tokens_of(std::string_view text, std::vector<DnsToken>& out, std::string& error);

        // A record of fields in wire form: its owner (relative to origin),
        // its data's words read for its type; false with the reason
        SGCL_API bool dns_record_wire(const dns::record& r, const DnsName& origin, DnsName& owner, DnsBytes& rdata, std::string& error);

        // The public record of a record in wire form: its owner absolute,
        // its data in canonical presentation (generic when it does not read)
        SGCL_API dns::record dns_record_of(const DnsName& owner, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t n);
}
