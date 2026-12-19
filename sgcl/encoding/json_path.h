//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/parse_stack.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/regex_ast.h>
#include <sgcl/txt/regex.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// JSONPath (RFC 9535): a query of a JSON value, compiled once and run over
// any number of values: $.store.book[?@.price < 10].title. Every selector of
// the RFC — names, the wildcard, indexes, slices, filters with comparisons,
// &&, ||, ! and the five functions (length, count, match, search, value),
// match and search over I-Regexp (RFC 9485) through txt::regex — and the
// normalized paths of the nodes it selects. A query the RFC calls not well
// typed (a comparison with a query that selects more than one node, a
// function of the wrong type of argument) is refused when it is compiled,
// as the RFC asks, never when it runs.
namespace sgcl::inline v1::encoding {
    namespace detail {
        struct JsonPathData;
    }

    class json_path {
    public:
        using error = encoding::error;

        // A node selected: its normalized path ($['store']['book'][0]) and
        // its value
        struct node {
            string path;
            json value;
        };

        // "$": the value itself
        SGCL_API json_path() noexcept;

        // parse's query, or bad_expected_access<encoding::error>
        SGCL_API explicit json_path(const string& query);

        // A query of RFC 9535: errc::syntax at its place for one that is
        // not, or that is not well typed
        SGCL_API static expected<json_path, error> parse(const string& query) noexcept;

        // The values the query selects, in its order
        SGCL_API vector<json> select(const json& value) const noexcept;

        // The same with their normalized paths
        SGCL_API vector<node> nodes(const json& value) const noexcept;

        // How far a run may go, the work counted in nodes: the nodes the
        // query's segments select in all, each selector's, each element a
        // filter tests and the work of its test (a string read or
        // compared, or a number kept as its text, a node for every 64
        // bytes; a regex's run a node for every 64 of bytes x
        // instructions, a class instruction counting its class's items too
        // (five times each under the fold);
        // each pair of values two arrays or objects
        // compare), and those its descendant segments
        // visit, the queries of its filters included
        // ($..*..*..* selects O(n·d^k), $[?$..x] visits n² of a value of n
        // nodes; RFC 9535 §4 asks a bound), and in nodes() a node more for
        // every whole 32 bytes of the normalized path of each node a
        // segment selects (a path is as long as its node is deep; a node
        // with a long key can be refused under a small bound that select()
        // keeps), errc::limit_exceeded past it
        struct options {
            size_t max_nodes = size_t(1) << 20;
        };

        // select and nodes within o's bound: the values or the nodes, or
        // limit_exceeded
        SGCL_API expected<vector<json>, error> select(const json& value, const options& o) const noexcept;
        SGCL_API expected<vector<node>, error> nodes(const json& value, const options& o) const noexcept;

        // Whether the query selects at most one node: names and indexes
        // alone ($.a[0].b), which RFC 9535 calls a singular query
        SGCL_API bool singular() const noexcept;

        // The query as it was given
        string to_string() const noexcept;

    private:
        SGCL_API static error _too_many(const options& o) noexcept;

        tracked_ptr<const detail::JsonPathData> _data;
    };

    namespace detail {
        // --- the compiled query ---

        struct JpSelector {
            enum class Kind : uint8_t {
                name,
                wildcard,
                index,
                slice,
                filter
            };

            Kind kind = Kind::name;
            bool has_start = false;
            bool has_end = false;
            uint32_t filter = 0;     // a filter: its logical expression's code, in fragments; an index or a slice: JsonPathData::slices[filter]
            uint32_t name_at = 0;    // the name: JsonPathData::names[name_at, + name_size)
            uint32_t name_size = 0;
        };

        // An index (in `index`), or a slice's bounds
        struct JpSlice {
            int64_t index = 0;   // the index; the slice's start
            int64_t end = 0;
            int64_t step = 1;
        };

        // A segment: JsonPathData::selectors[first, + count)
        struct JpSegment {
            bool descendant = false;
            bool filtered = false;   // a selector of it is a filter: its run may run code
            uint32_t first = 0;
            uint32_t count = 0;
        };

        // A query: JsonPathData::segments[first, + count). The segments,
        // selectors and names of all queries are in the data's lists, each
        // query's together, so that a query costs a few words
        struct JpQuery {
            bool relative = false;   // @ rather than $
            uint32_t first = 0;
            uint32_t count = 0;
        };

