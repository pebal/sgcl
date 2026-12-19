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
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/encoding/detail/yaml_scanner.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/map.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;
        struct YamlAccess;
        class YamlParser;
        class YamlWriter;
    }

    // One YAML node (YAML 1.2.2), immutable, as json is one JSON value: a
    // pointer, a word and a kind, 24 bytes, shared by copying. A scalar
    // keeps its text as written and the kind the core schema (§10.3) reads
    // it as; a sequence its elements; a mapping its members, keys of any
    // kind. An alias of a document is the node of its anchor, shared, not
    // copied. Read by parse and parse_all, written by to_string in block
    // style.
    class yaml
    : public mixin::document_ops<yaml>
    , public mixin::file_format<yaml> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
        using error = encoding::error;

        // The kinds of the core schema, and the two collections
        enum class kind : uint8_t {
            null = 0,
            boolean,
            integer,
            floating,
            string,
            sequence,
            mapping
        };

        struct member;

        // What a parse accepts
        struct options {
            uint32_t max_depth = 512;                    // collections inside one another, through aliases too
            size_t max_alias_nodes = size_t(1) << 20;    // the nodes reached through aliases, a scalar's text and a tag
                                                         // one node more per 64 bytes, a node's depth one more per 32
                                                         // levels (its indentation): the billion laughs bound, in nodes
                                                         // and in bytes (64 MB of text at the default)
            bool allow_duplicate_keys = false;           // then the last one wins
            size_t max_size = size_t(64) << 20;          // the text's bytes: limit_exceeded past it; of a stream at most
                                                         // max_size + 1 bytes read
        };

        // --- making one ---

        yaml() noexcept = default;

        SGCL_INLINE_HOT yaml(std::nullptr_t) noexcept {
        }

        template<class B>
        requires std::same_as<B, bool>
        yaml(B b) noexcept
        : yaml(kind::boolean, string(b ? "true" : "false")) {
        }

        // A class whose implicit conversion picks bool
        // (std::vector<bool>::reference, std::atomic<bool>, an operator
        // bool however qualified) is refused, never taken for a number: the
        // program writes bool(x) (DESIGN 1456)
        template<class B>
        requires detail::BoolClass<B> && (!std::derived_from<std::remove_cvref_t<B>, yaml>)
              && (!req::declares<std::remove_cvref_t<B>, sgcl::family::text>)
        yaml(B&&) = delete;

        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>) && (!std::same_as<I, char>) && (!std::same_as<I, wchar_t>)
              && (!std::same_as<I, char8_t>) && (!std::same_as<I, char16_t>) && (!std::same_as<I, char32_t>)
        yaml(I v) noexcept
        : yaml(kind::integer, string(std::to_string(v))) {
        }

        // A float: its shortest digits, .inf, -.inf, .nan
        yaml(double d) noexcept;

        // A string: its characters shared, not copied
        SGCL_INLINE_HOT yaml(const string& s) noexcept
        : yaml(kind::string, s) {
        }

        SGCL_INLINE_HOT yaml(const char* s) noexcept
        : yaml(kind::string, string(s)) {
        }

        static yaml sequence(std::initializer_list<yaml> elements) noexcept;
        SGCL_API static yaml sequence(const vector<yaml>& elements) noexcept;
        static yaml mapping(std::initializer_list<member> members) noexcept;
        SGCL_API static yaml mapping(const vector<member>& members) noexcept;

        // The node under an application's tag ("!Ref", "tag:example.com,2026:x");
        // the core schema's tags are no tags of a node: "!!int 1" is an integer
        SGCL_API static yaml tagged(const string& tag, const yaml& value) noexcept;

        // The JSON value as YAML: the same kinds, the keys strings
        SGCL_API static yaml from_json(const json& j) noexcept;

        // --- reading and writing ---

        // Exactly one document of the text: errc::syntax for a second
        SGCL_API static expected<yaml, error> parse(string_view text) noexcept;
        SGCL_API static expected<yaml, error> parse(string_view text, const options& o) noexcept;

        // The text of the stream, to its end; in a task co_await
        // yaml::async_parse(in)
        SGCL_API static expected<yaml, error> parse(const io::reader& in);
        SGCL_API static expected<yaml, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<yaml, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<yaml, error>> async_parse(io::reader in, options o) noexcept;

        // Every document of the text
        SGCL_API static expected<vector<yaml>, error> parse_all(string_view text) noexcept;
        SGCL_API static expected<vector<yaml>, error> parse_all(string_view text, const options& o) noexcept;

        // One document in block style, two spaces a level, every line ended
        SGCL_API string to_string() const;

        // --- files: one line each ---

        // One document of a file, read as parse reads it: yaml::load("app.yaml"); to_string into a file, made
        // or written over; the same in a task. load, save, async_load and async_save are mixin::file_format's:
        // a file that does not open is errc::io, io_error() saying why

        // The node as JSON: the kinds as they are, .inf and .nan null; a
        // decimal integer past 64 bits its exact digits, one of 0x or 0o past
        // 64 bits its nearest double (null past a double); a key that is an
        // integer its decimal (past 64 bits: a decimal's digits, 0x and 0o as
        // 0x without leading zeros), a collection its flow form, anything
        // else its YAML text; of two keys that give one JSON key the last
        SGCL_API json to_json() const noexcept;

        // --- what it is ---

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        // The kind as every tree format names it (encoding::value_kind): an
        // integer and a float a number, a sequence an array, a mapping a map
        SGCL_INLINE_HOT encoding::value_kind value_kind() const noexcept {
            switch (_kind) {
                case kind::null: return encoding::value_kind::null;
                case kind::boolean: return encoding::value_kind::boolean;
                case kind::integer:
                case kind::floating: return encoding::value_kind::number;
                case kind::string: return encoding::value_kind::string;
                case kind::sequence: return encoding::value_kind::array;
                case kind::mapping: return encoding::value_kind::map;
            }
            return encoding::value_kind::null;
        }

        SGCL_INLINE_HOT bool is_null() const noexcept {
            return _kind == kind::null;
        }

        SGCL_INLINE_HOT bool is_number() const noexcept {
            return _kind == kind::integer || _kind == kind::floating;
        }

        SGCL_INLINE_HOT bool is_integer() const noexcept {
            return _kind == kind::integer;
        }

        SGCL_INLINE_HOT bool is_string() const noexcept {
            return _kind == kind::string;
        }

        SGCL_INLINE_HOT bool is_sequence() const noexcept {
            return _kind == kind::sequence;
        }

        SGCL_INLINE_HOT bool is_mapping() const noexcept {
            return _kind == kind::mapping;
        }

        // The value (DESIGN 713, 857): mixin::document_ops's is_bool …
        // is_string, the conversions as_bool() … as_double() (an optional)
        // and as_bool(fallback) … as_double(fallback), empty()
        // (y["port"].as_int(80))

        // The text of the value whatever its kind (DESIGN 720): a scalar's
        // as written (0o14, 1e3, True; a string's characters, its object
        // shared), "" for null however written, a collection's document
        // (to_string()). length_error past a string's size
        SGCL_API string as_string() const;

        // A scalar's text as it was written (0o14, 1e3, ~, a string's
        // characters); empty for a collection and for a null made here or
        // left empty in the text
        SGCL_API string text() const noexcept;

        // The application's tag of the node, empty when it has none
        SGCL_API string tag() const noexcept;

        // --- inside it ---

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _kind == kind::sequence || _kind == kind::mapping ? size_t(_bits) : 0;
        }

        // A sequence's element at the index; null past the end
        SGCL_INLINE_HOT yaml operator[](size_t index) const noexcept {
            return is_sequence() && index < _bits ? _elements()[index] : yaml();
        }

        // A mapping's value of the string key with no tag of these
        // characters (the node yaml(key) would be); null when there is none
        SGCL_API yaml operator[](string_view key) const noexcept;

        // The same of a key of any kind, a yaml itself, and nullptr the
        // null key (~), which a view takes too (C++20) and is no text here
        // (a text takes the view's form: a string converts to both, and a
        // key node is never made of it)
        template<class K>
        requires std::same_as<K, yaml> || std::same_as<K, std::nullptr_t>
        yaml operator[](const K& key) const noexcept {
            return _at(yaml(key));
        }
        bool contains(const yaml& key) const noexcept;

        SGCL_API slice<const yaml> elements() const noexcept;
        SGCL_API slice<const member> members() const noexcept;

        // New versions: the mapping with the key set (a sequence's element
        // at an integer index, one past the end appending), without it, the
        // sequence with an element at its end (of null, a sequence of one)
        SGCL_API yaml set(const yaml& key, const yaml& value) const noexcept;
        SGCL_API yaml erase(const yaml& key) const noexcept;
        SGCL_API yaml push_back(const yaml& value) const noexcept;

        // Deep: scalars by their kind and the value it reads (0x10 is 16, 1e1
        // is 10.0, every .nan one value; past 64 bits a decimal and an 0x or
        // 0o of one value stay apart), strings by their characters,
        // mappings as sets of members, the tags alike
        friend bool operator==(const yaml& a, const yaml& b) noexcept {
            return a._equals(b);   // rules-lint: ok _equals walks by a stack; it calls == again only for two keys of one mapping of one keyed hash, which a parse never makes (equal keys refused or replaced, unequal ones collide by 2^-64 under the per-process key): its depth is not the input's
        }

        // A string node of these characters with no tag, in either order (a
        // node is text; == keeps the node's meaning: 8080 is no "8080")
        friend bool operator==(const yaml& a, const string& b) noexcept {
            return a._equals(yaml(b));
        }

        // The same of a literal or a pointer to characters, as yaml(b) reads it
        friend bool operator==(const yaml& a, const char* b) noexcept {
            return a._equals(yaml(b));
        }

        // The same of a slice of characters, in either order: one of its
        // own, so that the text provider's comparison of a slice with a
        // text (by the node's text: 8080 would equal "8080") never stands
        // for a node (DESIGN 785)
        friend bool operator==(const yaml& a, const string_slice& b) noexcept {
            return a._equals(yaml(string(b)));
        }

        // The same of a slice of mutable characters (a vector<char>'s or a
        // managed array's as_slice()): text too, through the same provider,
        // so one of its own as well (DESIGN 785)
        friend bool operator==(const yaml& a, const slice<char>& b) noexcept {
            return a == string_slice(b);
        }

        // No order of a node against text: a node is text by its
        // as_string(), and the text provider's <=> would order it by that
        // text, while == above keeps the node's meaning; s < j does not
        // compile, in either order (DESIGN 785)
        friend std::strong_ordering operator<=>(const yaml&, const string&) = delete;
        friend std::strong_ordering operator<=>(const yaml&, const string_slice&) = delete;
        friend std::strong_ordering operator<=>(const yaml&, const slice<char>&) = delete;
        friend std::strong_ordering operator<=>(const yaml&, const char*) = delete;

        size_t hash() const noexcept;

    private:
        friend struct detail::YamlAccess;
        friend class detail::YamlParser;
        friend class detail::YamlWriter;
        friend struct detail::DocumentAccess;

        // For mixin::document_ops: the value of a boolean or a number node
        // from its kept text, and a text read as a number of the core
        // schema (§10.3.2: 0x, 0o, .inf, .nan)
        SGCL_API detail::DocumentNumber _number() const noexcept;
        SGCL_API static detail::DocumentNumber _read_number(std::string_view text) noexcept;

        static constexpr uint8_t Tagged = 1;

        tracked_ptr<const void> _ptr;   // a scalar's text, a collection's buffer, or a YamlTagged
        uint64_t _bits = 0;             // a collection's count
        kind _kind = kind::null;
        uint8_t _flags = 0;

        SGCL_INLINE_HOT yaml(kind k, const string& text) noexcept
        : _ptr(text.as_slice().owner()), _kind(k) {
        }

        SGCL_API const tracked_ptr<const void>& _payload() const noexcept;

        SGCL_INLINE_HOT string _text() const noexcept {
            return sgcl::detail::StringAccess::over<string>(_payload());
        }

        SGCL_INLINE_HOT const yaml* _elements() const noexcept {
            return static_cast<const yaml*>(_payload().get());
        }

        const member* _members() const noexcept;
        SGCL_API size_t _find(const yaml& key) const noexcept;
        SGCL_API yaml _at(const yaml& key) const noexcept;
        SGCL_API bool _equals(const yaml& o) const noexcept;
        SGCL_API size_t _hash(std::unordered_map<const void*, size_t>* memo) const noexcept;
    };

    static_assert(sizeof(yaml) == 24, "a yaml is a pointer, a word and a kind");

    struct yaml::member {
        yaml key;
        yaml value;
    };

    namespace detail {
        // A node under an application's tag: the tag and the node's own
        // pointer
        struct YamlTagged {
            string tag;
            tracked_ptr<const void> payload;
        };

        struct YamlAccess {
            template<class T>
            static tracked_ptr<const void> buffer(const T* first, size_t n) noexcept {
                tracked_ptr<const void> owner;
                if (n) {
                    T* p = json_buffer<T>(n, owner);
                    for (size_t i = 0; i < n; ++i) {
                        Maker<T>::construct(p + i, first[i]);
                    }
                }
                return owner;
            }

            SGCL_API static yaml scalar(yaml::kind k, const string& text) noexcept;

            SGCL_API static yaml collection(yaml::kind k, tracked_ptr<const void> owner, size_t n) noexcept;

            // to_json; collided, when given, set when two keys of a mapping
            // gave one JSON key (1 and "1", true and "true"), the last kept
            SGCL_API static json to_json(const yaml& top, bool* collided) noexcept;

            SGCL_API static yaml with_tag(const yaml& v, const string& tag) noexcept;
        };

        // The core schema (§10.3.2): what a plain scalar's text reads as
        SGCL_API bool yaml_digits(std::string_view s, size_t from, bool (*ok)(char)) noexcept;

        SGCL_API yaml::kind yaml_resolve(std::string_view s) noexcept;

        // An integer's text as its sign and magnitude, false past 64 bits
        SGCL_API bool yaml_integer(std::string_view s, bool& negative, uint64_t& magnitude) noexcept;

        SGCL_API optional<double> yaml_float(std::string_view s) noexcept;

        // An integer of 0x or 0o past 64 bits as the nearest double: the
        // first 61 to 64 bits of its magnitude, the bits after them only
        // as whether any is set (which rounds as the bits would), scaled
        // by a power of two, both exact steps
        SGCL_API double yaml_wide_integer(std::string_view s) noexcept;

        // An integer's text as JSON writes it: no '+', no leading zeros
        // (YAML's 007 and +7 are 7), the digits of a decimal past 64 bits
        SGCL_API std::string yaml_decimal_text(std::string_view t) noexcept;

        // An integer past 64 bits as one text for each value, for the
        // equality, the hash and a JSON key: a decimal without '+' and
        // leading zeros; a 0x one without leading zeros after its prefix and
        // with its digits in lower case; a 0o one as that 0x one (its bits
        // regrouped: linear). Decimal and the powers of two are not
        // converted into each other (that conversion is quadratic in the
        // digits): 0x10000000000000000 and 18446744073709551616 stay two keys
        SGCL_API std::string yaml_wide_text(std::string_view t) noexcept;

        // The text of a float as the core schema reads it back
        SGCL_API std::string yaml_float_text(double d) noexcept;
    }

    // --- making ---

    inline yaml::yaml(double d) noexcept
    : yaml(kind::floating, string(detail::yaml_float_text(d))) {
    }

    inline yaml yaml::sequence(std::initializer_list<yaml> elements) noexcept {
        return detail::YamlAccess::collection(kind::sequence, detail::YamlAccess::buffer(elements.begin(), elements.size()), elements.size());
    }

    inline yaml yaml::mapping(std::initializer_list<member> members) noexcept {
        return detail::YamlAccess::collection(kind::mapping, detail::YamlAccess::buffer(members.begin(), members.size()), members.size());
    }

    inline const yaml::member* yaml::_members() const noexcept {
        return static_cast<const member*>(_payload().get());
    }



    inline bool yaml::contains(const yaml& key) const noexcept {
        return _find(key) != size_t(-1);
    }

    // --- values ---

    // --- equality and hash: without recursion ---

    inline size_t yaml::hash() const noexcept {
        return _hash(nullptr);
    }

    // The hash in post-order on a stack of its own, never by recursion: a
    // key 30 000 levels deep through aliases is hashed on a thread of a
    // 512 KB stack. Every step through the per-process key (KeyedHash): a
    // scalar's value, a sequence's elements folded in order with
    // KeyedHash::combine, a mapping's members' pairs combined, so that keys
    // that share one hash cannot be made ahead (an unkeyed, invertible mix
    // let n crafted keys [a, b] share one: n² comparisons in the parse and
    // in ==). A sequence's hash mixes its elements' in order; a
    // mapping's sums its members' pairs, so that the order of its members
    // does not count (equal mappings, equal hashes). With `memo` (the
    // parser's), the hash of a collection met before is taken from it by
    // the collection's pointer: a key that holds keys that are collections
    // is hashed once a level, not again at every level above (a nesting of
    // d such keys costs n, not d·n), and an alias's node once.

    // --- the parse ---

    namespace detail {
        class YamlParser {
        public:
            YamlParser(std::string_view text, const yaml::options& o) noexcept
            : _text(text), _s(text), _o(o) {
            }

            SGCL_API expected<vector<yaml>, error> all() noexcept;

        private:
            struct Anchored {
                yaml node;
                size_t size;
                uint32_t height;   // the collections inside one another in it, through its aliases (0: a scalar)
            };

            std::string_view _text;
            YamlScanner _s;
            const yaml::options& _o;
            std::map<std::string, std::string> _handles;
            map<string, Anchored> _anchors;   // the nodes are handles: a managed map
            size_t _alias_nodes = 0;
            uint32_t _deepest = 0;   // the deepest collection reached so far, through aliases too (an anchor's height)
            std::unordered_map<const void*, size_t> _hashes;   // the hashes of the collections in keys, by pointer
            vector<yaml> _dropped;                             // the nodes a duplicate key dropped (see _put)
            bool _saw_version = false;
            error _e;
            bool _failed = false;

            SGCL_API bool _peek(const YamlToken*& t) noexcept;

            SGCL_API bool _next(YamlToken& t) noexcept;

            SGCL_API unexpected<error> _fail(errc code, size_t at, const char* text) noexcept;

            SGCL_API unexpected<error> _failure() noexcept;

            SGCL_API bool _error(errc code, size_t at, const char* text) noexcept;

            static constexpr std::string_view Core = "tag:yaml.org,2002:";

            // The tag of a token, its handle resolved
            SGCL_API bool _resolve_tag(const YamlToken& t, std::string& out) noexcept;

            SGCL_API static bool _ends_node(YamlTok t) noexcept;

            // A scalar of the token and its tag
            SGCL_API bool _scalar(const YamlToken& t, const std::string& tag, bool has_tag, yaml& out) noexcept;

            // A collection's tag: the core's checked and dropped, another kept
            SGCL_API bool _collection_tag(yaml& node, std::string_view tag, bool has_tag, size_t at) noexcept;

            static void _add(size_t& size, size_t more) noexcept {
                size = size + more < size ? size_t(-1) : size + more;
            }

            // The hashes of a mapping's keys, beside its members: a line of
            // them while the mapping is small, a table of them past 16 (a
            // key is compared with those of its hash alone, not with all:
            // a mapping of n keys costs n, not n²)
            struct YamlKeys {
                std::vector<size_t> hashes;
                std::unordered_multimap<size_t, size_t, sgcl::detail::KeyedHash> index;   // hash -> member, past 16; keyed: a
                                                                                        // number's hash has no key of its own
            };

            // A member added, its key compared with the others' by their
            // hashes first
            SGCL_API bool _put(vector<yaml::member>& ms, YamlKeys& keys, const yaml& key, const yaml& value, size_t at) noexcept;

            // One node: its properties, then its content; size, the nodes it
            // holds counting through its aliases. A collection is read by
            // frames on _open (DESIGN 1456: the depth the text chooses lies
            // there, never on the thread's stack), the nodes inside it to
            // its end
            SGCL_API bool _node(bool block, bool indentless, uint32_t depth, yaml& out, size_t& size) noexcept;

            // A node from its properties: 0 failed, 1 a collection opened
            // (a frame on _open), 2 read whole into out and size (a scalar,
            // an alias, an empty node)
            SGCL_API int _start(bool block, bool indentless, uint32_t depth, yaml& out, size_t& size) noexcept;

            // The same, or null when the next token ends a node before one
            // begins
            SGCL_API int _maybe_start(bool block, bool indentless, uint32_t depth, yaml& out, size_t& size) noexcept;

            // The innermost collection read on until it opens another (1),
            // fails (0), or ends (2: its node in out and size, its frame
            // gone, its tag and anchor taken)
            SGCL_API int _step(yaml& out, size_t& size) noexcept;

            // A node read inside the innermost collection, into it
            SGCL_API bool _deliver(const yaml& node, size_t size) noexcept;

            // The node of the innermost collection, its frame gone
            SGCL_API bool _close(yaml& out, size_t& size) noexcept;

            // A collection being read: its kind, where it stands (Loop, or
            // a key read and its value next), what its next node is
            // (an element, a key, a value; a flow sequence's pair's key or
            // value), its depth and size, its node's properties. What it
            // gathered lies in the slots of its level (its index on _open):
            // the elements, the members and their keys' hashes, the key of
            // the member being read. The slots are kept for the next
            // collection of that level. Its anchor's and its tag's text lie
            // in _props, the frames of the collections it lies in before
            // them (pitfall 9: a frame holds where its text begins, never
            // the text), so a frame copies as bytes and the first levels'
            // frames lie in the parser on its caller's stack
            enum class Collection : uint8_t { block_sequence, indentless_sequence, block_mapping, flow_sequence, flow_mapping };
            enum class Expect : uint8_t { element, key, value, pair_key, pair_value };

            struct Open {
                Collection kind;
                bool after_key = false;   // a mapping's key (a pair's) read, its value next
                bool first = true;        // a flow collection before its first entry
                bool has_anchor = false;
                bool has_tag = false;
                Expect expect = Expect::element;
                uint32_t depth = 0;            // the collection's: its node's depth + 1
                uint32_t outer_deepest = 0;    // _deepest before its node, an anchored one's
                size_t at = 0;                 // its node's place
                size_t size = 1;
                size_t key_at = 0;
                size_t key_size = 1;
                size_t props = 0;         // where its anchor's text begins in _props, its tag's after it, to the end
                size_t anchor_size = 0;
            };

            sgcl::detail::SmallVector<Open, 8> _open;
            std::string _props;   // the open collections' anchors and tags, the outermost's first
            vector<vector<yaml>> _elements_at;
            vector<vector<yaml::member>> _members_at;
            vector<yaml> _key_at;
            std::vector<YamlKeys> _keys_at;

            // The slots of a level made empty for a new collection, those
            // of its kind (a mapping's members and keys, a sequence's
            // elements)
            SGCL_API void _level(size_t level, bool mapping);
        };
    }

    // --- writing ---

    namespace detail {
        // The bytes of a character YAML does not allow raw at s[i] (a C1
        // control but NEL, U+FFFE, U+FFFF); 0 for any other
        SGCL_API size_t yaml_unprintable(std::string_view s, size_t i) noexcept;

        // Whether a string reads back as itself written plain
        SGCL_API bool yaml_plain_safe(std::string_view s, bool key) noexcept;

        SGCL_API void yaml_double_quoted(std::string& out, std::string_view s) noexcept;

        // Whether a string is written as a literal block: lines of
        // printable text, and a line with content first
        SGCL_API bool yaml_literal(std::string_view s) noexcept;

        class YamlWriter {
        public:
            std::string out;

            // The scalar written after what the line holds; indent, the
            // column a block scalar's lines start at
            SGCL_API void scalar(const yaml& y, size_t indent, bool key);

            SGCL_API static bool _uri_char(char c) noexcept;

            // a shorthand's suffix: the characters of a URI but '!' and the flow indicators
            SGCL_API static bool _shorthand(std::string_view s) noexcept;

            // A tag as it reads back: !!name, !name, or !<...> with the
            // characters a URI has not %-escaped
            SGCL_API void _tag(const std::string& tag);

            static bool _compact(const yaml& y) noexcept {
                return (y.is_sequence() || y.is_mapping()) && !y.empty();
            }

            // A flow form of a node on one line (a key that is a collection,
            // an empty collection)
            SGCL_API void flow(const yaml& top);

            // A document in block style, without recursion
            SGCL_API void document(const yaml& top);
        };
    }

    // --- JSON ---

    namespace detail {
        // A key of a mapping as a JSON key: a string its characters, an
        // integer its decimal (0x10 is "16", as a map<int, T> reads it; one
        // of 0x or 0o past 64 bits its text without leading zeros), a
        // collection its flow form, anything else its YAML text
        SGCL_API string yaml_json_key(const yaml& k) noexcept;

    }
}

template<>
struct std::hash<sgcl::encoding::yaml> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::encoding::yaml& y) const noexcept {
        return y.hash();
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::yaml) == 24);
    static_assert(alignof(sgcl::encoding::yaml) == 8);
}
#endif
// ABI layout end
