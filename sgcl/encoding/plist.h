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
#include <sgcl/encoding/detail/bool_class.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <compare>
#include <concepts>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Property lists: Apple's XML property list (PropertyList-1.0.dtd) and the
// binary one (bplist00), read and written; what Info.plist, the defaults of a
// macOS application and launchd's jobs are. One value, immutable, as json is:
// a dictionary, an array, a string, an integer, a real, a boolean, a date, data,
// or a UID (NSKeyedArchiver's reference, in the binary form alone).
namespace sgcl::inline v1::encoding {
    namespace detail {
        struct PlistData;
        struct PlistAccess;
    }

    class plist
    : public mixin::document_ops<plist>
    , public mixin::file_format<plist> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
        using error = encoding::error;

        enum class kind : uint8_t {
            dictionary,
            array,
            string,
            integer,
            real,
            boolean,
            date,
            data,
            uid
        };

        // The two forms a property list is written in
        enum class format : uint8_t {
            xml,
            binary
        };

        // A key of a dictionary and its value
        struct member;

        // An empty dictionary, what a property list's file usually holds
        SGCL_API plist() noexcept;

        // A bool alone: a pointer converts to bool, so plist(u8"text") or
        // plist(&n) would be true (DESIGN 1456)
        template<class B>
        requires std::same_as<B, bool>
        plist(B b) noexcept
        : plist(Boolean{b}) {
        }

        // A class whose implicit conversion picks bool
        // (std::vector<bool>::reference, std::atomic<bool>, an operator
        // bool however qualified) is refused, never taken for a number: the
        // program writes bool(x) (DESIGN 1456)
        template<class B>
        requires detail::BoolClass<B> && (!std::derived_from<std::remove_cvref_t<B>, plist>)
              && (!req::declares<std::remove_cvref_t<B>, sgcl::family::text>)
        plist(B&&) = delete;

        SGCL_API plist(int v) noexcept;
        SGCL_API plist(int64_t v) noexcept;
        SGCL_API plist(uint64_t v) noexcept;
        SGCL_API plist(double v) noexcept;
        SGCL_API plist(const string& s) noexcept;
        SGCL_API plist(const char* s) noexcept;
        SGCL_API plist(const time::datetime& t) noexcept;

        SGCL_API static plist data(span<const byte> bytes) noexcept;
        SGCL_API static plist uid(uint64_t v) noexcept;
        SGCL_API static plist array(std::initializer_list<plist> elements) noexcept;
        SGCL_API static plist array(const vector<plist>& elements) noexcept;
        SGCL_API static plist dictionary(std::initializer_list<member> members) noexcept;
        SGCL_API static plist dictionary(const vector<member>& members) noexcept;

        // Either form, told by its first bytes ("bplist00" is the binary
        // one). The XML one: its DOCTYPE read and passed over, a dict's
        // keys and values in turn, integers in decimal or 0x hexadecimal,
        // dates as ISO 8601 in UTC, data in base64 with white space. The
        // binary one: the trailer, the offset table and every object
        // checked to lie in the bytes, a container that holds itself
        // refused. errc::syntax, unexpected_end, depth_limit (512),
        // duplicate_key, invalid_utf8 at the place
        SGCL_API static expected<plist, error> parse(span<const byte> bytes) noexcept;
        // The text's bytes, as the bytes' form parses them: every text a
        // view is made of (a literal, a string, a text slice, a std::string,
        // a std::string_view); no text converts to the span, no buffer of
        // bytes to the view
        SGCL_API static expected<plist, error> parse(string_view text) noexcept;

        // A file read whole and parsed; written in the form asked (the XML
        // one: errc::unsupported_value for a string XML cannot hold, as
        // to_xml says); the same in a task, async_load(path) and
        // async_save(path) in the XML form: mixin::file_format's, over these
        SGCL_API static expected<plist, error> load(string_view path);
        SGCL_API expected<void, error> save(string_view path, format f = format::xml) const;

        SGCL_API kind type() const noexcept;

        // The kind as every tree format names it (encoding::value_kind): a
        // dictionary is a map, an integer and a real a number, data bytes, a
        // date and a UID other
        SGCL_API encoding::value_kind value_kind() const noexcept;

        // The value (DESIGN 713, 857): mixin::document_ops's is_bool …
        // is_string, the conversions as_bool() … as_double() (an optional)
        // and as_bool(fallback) … as_double(fallback), empty(); the forms of
        // the kinds of its own,
        // nullopt for another kind