        // The functions of RFC 9535 §2.4 and their types
        enum class JpFunction : uint8_t {
            length,   // (ValueType) -> ValueType
            count,    // (NodesType) -> ValueType
            match,    // (ValueType, ValueType) -> LogicalType
            search,
            value     // (NodesType) -> ValueType
        };

        // The comparisons of §2.3.5.1
        enum class JpCompare : uint8_t {
            eq,
            ne,
            lt,
            le,
            gt,
            ge
        };

        // A filter's logical expression is compiled to code in reverse
        // Polish notation (DESIGN 549), run by a loop over a stack of values
        // (JsonPathRun): no recursion on the thread's stack however long a
        // chain of && and || or however deep the parentheses. || and &&
        // stop at the first operand that decides, by a jump; a query of the
        // expression runs as a frame of the run's own stack, a filter of a
        // query inside a filter so a few frames more, never the thread's.
        enum class JpOp : uint8_t {
            literal,     // push literals[arg]
            value,       // the node queries[arg] selects when it selects one, else Nothing
            test,        // whether queries[arg] selects a node
            count,       // count(): how many nodes queries[arg] selects
            length,      // length() of the top
            compare,     // the top two compared by `compare`
            not_,        // ! of the top
            or_jump,     // the top true: on at arg; else it is popped
            and_jump,    // false: on at arg; else popped
            text_jump,   // match, search: the top no string: false, and on at arg (the pattern not taken)
            match,       // the pattern on top against the text under it
            search,
            match_re,    // regexes[arg] against the top
            search_re
        };

        struct JpCode {
            JpOp op = JpOp::literal;
            JpCompare compare = JpCompare::eq;
            uint32_t arg = 0;   // an index; a jump's place from the fragment's start
        };

        // The code of one filter: code[begin, end)
        struct JpFragment {
            uint32_t begin = 0;
            uint32_t end = 0;
        };

        // The compiled query: its lists in managed memory, as the state that
        // holds them (DESIGN 886), so that a query let go of keeps nothing
        // the collector's trigger does not count
        struct JsonPathData {
            string text;
            JpQuery top;
            uint32_t depth = 0;   // the brackets one in another at most: the frames a run holds at once
            vector<JpQuery> queries;
            vector<JpSegment> segments;
            vector<JpSelector> selectors;
            vector<JpSlice> slices;
            vector<char> names;
            vector<JpCode> code;
            vector<JpFragment> fragments;
            vector<json> literals;
            vector<optional<txt::regex>> regexes;   // a pattern I-Regexp refuses: nullopt, which matches nothing

            std::span<const JpSegment> segments_of(const JpQuery& q) const noexcept {
                return {segments.data() + q.first, q.count};
            }

            std::span<const JpSelector> selectors_of(const JpSegment& s) const noexcept {
                return {selectors.data() + s.first, s.count};
            }

            const JpSlice& slice_of(const JpSelector& s) const noexcept {
                return slices[s.filter];
            }

            std::string_view name(const JpSelector& s) const noexcept {
                return std::string_view(names.data() + s.name_at, s.name_size);
            }

            // Names and indexes alone: a query that selects at most one node
            SGCL_API bool singular(const JpQuery& q) const noexcept;
        };

        // --- I-Regexp (RFC 9485) as txt::regex ---

        // The pattern in txt::regex's syntax: '.' as [^\n\r], ^ and $ (which
        // I-Regexp has no anchors for) as themselves; nullopt for a pattern
        // that is not I-Regexp. Both functions match the whole of it or
        // search for it, so no anchor is needed
        class IRegexp {
        public:
            explicit IRegexp(std::string_view p) noexcept
            : _p(p) {
            }

            SGCL_API optional<std::string> translate();

        private:
            // The groups one in another a pattern may have. Not this
            // translation's bound (a loop, below), but txt::regex's: it
            // reads a pattern by recursion, a few frames a group, and on a
            // thread of 128 KB overflows the stack at about 64 groups in
            // Debug (compiled and matched from a filter) and 200 in Release.
            // Until it runs on a stack of its own (DESIGN 549, batch B4) a
            // pattern deeper than this is refused here, as it was, and
            // matches nothing
            static constexpr size_t MaxGroups = 64;

            // The branches of the pattern and of each group in it, a loop
            // with a count of the groups open, not a call a group (DESIGN
            // 549). A group's quantifier is read when it closes, as an
            // atom's after it
            SGCL_API bool _branches();

            // What may follow an atom: *, +, ?, {n}, {n,}, {n,m}
            SGCL_API bool _quantifier();

            // An atom but a group (_branches opens those)
            SGCL_API bool _atom();

            // A character that stands for itself, escaped where txt::regex
            // gives it a meaning
            SGCL_API void _literal_char();

            // \ and what follows: the single-character escapes, \p{..} and
            // \P{..} of the general categories
            SGCL_API bool _escape(bool in_class);

            // [..], [^..]: characters, ranges, escapes; a '-' first or last
            SGCL_API bool _class();

            SGCL_API bool _class_char();

            std::string_view _p;
            size_t _i = 0;
            std::string _out;
        };

        SGCL_API optional<txt::regex> iregexp_compile(std::string_view pattern);

        // The same under ceilings of the caller's, on the program's memory
        // in instructions' worth and on the compiler's steps
        // (txt::detail::RegexAccess): in `cost` what it cost or would have
        // (its units counted before the program is written), and whether
        // these ceilings refused it (cost.over)
        SGCL_API optional<txt::regex> iregexp_compile(std::string_view pattern, size_t max_units, size_t max_steps,
                                                      txt::detail::RegexCost& cost);

        // --- the parser ---

        class JsonPathParser {
        public:
            JsonPathParser(std::string_view q, JsonPathData& d) noexcept
            : _q(q), _d(d) {
            }

            SGCL_API bool parse(error& failed);

        private:
            static constexpr int64_t MaxInt = (int64_t(1) << 53) - 1;

            enum class Type : uint8_t {
                value,
                logical,
                nodes
            };

            SGCL_API bool _fail(error& failed, size_t at, const char* words);

            SGCL_INLINE_HOT static bool _blank(char c) noexcept {
                return c == ' ' || c == '\t' || c == '\n' || c == '\r';
            }

            SGCL_API void _space() noexcept;

            bool _at(char c) const noexcept {
                return _i < _q.size() && _q[_i] == c;
            }

            // --- the query: frames on a stack of its own ---
            //
            // The grammar of RFC 9535 read one character after another in
            // the order a descent through its rules reads them, so that an
            // error is the same one at the same place; the nesting of the
            // rules (a filter's query, its filter, a group in parentheses, a
            // function's argument) is a stack of frames on the heap
            // (_kinds), not the thread's, and a query is as deep as its
            // text is long (DESIGN 549). A filter's expression is written as
            // code in reverse Polish notation as it is read: an operand's
            // code, then an operator's; && and || jump past the rest of
            // their conjunction or disjunction once an operand decides.

            // A comparable or a test: a literal, a query, a function; its
            // type, and whether a query is singular
            struct Operand {
                uint32_t code = 0;   // its first instruction on _pending (a query's one, made a value or a test where it is used)
                uint32_t ref = 0;    // a literal's index
                bool literal = false;
                bool query = false;
                bool singular = false;
                Type type = Type::value;   // of a function
                bool function = false;
            };

            // What the compiled query will hold, counted over its text (a
            // string's contents skipped), so that its lists are allocated
            // once at about their size, a token counted only where the
            // grammar lets it make it (fix-jsonpath-reserve): a segment for
            // a '[' or '.' where a segment may start, a selector for each
            // selector of a bracket and a shorthand's name, a slice for an
            // index or a slice, a query for an '@' or '$' operand, a filter
            // for a '?' selector, an instruction for each operand and
            // operator of a filter and each call but count() and value()
            // (and match's or search's jump past a pattern that is no
            // literal)
            SGCL_API void _reserve();

            // The frames, each kind on a stack of its own, so that a level
            // of nesting costs only what its kind holds; _kinds says which
            // stack the frame on top is on. A query's segments and
            // selectors are on stacks of their own too (_segments,
            // _selectors), the ones of the queries inside its filters over
            // them until those end
            enum class Kind : uint8_t {
                query,      // the segments after $ or @
                group,      // a logical expression: a filter's, or one in ( )
                function
            };