        // The text of the value whatever its kind (DESIGN 720), as the XML
        // form writes it: a string's characters, an integer's decimal, a
        // real's text (2.0), "true" or "false", a date in ISO 8601 UTC,
        // data in base64, a UID's decimal, a dictionary's or an array's
        // to_xml() (invalid_argument where to_xml() throws)
        SGCL_API string as_string() const;
        SGCL_API optional<time::datetime> as_date() const noexcept;
        SGCL_API optional<slice<const byte>> as_data() const noexcept;
        SGCL_API optional<uint64_t> as_uid() const noexcept;


        // A dictionary's value by its key, an array's element by its index;
        // a plist of nothing (an empty dictionary) when there is none
        SGCL_API plist operator[](string_view key) const noexcept;
        SGCL_API plist operator[](size_t index) const noexcept;

        // No key of a null pointer: the keys are text, and a null pointer,
        // which a view takes (C++20), is none (a literal 0 is the index)
        template<class N>
        requires std::same_as<N, std::nullptr_t>
        plist operator[](N) const = delete;
        SGCL_API bool contains(string_view key) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        bool contains(std::same_as<std::nullptr_t> auto) const = delete;

        // The elements of an array or the members of a dictionary; 0 for
        // the rest
        SGCL_API size_t size() const noexcept;
        SGCL_API slice<const plist> elements() const noexcept;
        SGCL_API slice<const member> members() const noexcept;

        // New values (this one never changes)
        SGCL_API plist set(const string& key, const plist& value) const noexcept;
        SGCL_API plist erase(string_view key) const noexcept;
        plist erase(std::same_as<std::nullptr_t> auto) const = delete;
        SGCL_API plist push_back(const plist& value) const noexcept;

        // The XML form with tabs as plistlib and Xcode write it, its
        // declaration and DOCTYPE; invalid_argument for a string or a key
        // holding a control character other than tab, line feed and
        // carriage return, which XML cannot hold (as plistlib refuses it),
        // or one that is no UTF-8. The binary form, which holds any UTF-8
        // string: a container held in several places written once, unless
        // parse would refuse the bytes (PlistExpansion): then with copies,
        // up to PlistCopyLimit values (past it written shared, which parse
        // refuses)
        SGCL_API string to_xml() const;
        SGCL_API vector<byte> to_binary() const noexcept;

        // The same kind and value; a dictionary's members in any order
        friend bool operator==(const plist& a, const plist& b) noexcept;

        // A string of these characters, in either order (a node is text;
        // == keeps the node's meaning: 8080 is no "8080")
        friend bool operator==(const plist& a, const string& b) noexcept {
            return a._string_equals(b);
        }

        // The same of a literal or a pointer to characters, as plist(b) reads it
        friend bool operator==(const plist& a, const char* b) noexcept {
            return a._string_equals(string(b));
        }

        // The same of a slice of characters, in either order: one of its
        // own, so that the text provider's comparison of a slice with a
        // text (by the node's text: 8080 would equal "8080") never stands
        // for a node (DESIGN 785)
        friend bool operator==(const plist& a, const string_slice& b) noexcept {
            return a._string_equals(string(b));
        }

        // The same of a slice of mutable characters (a vector<char>'s or a
        // managed array's as_slice()): text too, through the same provider,
        // so one of its own as well (DESIGN 785)
        friend bool operator==(const plist& a, const slice<char>& b) noexcept {
            return a == string_slice(b);
        }

        // No order of a node against text: a node is text by its
        // as_string(), and the text provider's <=> would order it by that
        // text, while == above keeps the node's meaning; s < j does not
        // compile, in either order (DESIGN 785)
        friend std::strong_ordering operator<=>(const plist&, const string&) = delete;
        friend std::strong_ordering operator<=>(const plist&, const string_slice&) = delete;
        friend std::strong_ordering operator<=>(const plist&, const slice<char>&) = delete;
        friend std::strong_ordering operator<=>(const plist&, const char*) = delete;

    private:
        SGCL_API bool _string_equals(const string& b) const noexcept;

    public:

    private:
        friend struct detail::PlistAccess;
        friend struct detail::DocumentAccess;

        // For mixin::document_ops: the value of a boolean or a number node,
        // and a text read as a number of the XML form's grammar (an integer
        // in decimal or 0x with its sign, a real, nan, inf)
        SGCL_API detail::DocumentNumber _number() const noexcept;
        SGCL_API static detail::DocumentNumber _read_number(std::string_view text) noexcept;