            struct QueryFrame {
                uint32_t segments = 0;    // its segments on _segments from here, the one being read last
                uint32_t selectors = 0;   // their selectors on _selectors from here
                uint32_t filter = 0;      // the filter selector whose expression is being read
                uint8_t state = 0;
                bool top = false;
                bool relative = false;
            };

            struct GroupFrame {
                uint32_t ands = 0;               // its conjunction's jumps on _ands from here
                uint32_t ors = 0;                // its jumps on _ors from here
                uint32_t at_lo = 0;              // where a basic expression, a '!', a comparison's right operand started (48 bits)
                uint16_t at_hi = 0;
                uint8_t state = 0;
                JpCompare compare = JpCompare::eq;
                bool filter_group : 1 = false;   // a filter's whole expression: code of its own from _fragment, the one around it on _outer
                bool negate : 1 = false;         // !( )

                size_t at() const noexcept {
                    return size_t(at_lo) | size_t(at_hi) << 32;
                }

                SGCL_API void set_at(size_t at) noexcept;
            };

            struct FnFrame {
                size_t arg_at = 0;
                uint32_t text_jump = 0;
                JpFunction fn = JpFunction::length;
                Type params[2] = {Type::value, Type::value};
                Type result = Type::value;
                uint8_t count = 1;
                uint8_t k = 0;
                uint8_t state = 0;
                Operand args[2];
            };

            SGCL_API bool _run(error& failed);

            // The frame on top off its stack
            SGCL_API void _pop() noexcept;

            // A name written to the data's names
            SGCL_API void _name(JpSelector& sel, std::string_view name);

            SGCL_API void _emit(JpOp op, uint32_t arg = 0, JpCompare compare = JpCompare::eq);

            // The jumps on `jumps` from `from` made to land here
            SGCL_API void _land(sgcl::detail::ParseStack<uint32_t, 8>& jumps, uint32_t from) noexcept;

            // The segments after $ or @: white space before each
            SGCL_API bool _query(QueryFrame& f, error& failed);

            // A query's segments read: the whole query's, or a filter's
            // query, an operand of its expression (a test, a value, a
            // function's argument: its instruction a test until then). Its
            // segments and selectors go to the data's lists, together
            SGCL_API bool _query_done();

            // member-name-shorthand: ALPHA, _, or past ASCII, then digits too
            SGCL_API bool _shorthand(std::string& name);

            SGCL_API bool _selector(JpSelector& sel, bool& filter, error& failed);

            // int = "0" / (["-"] DIGIT1 *DIGIT), within I-JSON's range
            SGCL_API bool _int(int64_t& v, error& failed);

            // A string literal in single or double quotes
            SGCL_API bool _string(std::string& out, error& failed);

            SGCL_API bool _hex4(uint32_t& u);

            SGCL_API static void _utf8(std::string& out, uint32_t u);

            // A logical expression: a filter's (its code a fragment of its
            // own), or one in parentheses (`negate`: after a '!')
            SGCL_API void _group_begin(bool filter, bool negate);

            // logical-or-expr: logical-and-exprs between ||, each basic-exprs
            // between &&; a basic-expr a paren-expr, a comparison or a test
            SGCL_API bool _group(GroupFrame& f, error& failed);

            // A logical expression read: a filter's made a fragment, one in
            // parentheses closed
            SGCL_API bool _group_done(error& failed);

            SGCL_API bool _comparison(JpCompare& op) noexcept;

            // A comparable: a literal, a singular query (its value), a
            // function of ValueType
            SGCL_API bool _comparable(const Operand& o, size_t at, error& failed);

            // A test: a query (whether it selects anything) or a function of
            // LogicalType or NodesType
            SGCL_API bool _test(const Operand& o, size_t at, error& failed);

            // An operand: a literal at once (given to the frame on top), a
            // query or a function a frame of its own
            SGCL_API bool _operand(error& failed);

            SGCL_API bool _literal(Operand& o, json v);

            // number = (int / "-0") [ frac ] [ exp ]
            SGCL_API bool _number(Operand& o, error& failed);

            // A function's name and '(': its arguments a frame of their own
            SGCL_API bool _function_begin(std::string_view name, size_t at, error& failed);

            // A function's arguments, one after another, each an operand
            // (a logical argument would be a logical expression; the
            // functions of the RFC take none); then its code: length() after
            // its argument's, count() and value() their query's own
            // instruction, match() and search() the text's code, a jump past
            // the pattern when the text is no string, the pattern's code and
            // the match (or, the pattern a literal, the regex compiled once)
            SGCL_API bool _function(FnFrame& f, error& failed);

            SGCL_API bool _function_done(error& failed);

            // The instructions the query's patterns may compile to in all
            // (fix-fuzz-five B8): one pattern of txt::regex's own most
            // (MaxRegexInsts, 20 000), and 2 for every byte of the query.
            // A counted repetition spells a few bytes out to thousands
            // ((x{100}){150}: 13 bytes, 15 003 instructions, 240 KB), and
            // nothing bounded their sum: 50 distinct such patterns in a
            // query of 1 442 bytes held 24 MB. An instruction is 16 bytes
            // and a program's room at most twice what it holds (doubling),
            // so 2 a byte keep a query's programs to 64 bytes a byte past
            // the first; past it errc::limit_exceeded at the pattern. A
            // program's classes count by their bytes, 16 an instruction
            // (txt::detail::RegexAccess::units, fix-regex-class-memory): a
            // class is 48 bytes and its items 16 each, and the budget
            // counting instructions alone let a query of '.'s (each
            // [^\n\r], a class) hold 460 bytes a byte
            SGCL_INLINE_HOT size_t _pattern_budget() const noexcept {
                return txt::detail::MaxRegexInsts + 2 * _q.size();
            }

            // The compiler's steps the query's patterns may take in all
            // (B9): a body that writes nothing turns without an instruction
            // ((((){46}){46}){46}: 97 336 turns, a program of 3, 0.3 ms),
            // so instructions alone did not bound the work: 1 500 distinct
            // such patterns in 53 KB took 35.6 s in the fuzzing's build.
            // One pattern at txt::regex's own ceilings (100 000 turns and
            // 1 000 000 visits), and 64 for every byte of the query
            SGCL_INLINE_HOT size_t _step_budget() const noexcept {
                return txt::detail::MaxRegexExpansion + txt::detail::MaxRegexVisits + 64 * _q.size();
            }

            std::string_view _q;
            JsonPathData& _d;
            size_t _i = 0;
            // the patterns compiled, by their text (views of the literals
            // in _d), each compiled once a query; and their instructions'
            // worth (RegexAccess::units) and steps
            ::sgcl::detail::KeyIndex _patterns;
            size_t _pattern_units = 0;
            size_t _pattern_steps = 0;
            sgcl::detail::ParseStack<Kind, 16> _kinds;       // the kind of each frame, the top last
            sgcl::detail::ParseStack<QueryFrame, 4> _queries;
            sgcl::detail::ParseStack<GroupFrame, 4> _groups;
            sgcl::detail::ParseStack<FnFrame, 2> _fns;
            sgcl::detail::ParseStack<JpSegment, 8> _segments;     // the segments of the queries being read
            sgcl::detail::ParseStack<JpSelector, 8> _selectors;   // their selectors
            Operand _delivered;                   // the operand the frame below takes when the one on top ends
            uint32_t _delivered_filter = 0;       // the fragment of a filter's expression, to its query
            sgcl::detail::ParseStack<JpCode, 32> _pending;   // the code of the filters being read, the innermost last
            uint32_t _fragment = 0;         // the innermost one's start on _pending
            sgcl::detail::ParseStack<uint32_t, 8> _outer; // the fragments around it
            sgcl::detail::ParseStack<uint32_t, 8> _ands;    // the jumps of the conjunctions being read, to land at their ends
            sgcl::detail::ParseStack<uint32_t, 8> _ors;     // of the disjunctions
        };

        // --- the evaluation ---

        // The normalized path of a member's name (RFC 9535 §2.7)
        SGCL_API void jp_path_name(std::string& p, std::string_view name);

        SGCL_API void jp_path_index(std::string& p, size_t i);

        // A node during the walk: the value and, when asked, its path
        struct JpNode {
            json value;
            std::string path;
        };