        struct NoValue {};

        struct Boolean {
            bool value;
        };

        SGCL_API explicit plist(Boolean b) noexcept;

        // No value yet (null): a place the readers fill
        explicit plist(NoValue) noexcept {
        }

        tracked_ptr<const detail::PlistData> _data;
    };

    struct plist::member {
        string key;
        plist value;
    };

    namespace detail {
        struct PlistData;   // src/encoding/plist_state.h (the library's alone)

        struct PlistAccess {
            SGCL_API static plist make(PlistData d) noexcept;

            // A value made in place and filled by a reader
            SGCL_API static plist adopt(tracked_ptr<PlistData> d) noexcept;

            static plist none() noexcept {
                return plist{plist::NoValue{}};
            }

            static bool is_none(const plist& p) noexcept {
                return !p._data;
            }

            SGCL_API static const PlistData& data(const plist& p) noexcept;
        };

        // The values a binary property list may hold, a container it
        // shares counted at each place it is reached: PlistExpansion a byte
        // of the input and PlistExpansionSlack more. Without shared
        // containers a tree holds fewer values than its bytes; a few
        // hundred bytes of arrays each holding the next twice would be 2^n
        // values to the readers of the tree (to_xml, ==, a walk)
        inline constexpr uint64_t PlistExpansion = 4;
        inline constexpr uint64_t PlistExpansionSlack = 4096;
        // The values up to which the writer copies the shared containers of
        // a value whose shared form the reader would refuse (past the
        // expansion above): copies read back, past this they are written
        // shared, as plistlib writes them. A million values, about 100 MB
        // while written at most (2^24 was gigabytes from a parse of 4 MB
        // written again)
        inline constexpr uint64_t PlistCopyLimit = uint64_t(1) << 20;

        // 2001-01-01T00:00:00Z in Unix seconds: the epoch of binary dates
        inline constexpr int64_t PlistEpoch = 978307200;
        inline constexpr int64_t PlistMaxSeconds = 9223372035;   // the seconds of Unix time a datetime's int64 nanoseconds hold

        // A binary date's seconds since 2001 (finite, in range) as whole
        // microseconds, so that writing them again gives the same double:
        // the writer stores double(us) / 1e6, and s * 1e6 rounded is not
        // always that us back (far from 2001 a double's step is near a
        // microsecond, and the product rounds once more: a date of 1861 came
        // back a microsecond off and wrote other bytes). The nearest
        // microsecond whose division gives s back, within two of the
        // rounded product; none (a double no writer of microseconds made):
        // the rounded product
        SGCL_API int64_t plist_date_micros(double s) noexcept;

        // A day count from 1970-01-01 to the civil date, and back (Howard
        // Hinnant's algorithms of the proleptic Gregorian calendar)
        SGCL_API int64_t plist_days_from_civil(int64_t y, unsigned m, unsigned d) noexcept;

        SGCL_API void plist_civil_from_days(int64_t z, int64_t& y, unsigned& m, unsigned& d) noexcept;

        // The days of a month of the proleptic Gregorian calendar
        SGCL_API int64_t plist_month_days(int64_t y, int64_t m) noexcept;

        // An XML date: YYYY-MM-DDTHH:MM:SSZ, seconds dropped past them
        SGCL_API std::string plist_date_text(int64_t ns);

        // And read: the forms plistlib takes, a year alone up to the
        // seconds, with the Z
        SGCL_API optional<int64_t> plist_date_of(std::string_view t) noexcept;

        // Whether XML can hold the text: UTF-8 (the reader refuses any other
        // text) with no control character but tab, line feed and carriage
        // return (XML 1.0 has no form for U+0001, not even a character
        // reference); a binary property list's string may hold one, which no
        // XML form reads back
        SGCL_API bool plist_xml_text_ok(std::string_view s) noexcept;

        SGCL_API void plist_escape(std::string& out, std::string_view s);

        SGCL_API std::string plist_real_text(double d);

        // One value of the XML form at `level`: a scalar whole, an empty
        // container whole; for a container with something inside, its start
        // tag alone, and true (its contents and end tag are the caller's)
        SGCL_API bool plist_xml_open(std::string& out, const PlistData& d, size_t level, bool& ok);

        // The XML form, indented by tabs at each level as plistlib writes it;
        // ok false for a string or a key XML cannot hold (plist_xml_text_ok).
        // On a stack of its own, not by recursion: a value a program built
        // may be nested deeper than a thread's stack holds frames for
        SGCL_API void plist_xml(std::string& out, const plist& p, int level, bool& ok);

        // The XML document of a value; false for a text XML cannot hold
        SGCL_API bool plist_xml_document(const plist& p, std::string& out);

        // The levels of a property list whose slots lie in its reader (on the
        // caller's stack), deeper ones in managed memory (DESIGN 1456)
        inline constexpr size_t PlistInlineLevels = 8;

        // The keys of a dictionary past 16, by the per-process keyed hash:
        // which keys share a bucket is not known outside the process
        using PlistKeySet = std::unordered_set<std::string_view, sgcl::detail::KeyedHash, std::equal_to<>>;

        // --- reading XML ---

        // The XML form read by a scanner of its own, not through a tree of
        // xml: a property list is a few elements without attributes, and
        // the tree, made and walked, cost more than the reading (14 ms of a
        // document CoreFoundation reads in 8). Taken: a BOM, the
        // declaration, instructions and comments anywhere, the DOCTYPE with
        // an internal subset, attributes of the root, CDATA sections, the
        // five entities and character references, line ends as XML
        // normalizes them; the text checked as UTF-8 once
        class PlistXmlScan {
        public:
            optional<error> failure;

            PlistXmlScan(const char* p, size_t n) noexcept
            : _b(p), _p(p), _e(p + n) {
            }

            SGCL_API bool document(plist& out);

        private:
            // One value at its start tag; a <dict> or an <array> read by
            // frames on _frames (DESIGN 1456: the depth the text chooses
            // lies here, never on the thread's stack)
            SGCL_API bool value(plist& out, uint32_t depth);

            // A value from its start tag: 0 failed, 1 a container opened
            // (a frame on _frames), 2 read whole into out
            SGCL_API int _start(plist& out, uint32_t depth);

            // The innermost container made of what its level gathered
            SGCL_API plist _close();

            // A <dict> or an <array> being read; what it gathered lies in
            // the slots of its level (its index on _frames): the members, a
            // member's value set when it is read; the elements (the sets of
            // keys past 16, views of the members' keys, in value's frame).
            // The slots are kept for the next container of that level
            struct Open {
                uint32_t depth;
                bool dict;
            };

            sgcl::detail::SmallVector<Open, PlistInlineLevels> _frames;   // the inline levels' frames in the reader
            // The slots of a level: the first PlistInlineLevels inline in the
            // reader, which lies on its caller's stack (RULES 3.1: a tracked
            // word on a stack), so that a shallow document takes no slot
            // of its own; the deeper ones in managed vectors made when a
            // level reaches them
            vector<plist::member> _members_first[PlistInlineLevels];
            vector<plist> _elements_first[PlistInlineLevels];
            vector<vector<plist::member>> _members_deep;
            vector<vector<plist>> _elements_deep;

            SGCL_INLINE_HOT vector<plist::member>& _members_at(size_t level) noexcept {
                return level < PlistInlineLevels ? _members_first[level] : _members_deep[level - PlistInlineLevels];
            }

            SGCL_INLINE_HOT vector<plist>& _elements_at(size_t level) noexcept {
                return level < PlistInlineLevels ? _elements_first[level] : _elements_deep[level - PlistInlineLevels];
            }

            // The slot of the level and the kind, made when it is first
            // reached (a level only dictionaries reach makes no slot of
            // elements, and the other way round)
            SGCL_INLINE_HOT void _reach(size_t level, bool dict) {
                if (level >= PlistInlineLevels) {
                    _reach_deep(level - PlistInlineLevels, dict);
                }
            }

            SGCL_API void _reach_deep(size_t index, bool dict);

            static bool _space(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r';
            }

            bool _starts(std::string_view s) const noexcept {
                return size_t(_e - _p) >= s.size() && std::memcmp(_p, s.data(), s.size()) == 0;
            }

            SGCL_API bool _skip_past(std::string_view end, const char* what);

            // White space, comments and instructions
            SGCL_API bool _misc();

            // What lies between the elements of a container: white space,
            // comments, instructions, a CDATA section of white space
            SGCL_API bool _between(const char* where);

            SGCL_API bool _doctype();

            static bool _name_char(char c) noexcept {
                return !(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '/' || c == '>' || c == '<' || c == '=' || c == '"' || c == '\'');
            }

            // A start tag from its '<': the name, attributes passed over,
            // whether it is empty (<x/>)
            SGCL_API bool _start_tag(std::string_view& name, bool& empty);

            // An end tag of the name, from its "</"
            SGCL_API bool _end_tag(std::string_view name);

            // The text of an element of text, into _text, to its end tag
            SGCL_API bool _content(std::string_view name);

            // Characters to `end`: references read, line ends normalized,
            // the control characters XML has not refused
            SGCL_API bool _chars(const char* end);

            // A CDATA section's characters, line ends normalized
            SGCL_API void _raw(const char* from, const char* to);

            // &lt; &gt; &amp; &quot; &apos; &#n; &#xh;
            SGCL_API bool _reference(const char* end);

            // Whether a key is there: a scan of a small dictionary, a set of
            // the dictionary's own past 16 keys (views of the members'
            // strings, which do not move)
            SGCL_API static bool _has_key(const vector<plist::member>& members, const string& key, PlistKeySet& seen);

            SGCL_API bool _fail(errc code, const char* at, const std::string& words);

            SGCL_API static bool _integer(std::string_view t, PlistData& d);

            SGCL_API static bool _real(std::string_view t, double& out);

            const char* _b;
            const char* _p;
            const char* _e;
            std::string _text;
        };

        // --- the binary form ---

        class PlistBinaryReader {
        public:
            PlistBinaryReader(const uint8_t* p, size_t n) noexcept
            : _p(p), _n(n) {
            }

            optional<error> failure;

            SGCL_API bool read(plist& out);

        private:
            SGCL_API bool _fail(errc code, uint64_t at, const std::string& words);

            SGCL_API uint64_t _be(const uint8_t* p, size_t k) const noexcept;

            // A count after a marker: in its low nibble, or an integer object after it
            SGCL_API bool _length(uint64_t& at, uint8_t low, uint64_t& n);

            // An object from its reference: 0 failed, 1 a container opened
            // (a frame on _frames, DESIGN 1456), 2 read whole into out (a
            // scalar, or an object read before)
            SGCL_API int _start(uint64_t ref, plist& out, uint32_t depth);

            // An object read by frames, the containers under it to their
            // ends
            SGCL_API bool _object(uint64_t ref, plist& out, uint32_t depth);

            // The innermost container's child read, its reference: counted
            // into the container and kept in its level's slot (a key looked
            // for in the level's set of keys past 16)
            SGCL_API bool _held(const plist& child, uint64_t child_ref, PlistKeySet& seen);

            // The innermost container made of its level's slot
            SGCL_API plist _close();

            SGCL_API static void _utf8(std::string& out, uint32_t u);

            const uint8_t* _p;
            size_t _n;
            uint32_t _offset_size = 0, _ref_size = 0;
            uint64_t _count = 0, _table = 0;
            std::vector<bool> _open;
            std::vector<uint64_t> _weight;   // the values an object read holds, itself among them, shared ones at each place
            std::vector<uint16_t> _height;   // the levels of an object read, itself among them (a value 1)
            uint64_t _budget = 0;
            vector<plist> _made;   // the objects read, by their references (managed: it holds them)

            // A container being read: its reference, where it starts, its
            // references from at, n children (a dictionary's n keys, then
            // n values), the next one, the weight and the height of what it
            // read, a dictionary's key waiting for its value; its elements
            // or members in the slots of its level
            struct Open {
                uint64_t ref;
                uint64_t start;
                uint64_t at;
                uint64_t n;
                uint64_t next;
                uint64_t weight;
                uint64_t key;    // a dictionary's key read (its object), the member made with its value
                uint32_t depth;
                uint16_t height;
                bool dict;
                bool on_value;   // a dictionary's key read, its value next
            };

            sgcl::detail::SmallVector<Open, PlistInlineLevels> _frames;   // the inline levels' frames in the reader
            // The slots of a level: the first PlistInlineLevels inline in the
            // reader, which lies on its caller's stack (RULES 3.1: a tracked
            // word on a stack), so that a shallow document takes no slot
            // of its own; the deeper ones in managed vectors made when a
            // level reaches them
            vector<plist::member> _members_first[PlistInlineLevels];
            vector<plist> _elements_first[PlistInlineLevels];
            vector<vector<plist::member>> _members_deep;
            vector<vector<plist>> _elements_deep;

            SGCL_INLINE_HOT vector<plist::member>& _members_at(size_t level) noexcept {
                return level < PlistInlineLevels ? _members_first[level] : _members_deep[level - PlistInlineLevels];
            }

            SGCL_INLINE_HOT vector<plist>& _elements_at(size_t level) noexcept {
                return level < PlistInlineLevels ? _elements_first[level] : _elements_deep[level - PlistInlineLevels];
            }

            // The slot of the level and the kind, made when it is first
            // reached (a level only dictionaries reach makes no slot of
            // elements, and the other way round)
            SGCL_INLINE_HOT void _reach(size_t level, bool dict) {
                if (level >= PlistInlineLevels) {
                    _reach_deep(level - PlistInlineLevels, dict);
                }
            }

            SGCL_API void _reach_deep(size_t index, bool dict);
        };

        class PlistBinaryWriter {
        public:
            SGCL_API std::string write(const plist& top);

        private:
            SGCL_API std::string _write(const plist& top);

            struct Object {
                const PlistData* data;
                std::vector<size_t> refs;   // an array's elements; a dict's keys then values
                std::string key;            // a key object: its string
                bool is_key = false;
            };

            SGCL_API static void _be(std::string& out, uint64_t v, size_t k);

            // Every object in the order written, a container's children
            // after it; keys are strings of their own. On a stack of its
            // own, not by recursion (a value a program built may be nested
            // deeper than a thread's stack holds frames for): a container
            // is numbered and its keys made when it is entered, its
            // children taken one after another, each whole before the next
            SGCL_API size_t _flatten(const plist& top);

            // A scalar's kind and value as one text: equal scalars, one text
            SGCL_API static std::string _identity(const PlistData& d);

            SGCL_API static void _marker(std::string& out, uint8_t hi, uint64_t n);

            SGCL_API static void _int(std::string& out, uint64_t v);

            SGCL_API static void _string(std::string& out, std::string_view s);

            SGCL_API void _object(std::string& out, size_t i);

            std::vector<Object> _objects;
            std::vector<uint64_t> _weights;   // an object's values, as the reader counts them, saturated past PlistCopyLimit
            size_t _top = 0;
            bool _share = true;   // a container held in several places written once
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> _unique;   // a scalar's identity: its object (keyed: the texts are the values')
            std::unordered_map<const PlistData*, size_t> _containers;   // a container's object, by its address
            size_t _ref = 1;
        };
    }

    inline plist::plist(int v) noexcept
    : plist(int64_t(v)) {
    }

    inline plist::plist(const char* s) noexcept
    : plist(string(s)) {
    }

    inline plist plist::array(std::initializer_list<plist> elements) noexcept {
        return array(vector<plist>(elements.begin(), elements.end()));
    }

    inline plist plist::dictionary(std::initializer_list<member> members) noexcept {
        return dictionary(vector<member>(members.begin(), members.end()));
    }

    namespace detail {
        // Two values of one kind that holds no values
        SGCL_API bool plist_scalar_equal(const PlistData& x, const PlistData& y) noexcept;

        // The work of operator==: a frame for each pair of containers open
        // on the way down (a cursor, its next child), so that it holds as
        // many frames as the values are deep, not their width; the first 16
        // in the object. A dictionary of more than 16 members finds the
        // members of y by an index of its keys built when it opens (a scan a
        // key was quadratic): the position in y of each member of x, kept in
        // one buffer for the open frames (each frame its offset), the index
        // itself dropped at once. The values hold their children for the
        // whole walk (they are immutable), so the frames are plain pointers.
        // Keys are unique in a dictionary (the readers refuse a key given
        // twice, dictionary() and set() keep the last), so with equal
        // counts a member of y for each member of x is a one-to-one match
        // and == is symmetric
        struct PlistCompare {
            struct Frame {
                const PlistData* x;
                const PlistData* y;
                size_t next;    // the child to compare next
                size_t match;   // the offset of x's positions in y in matches; npos: none (an array, or a scan)
            };

            static constexpr size_t npos = size_t(-1);

            sgcl::detail::SmallVector<Frame, 16> frames;
            std::vector<size_t> matches;

            // Whether a and b are equal: their kinds and their values, depth
            // first, children in order
            SGCL_API bool equal(const PlistData& x, const PlistData& y);

        private:
            // A pair of children: compared at once when they hold no values,
            // a frame opened for a dictionary's or an array's pair
            SGCL_API bool _child(const PlistData& x, const PlistData& y);
        };
    }

    // A loop over the containers open, not a recursion: a value built by the
    // program has any depth (DESIGN 545, 546). Two values that hold no values
    // are compared at once, without the frames
    SGCL_API bool operator==(const plist& a, const plist& b) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::plist) == 8);
    static_assert(alignof(sgcl::encoding::plist) == 8);
}
#endif
// ABI layout end