        // A level of a descendant segment's walk: a node visited and the
        // place of its child to visit next (the walk holds one per level
        // above the node it visits, never every child of an array: memory
        // O(depth), not O(elements)). A child's path is made in the walk's
        // one buffer when it is visited, its step from this node's index
        // or member's name (pitfall 10)
        struct JpCursor {
            json value;
            size_t next = 0;
        };

        // A value of a filter's expression on the run's stack: a
        // comparable (Nothing when !present) or a logical value
        struct JpValue {
            bool present = false;
            json value;
            bool logical = false;
        };

        class JsonPathRun {
        public:
            // max_nodes: the nodes the segments of the query and of the
            // queries in its filters may visit or select in all (SIZE_MAX:
            // no bound)
            JsonPathRun(const JsonPathData& d, const json& root, bool paths, size_t max_nodes = SIZE_MAX) noexcept
            : _d(d), _root(root), _paths(paths), _max(max_nodes) {
            }

            // Whether the evaluation stopped past max_nodes (its nodes then
            // are not the query's)
            SGCL_INLINE_HOT bool over() const noexcept {
                return _over;
            }

            // The nodes of a query from a start (the root or @). A query in
            // a filter, and a filter's code, are frames on the run's own
            // stacks, not calls: a filter of a query inside a filter ... is
            // as deep as the query's text is long, never the thread's stack
            SGCL_API void query(const JpQuery& q, const json& start, std::string start_path, vector<JpNode>& out);

        private:
            // The run's frames, each kind on a stack of its own and holding
            // only its kind's fields (plain data; the values of the tree
            // they work on are on the managed stacks _lists and _todo, the
            // frames hold their places). A query's nodes are _lists[now_b,
            // next_b), the ones its segment selects after them, moved down
            // when the segment ends; a query inside a filter puts its own
            // over them and they are gone when its filter has its answer
            enum class Kind : uint8_t {
                query,
                code
            };

            // A query frame's states (_query; _select leaves Filtered when
            // a filter's code is to run for an element)
            enum QueryState : uint8_t {
                Segment,
                Node,
                AfterNode,
                Descend,
                Visit,
                AfterDescend,
                Select,
                Filtered
            };

            struct QueryFrame {
                const JpQuery* q = nullptr;
                size_t now_b = 0;
                size_t next_b = 0;
                size_t todo_b = 0;     // a descendant segment's walk: its levels _todo[todo_b, end), the one at the end visited
                uint32_t k = 0;        // the segment
                uint32_t n = 0;        // the node of now
                uint32_t selector = 0;
                uint32_t element = 0;  // a filter's element or member
                uint8_t state = 0;
                uint8_t after = 0;     // the state the selection of a node goes on to
                bool paths = false;
                bool descendant = false;   // the node selected from is the visited one of _todo, not now's
            };

            // A filter's code for an element of the node its query is at
            struct CodeFrame {
                uint32_t pc = 0;
                uint32_t begin = 0;
                uint32_t end = 0;
                JpOp waiting = JpOp::literal;   // value, test, count: the query it runs leaves its nodes at _result
            };

            SGCL_API void _call_query(const JpQuery& q, json start, std::string start_path, bool paths);

            SGCL_API void _call_code(uint32_t fragment);

            SGCL_API void _pop_frame() noexcept;

            // Runs the frames until none is left, or the run is past its
            // bound (the frames dropped: its nodes are no answer)
            SGCL_API void _run();

            // The node a query frame selects from, and its path: the visited
            // one of _todo, whose path is the walk's buffer, or now's
            const json& _subject_value(const QueryFrame& f) const noexcept {
                return f.descendant ? _todo[_todo.size() - 1].value : _lists[f.now_b + f.n].value;
            }

            const std::string& _subject_path(const QueryFrame& f) const noexcept {
                return f.descendant ? _walk_path : _lists[f.now_b + f.n].path;
            }

            // A segment ended: what it selected becomes the nodes the next
            // starts from
            SGCL_API void _segment_done(QueryFrame& f);

            // The query's segments, each over the nodes the one before
            // selected; when it ends, its nodes are _lists[_result, end).
            // A segment without filters runs no code and is taken at once
            SGCL_API void _query();

            // The node itself, then its children, then theirs: each node
            // before the ones under it, the elements and members in order.
            // On a stack of its own (_todo, over what frames below keep
            // there), a level per entry with the place of its next child:
            // a value deeper than a thread's stack is walked, not recursed
            // into. A segment without filters: no code runs between
            SGCL_API bool _descend(const JpSegment& s, const json& v, const std::string& path, bool paths);

            // The walk over _todo[base, end) one step on: the next child of
            // the level at the end pushed (true; with paths its path made),
            // or the levels whose children are all visited popped (false
            // when none is left)
            SGCL_API bool _next_child(size_t base, bool paths);

            // A walk with paths started at a node of this path: the buffer
            // holds it, the end of level 0. One walk with paths at a time
            // (the queries of filters ask none)
            SGCL_API void _walk_start(const std::string& path);

            // The node visited at a level (1: a child of the start) under a
            // parent, the child at index i: its path made in the buffer, its
            // parent's (the end of the level above) and its step
            SGCL_API void _walk_visit(size_t level, const json& parent, size_t i);

            // A child's normalized path (empty without paths), charged to
            // the run's bound by its bytes (_charge_path); none made once
            // the run is past its bound
            SGCL_API std::string _child_path(bool paths, const std::string& p, size_t i);

            SGCL_API std::string _child_path(bool paths, const std::string& p, std::string_view name);

            // The selectors of a segment without filters over a node (its
            // value and path, not a place of _lists, which they grow)
            SGCL_API void _select_plain(const JpSegment& s, const json& v, const std::string& path, bool paths);

            // A selector but a filter over a node, onto _lists
            SGCL_API void _select_one(const JpSelector& sel, const json& v, const std::string& path, bool paths);

            // The selectors of a segment with filters over the node, from
            // the one the frame is at; false when a filter's code is to run
            // for an element (the frame goes on at Filtered)
            SGCL_API bool _select(QueryFrame& f);

            // The element or member a filter's code tests: the one the query
            // under its frame is at
            SGCL_API json _current() const noexcept;

            // RFC 9535 §2.3.4.2.2: the bounds normalized, then stepped
            SGCL_API void _slice(const JpSelector& sel, const json& v, const std::string& path, bool paths);

            SGCL_API JpValue& _push();

            SGCL_API void _push_value(const json& v);

            void _push_nothing() {
                _push().present = false;
            }

            void _push_logical(bool b) {
                _push().logical = b;
            }

            // A filter's code for the element over the stack of values; its
            // answer, a logical value, left on top
            SGCL_API void _code();

            // The comparisons of a filter, their work counted against
            // max_nodes (fix-fuzz-five B6): two strings 1 and a node for
            // every 64 bytes of the shorter, two arrays or objects each
            // pair of values their comparison walks (json::equal_within);
            // two numbers, booleans or nulls nothing. False once the run
            // is over its bound
            SGCL_API bool _less(const json& a, const json& b) noexcept;

            SGCL_API bool _equal(const JpValue& a, const JpValue& b) noexcept;

            SGCL_API bool _compare(JpCompare op, const JpValue& a, const JpValue& b) noexcept;

            // A string a filter's function reads (length, match, search,
            // and a pattern compiled for a test): 1 and a node for every
            // 64 bytes, as XPath charges a string-value it reads; one test
            // reading a string of the root's re-read it every time
            SGCL_INLINE_HOT bool _spend_text(size_t bytes) noexcept {
                return _spend(1 + bytes / 64);
            }

            // A regex run over a text of `bytes`: txt::regex is Pike's
            // machine, every alternative alive at once, linear in the text
            // times the program and never more (no backtracking), so the
            // run costs 1 and a node for every 64 of bytes x instructions
            // (fix-fuzz-five B7: "(x{100}){150}", 15 bytes of pattern and
            // 15 000 instructions, over 40 KB took 0.72 s a test charged
            // 626). `program` is the machine's work a code point in
            // instructions' worth (RegexAccess::work): each instruction, and
            // each class instruction its class's items, five times under the
            // fold — a class is kept once for its text, but every
            // instruction that reads it asks its items of each code point
            // ([k items]{n}: n x k; charged by the class's bytes, n + k, a
            // query of 57 KB over 3.2 KB of text took 32 s within the
            // default bound: fix-jsonpath-repeat, the review of
            // fix-regex-class-memory R1). A product past what a size_t
            // holds is past every bound
            SGCL_INLINE_HOT bool _spend_match(size_t bytes, size_t program) noexcept {
                if (program != 0 && bytes > (~size_t(0) - 64) / program) {
                    _over = true;
                    return false;
                }
                return _spend(1 + bytes * program / 64);
            }

            // A number's text read to compare it (a number kept as its
            // literal: an integer past uint64, or keep_number_text): 1 and
            // a node for every 64 digits of the sides kept so, nothing for
            // two numbers held as such (B7: two literals of 400 000 digits
            // took 2.1 ms a comparison, charged nothing)
            SGCL_API bool _spend_numbers(const json& a, const json& b) noexcept;

            // A pattern a filter takes from the value (match(@, $.p)):
            // compiled once a run for each distinct one (up to
            // MaxPatterns kept; past them compiled for each test), its
            // reading and its program charged when it is compiled; a test
            // (1 + bytes / 64, and a node for every 4 instructions' worth:
            // an instruction is 16 bytes, its classes counted by their
            // bytes, a node held elsewhere about 64)
            // that finds it kept pays only a comparison of its bytes, none
            // when it is the same string (B7: compiled for each test and
            // charged by its 15 bytes, "(x{100}){150}" cost 0.1 ms a test).
            // nullopt for a pattern I-Regexp refuses, or past the bound
            // (_over)
            SGCL_API optional<txt::regex> _pattern(const string& text);

            static constexpr size_t MaxPatterns = 16;
            struct Pattern {
                string text;
                optional<txt::regex> re;
            };

            // The nodes a step visited or selected, counted against
            // max_nodes: each node a selector selects, counted before it is
            // made (a segment of W selectors made W times the bound before
            // its count, fix-fuzz-five B1), each element a filter tests
            // (B5: nested filters from the root tested K^d elements
            // uncounted), and one for each node a descendant segment visits (nested descendant segments select
            // O(n·d^k) nodes; a filter's query from the root, $[?$..x],
            // visits the whole value for each node tested, n², selecting
            // nothing)
            SGCL_INLINE_HOT bool _spend(size_t n) noexcept {
                _used += n;
                if (_used > _max) {
                    _over = true;
                }
                return !_over;
            }

            // A normalized path a run with paths makes, counted against
            // max_nodes too: a node more for every whole PathUnit bytes of
            // it (the size of a node without its path, near enough; a path
            // shorter than that, $[9] or $['name'], costs nothing more). A
            // path is as long as its node is deep, so nodes alone let a
            // bound of 2^20 nodes hold 2^20 paths of a value 500 deep, GBs
            // from a query and a document of 9 KB (fix-fuzz-five 1)
            static constexpr size_t PathUnit = 32;

            SGCL_INLINE_HOT void _charge_path(size_t bytes) noexcept {
                _used += bytes / PathUnit;
                if (_used > _max) {
                    _over = true;
                }
            }

            const JsonPathData& _d;
            const json& _root;
            bool _paths;
            size_t _max;
            size_t _used = 0;
            bool _over = false;
            // the run's frames, each kind on a stack of its own
            sgcl::detail::ParseStack<Kind, 8> _kinds;
            sgcl::detail::ParseStack<QueryFrame, 4> _queries;
            sgcl::detail::ParseStack<CodeFrame, 4> _codes;
            vector<JpNode> _lists;   // the queries' nodes, each frame's over the ones below
            vector<JpCursor> _todo;   // the descendant segments' walks, a level per entry
            // the path of the node a walk with paths visits, and where each
            // level's path ends in it (the levels above the node)
            std::string _walk_path;
            std::vector<size_t> _walk_ends;
            size_t _result = 0;      // where the nodes of the query that ended last start on _lists
            // the stack of values: _stack[0, _sp) live
            vector<JpValue> _stack;
            vector<Pattern> _patterns;   // the patterns compiled from the value (_pattern)
            size_t _sp = 0;
        };
    }



















    // rules-lint: ok never empty: every constructor makes the state, the default one ("$") in src/encoding/json_path.cpp, and a move copies the word (H3 cannot see that body)
    inline string json_path::to_string() const noexcept {
        return _data->text;
    }

    // json::query, declared with json (json.h)

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::json_path) == 8);
    static_assert(alignof(sgcl::encoding::json_path) == 8);
}
#endif
// ABI layout end
