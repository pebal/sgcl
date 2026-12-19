//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/parse_stack.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// XPath 1.0 (W3C Recommendation, 16 November 1999) over a tree of xml: the
// thirteen axes, the node tests, predicates, the operators and the
// twenty-seven functions of its core library, names matched by namespace
// through the prefixes the program binds. An expression is compiled once
// (its syntax and the types of its arguments checked then) and run over
// any number of trees. The tree has no parents, so a run first lays the
// tree out in document order — each node's parent, the end of its subtree,
// its attributes and, when the expression asks for them, its namespace
// nodes — and every axis is then an interval or a walk over that layout.
//
// The root node of XPath is a document above the node given, which is its
// one element: "/" is the document, "/catalog" the node itself when it is
// named catalog. There are no variables ($x is refused: nothing binds
// them) and no DTD, so id() finds the elements of an xml:id.
namespace sgcl::inline v1::encoding {
    namespace detail {
        struct XPathData;
        class XPathRun;
    }

    class xpath {
    public:
        using error = encoding::error;

        // The kind of a node of XPath's data model
        enum class kind : uint8_t {
            root,
            element,
            text,
            comment,
            instruction,
            attribute,
            namespace_node
        };

        // A node of a result: its kind; the tree node (for an attribute or a
        // namespace node the element it belongs to; for the root the
        // element under it); its name — an element's or an attribute's as
        // written, an instruction's target, a namespace node's prefix —
        // and its string-value
        struct node {
            xpath::kind kind = xpath::kind::root;
            xml value;
            string name;
            string text;
        };

        // "/": the root
        SGCL_API xpath() noexcept;

        // parse's expression, or bad_expected_access<encoding::error>
        SGCL_API explicit xpath(const string& expression);
        SGCL_API xpath(const string& expression, const map<string, string>& namespaces);

        // An expression of XPath 1.0; the prefixes its names use bound to
        // namespaces ({{"inv", "urn:invoice"}}). errc::syntax at its place
        // for one that is not, that uses a prefix not bound, a variable, a
        // function the core library has not, or a node-set function on
        // something that is no node-set
        SGCL_API static expected<xpath, error> parse(const string& expression) noexcept;
        SGCL_API static expected<xpath, error> parse(const string& expression, const map<string, string>& namespaces) noexcept;

        // The nodes of a node-set in document order: the tree nodes alone
        // (elements, texts, comments, instructions; the root as the node
        // given); empty for an expression of another type
        SGCL_API vector<xml> select(const xml& tree) const noexcept;

        // Every node of a node-set, attributes and namespace nodes too
        SGCL_API vector<node> nodes(const xml& tree) const noexcept;

        // The value as XPath's string(), number() and boolean() convert it
        SGCL_API string string_of(const xml& tree) const noexcept;
        SGCL_API double number_of(const xml& tree) const noexcept;
        SGCL_API bool boolean_of(const xml& tree) const noexcept;

        // How far a run may go: the nodes its steps visit on their axes
        // and the evaluations of its predicates for a node, the ones inside
        // other predicates included (predicates nested over descendant
        // axes, //*[.//*[.//*[...]]], visit n^k nodes of a tree of n),
        // errc::limit_exceeded past it
        struct options {
            size_t max_nodes = size_t(1) << 20;
        };

        // select, nodes, string_of, number_of and boolean_of within o's
        // bound: the value, or limit_exceeded
        SGCL_API expected<vector<xml>, error> select(const xml& tree, const options& o) const noexcept;
        SGCL_API expected<vector<node>, error> nodes(const xml& tree, const options& o) const noexcept;
        SGCL_API expected<string, error> string_of(const xml& tree, const options& o) const noexcept;
        SGCL_API expected<double, error> number_of(const xml& tree, const options& o) const noexcept;
        SGCL_API expected<bool, error> boolean_of(const xml& tree, const options& o) const noexcept;

        // The four types of XPath's values
        enum class result_type : uint8_t {
            node_set,
            boolean,
            number,
            string
        };

        // The type of the expression's value, known when it is compiled: a
        // node-set (a location path, a union, a filter of one, id()), which
        // select and nodes give, or a boolean, a number or a string
        SGCL_API result_type type() const noexcept;

        // The expression as it was given
        SGCL_API string to_string() const noexcept;

    private:
        SGCL_INLINE_HOT explicit xpath(tracked_ptr<const detail::XPathData> d) noexcept
        : _data(std::move(d)) {
        }

        SGCL_API static error _too_many(const options& o) noexcept;
        SGCL_API vector<xml> _select(detail::XPathRun& run, const xml& tree) const noexcept;
        SGCL_API vector<node> _nodes(detail::XPathRun& run, const xml& tree) const noexcept;

        tracked_ptr<const detail::XPathData> _data;
    };

    namespace detail {
        enum class XpAxis : uint8_t {
            ancestor,
            ancestor_or_self,
            attribute,
            child,
            descendant,
            descendant_or_self,
            following,
            following_sibling,
            namespace_,
            parent,
            preceding,
            preceding_sibling,
            self
        };

        enum class XpTest : uint8_t {
            name,          // a QName (prefix bound, uri), or *
            any_name,      // *
            namespace_any, // prefix:*
            node,          // node()
            text,          // text()
            comment,       // comment()
            instruction    // processing-instruction('target'?)
        };

        // A step; its names and predicates in XPathData's shared lists, so
        // that a step costs a few words whatever it holds
        struct XpStep {
            XpAxis axis = XpAxis::child;
            XpTest test = XpTest::node;
            bool has_target = false;
            uint32_t uri_at = 0;      // a name's namespace, or prefix:*'s: names[uri_at, + uri_size)
            uint32_t uri_size = 0;
            uint32_t local_at = 0;    // a name's local part, an instruction's target
            uint32_t local_size = 0;
            uint32_t predicates_at = 0;   // its predicates, fragments each run for each node: predicates[at, + count)
            uint32_t predicates_count = 0;
            uint32_t next = UINT32_MAX;   // the path's next step in XPathData::steps, UINT32_MAX none
            // no predicate looks at the position or the size (none is a
            // number, none calls position() or last() in its own context):
            // each keeps a node or not by the node alone, so that the step
            // from many nodes is filtered once over the union of their axes
            bool position_free = true;
            // how many predicates from the first keep a node by the node
            // alone ([@y] of [@y][2]): with a number after them, the step
            // takes the first nodes of the axis that pass the test and
            // those (_passes) only as far as that position
            uint32_t node_predicates = 0;
        };

        // The steps of a location path, or the ones after a filter:
        // XPathData::steps[first], each step's next, to steps[last]. A
        // step is written where it is read, before the paths inside its
        // predicates: a path's steps are chained, not side by side
        struct XpPath {
            bool absolute = false;
            bool predicates = false;   // a step of it has predicates: it may run code
            uint32_t first = 0;
            uint32_t last = 0;
        };

        enum class XpType : uint8_t {
            nodes,
            boolean,
            number,
            string
        };

        enum class XpFn : uint8_t {
            last, position, count, id, local_name, namespace_uri, name,
            string, concat, starts_with, contains, substring_before, substring_after, substring, string_length,
            normalize_space, translate,
            boolean, not_, true_, false_, lang,
            number, sum, floor, ceiling, round
        };

        // An expression is compiled to code in reverse Polish notation
        // (DESIGN 549), run by a loop over a stack of values: no recursion
        // on the thread's stack, however long a chain of operators (a or b
        // or ..., 1+1+..., a|b|...) or however deep the parentheses. A
        // predicate is a fragment of code of its own, run for each node
        // of a step or a filter; a path inside a predicate inside a path
        // is a frame on the run's own stack (XPathRun).
        enum class XpOp : uint8_t {
            number,      // push `number`
            literal,     // push literals[arg]
            or_jump,     // the top's boolean true: the top true and on at arg; else it is popped
            and_jump,    // false: the top false and on at arg; else popped
            boolean,     // the top as its boolean
            eq, ne, lt, le, gt, ge,
            add, sub, mul, div, mod,
            neg,
            union_,
            function,    // fn of the arg values on top
            start,       // push the context node (arg 0) or the root (arg 1)
            steps,       // the node-set on top through the steps of paths[arg]
            predicate,   // the node-set on top kept by fragments[arg], in document order
            jump         // on at arg: past the code of a predicate written inside the fragment's
        };

        struct XpCode {
            XpOp op = XpOp::number;
            XpFn fn = XpFn::last;
            uint32_t arg = 0;     // a jump's place from the fragment's start, an index (numbers[arg] of a number), a count
        };

        // The code of the whole expression or of one predicate:
        // code[begin, end)
        struct XpFragment {
            uint32_t begin = 0;
            uint32_t end = 0;
            XpType type = XpType::nodes;
            bool positional = false;   // position() or last() of the context it runs in, inside it
            bool is_number = false;    // a number alone ([2]): a predicate of the position
            uint32_t number = 0;       // is_number: its value, numbers[number]
            // a location path alone whose last step keeps a node by the
            // node alone: paths[path]; -1 none. As a predicate, a test of
            // whether it has a node (XPathRun: _exists)
            int32_t path = -1;
        };

        // The compiled expression: its lists in managed memory, as the state
        // that holds them (DESIGN 886), so that an expression let go of
        // keeps nothing the collector's trigger does not count
        struct XPathData {
            string text;
            vector<XpCode> code;
            vector<XpFragment> fragments;
            vector<XpPath> paths;
            vector<XpStep> steps;          // of all paths, each path's chained
            vector<uint32_t> predicates;   // of all steps, each step's together
            vector<char> names;            // the steps' names, one after another
            vector<string> literals;
            vector<double> numbers;
            uint32_t top = 0;          // the fragment of the whole expression
            uint32_t depth = 0;        // the predicates one in another at most: the frames a run holds at once
            bool namespaces = false;   // the namespace axis is used: the layout makes those nodes

            std::span<const uint32_t> predicates_of(const XpStep& s) const noexcept {
                return {predicates.data() + s.predicates_at, s.predicates_count};
            }

            std::string_view uri(const XpStep& s) const noexcept {
                return names_view().substr(s.uri_at, s.uri_size);
            }

            std::string_view local(const XpStep& s) const noexcept {
                return names_view().substr(s.local_at, s.local_size);
            }

            std::string_view names_view() const noexcept {
                return std::string_view(names.data(), names.size());
            }
        };

        // --- the number and the string of XPath ---

        // string(number): NaN, Infinity, an integer without a point, any
        // other in decimal with the fewest digits that read back, never an
        // exponent
        SGCL_API std::string xp_number_text(double d);

        // number(string): optional white space, an optional minus, Number,
        // optional white space; anything else NaN
        SGCL_API double xp_string_number(std::string_view s) noexcept;

        // The code points of UTF-8, for the functions that count them
        SGCL_API std::vector<std::string_view> xp_points(std::string_view s);

        // The bytes of the code point at s[i] (i < s.size()): its lead
        // byte's width, cut at the end; the walk of xp_points in place
        SGCL_API size_t xp_point_size(std::string_view s, size_t i) noexcept;

        // Where b first stands in a (npos: nowhere): the library's search
        // for a short b, whose worst case, a·b, stays linear for it; past
        // 32 bytes Knuth-Morris-Pratt, linear in a and b (contains(),
        // substring-before() and substring-after() of a string of megabytes
        // and a pattern of thousands were their product)
        SGCL_API size_t xp_find(std::string_view a, std::string_view b);

        SGCL_API size_t xp_length(std::string_view s) noexcept;

        // round() of XPath: the nearest integer, a half towards +∞. From
        // the floor and the exact fraction, never floor(d + 0.5), whose sum
        // rounds: 0.49999999999999994 + 0.5 is 1, and an odd integer past
        // 2^52 plus 0.5 rounds to the even one above (the audit's
        // enc-text-rest 11)
        SGCL_API double xp_round(double d) noexcept;

        // --- the parser ---

        class XPathParser {
        public:
            XPathParser(std::string_view e, const map<string, string>* ns, XPathData& d) noexcept
            : _e(e), _ns(ns), _d(d) {
            }

            SGCL_API bool parse(error& failed);

        private:
            enum class Tok : uint8_t {
                lparen, rparen, lbracket, rbracket, dot, dotdot, at, comma, colons,
                name_test,      // *, NCName:*, QName
                node_type,      // comment text processing-instruction node, before '('
                op_name,        // and or mod div
                multiply,       // * as the operator
                slash, slashslash, pipe, plus, minus, eq, ne, lt, le, gt, ge,
                function_name,  // a QName before '(' that is no node type
                axis_name,      // before '::'
                literal,
                number,
                variable
            };

            // A token: a view of the text, which outlives the parse
            struct Token {
                Tok kind = Tok::lparen;
                size_t at = 0;
                std::string_view text;   // a name, a literal, an operator's name
                double number = 0;
            };

            SGCL_API bool _fail(error& failed, size_t at, const std::string& words);

            static bool _name_start(char c) noexcept {
                return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || uint8_t(c) >= 0x80;
            }

            static bool _name_char(char c) noexcept {
                return _name_start(c) || (c >= '0' && c <= '9') || c == '-' || c == '.';
            }

            SGCL_API size_t _ncname(size_t i) const noexcept;

            // §3.7: '*' and an NCName are operators when a token stands before
            // them that is not @ :: ( [ , or an operator
            SGCL_API bool _operator_position() const noexcept;

            SGCL_API size_t _skip_space(size_t i) const noexcept;

            // The next token of the text into _tok, or _end
            SGCL_API bool _lex(error& failed);

            // A token read: the one before the next
            SGCL_API bool _lexed() noexcept;

            // The parser's next token (the text was checked: no error)
            SGCL_API void _next();

            bool _is(Tok k) const noexcept {
                return !_end && _tok.kind == k;
            }

            size_t _here() const noexcept {
                return !_end ? _tok.at : _e.size();
            }

            SGCL_API bool _expect(Tok k, const char* what, error& failed);

            // --- the expression: a shunting-yard over stacks of its own ---
            //
            // The grammar of §3 read one token after another in the order a
            // descent through its rules reads them, so that an error is the
            // same one at the same place; the nesting of the rules is a
            // stack of frames on the heap (_kinds), not the thread's, and
            // an expression is as deep as its text is long (DESIGN 549).
            // The operators of OrExpr ... UnionExpr wait on _ops by their
            // precedence, their operands' types and places on _operands, and
            // an operator is written to the code once an operator of its
            // precedence or a lower one follows its right operand, or the
            // expression ends: the code is in reverse Polish notation. An
            // expression in ( ), in [ ] (a predicate, code of its own) or a
            // function's argument is a frame over the PathExpr or the
            // function it belongs to.

            // A place in the text in 48 bits (a text of 256 TB at most), so
            // that an operator and an operand are 8 bytes each
            static uint32_t _lo(size_t at) noexcept {
                return uint32_t(at);
            }

            static uint16_t _hi(size_t at) noexcept {
                return uint16_t(at >> 32);
            }

            // What waits on _ops: an operator for its right operand, or the
            // mark of an expression nested in the one around it — in ( ),
            // a predicate's [ ], a function's argument — under which no
            // operator is written before the expression ends (precedence 0)
            enum Mark : uint8_t {
                paren = 200,   // lo, hi: where '(' stands
                predicate,     // lo: the fragment around it (_fragment); its jump past the predicate's code just before the predicate's
                argument
            };

            struct Op {
                uint32_t lo = 0;   // or, and: the place of its jump in the code; |: where it stands
                uint16_t hi = 0;
                uint8_t code = 0;  // an XpOp, or a Mark
                uint8_t precedence = 0;

                XpOp op() const noexcept {
                    return XpOp(code);
                }

                size_t at() const noexcept {
                    return size_t(lo) | size_t(hi) << 32;
                }
            };

            // A value parsed: its type and where it starts
            struct Operand {
                uint32_t lo = 0;
                uint16_t hi = 0;
                XpType type = XpType::nodes;

                size_t at() const noexcept {
                    return size_t(lo) | size_t(hi) << 32;
                }
            };

            static Operand _operand_at(XpType type, size_t at) noexcept {
                return Operand{_lo(at), _hi(at), type};
            }

            struct FnDef {
                std::string_view name;
                XpFn fn;
                XpType type;
                uint8_t min, max;   // arguments
                bool nodes_arg;     // the first argument is a node-set
            };

            static constexpr uint8_t Many = 255;
            static constexpr FnDef Fns[] = {
                {"last", XpFn::last, XpType::number, 0, 0, false},
                {"position", XpFn::position, XpType::number, 0, 0, false},
                {"count", XpFn::count, XpType::number, 1, 1, true},
                {"id", XpFn::id, XpType::nodes, 1, 1, false},
                {"local-name", XpFn::local_name, XpType::string, 0, 1, true},
                {"namespace-uri", XpFn::namespace_uri, XpType::string, 0, 1, true},
                {"name", XpFn::name, XpType::string, 0, 1, true},
                {"string", XpFn::string, XpType::string, 0, 1, false},
                {"concat", XpFn::concat, XpType::string, 2, Many, false},
                {"starts-with", XpFn::starts_with, XpType::boolean, 2, 2, false},
                {"contains", XpFn::contains, XpType::boolean, 2, 2, false},
                {"substring-before", XpFn::substring_before, XpType::string, 2, 2, false},
                {"substring-after", XpFn::substring_after, XpType::string, 2, 2, false},
                {"substring", XpFn::substring, XpType::string, 2, 3, false},
                {"string-length", XpFn::string_length, XpType::number, 0, 1, false},
                {"normalize-space", XpFn::normalize_space, XpType::string, 0, 1, false},
                {"translate", XpFn::translate, XpType::string, 3, 3, false},
                {"boolean", XpFn::boolean, XpType::boolean, 1, 1, false},
                {"not", XpFn::not_, XpType::boolean, 1, 1, false},
                {"true", XpFn::true_, XpType::boolean, 0, 0, false},
                {"false", XpFn::false_, XpType::boolean, 0, 0, false},
                {"lang", XpFn::lang, XpType::boolean, 1, 1, false},
                {"number", XpFn::number, XpType::number, 0, 1, false},
                {"sum", XpFn::sum, XpType::number, 1, 1, true},
                {"floor", XpFn::floor, XpType::number, 1, 1, false},
                {"ceiling", XpFn::ceiling, XpType::number, 1, 1, false},
                {"round", XpFn::round, XpType::number, 1, 1, false},
            };

            // Where a PathExpr stands
            enum class PathState : uint8_t {
                start,         // its first token
                primary,       // waiting for the expression in ( ) or the function's arguments
                filter_tail,   // after the primary: its predicates, then '/' and steps
                filter_pred,   // waiting for a predicate of the filter
                relative,      // before a step: the '/' or '//' before it, if any
                step_preds,    // after a step's node test: its predicates
                step_pred,     // waiting for a predicate of the step
                done
            };

            // The frames, each kind on a stack of its own, so that a level
            // of nesting costs only what its kind holds: a parenthesis an
            // expression and a PathExpr (about 40 bytes), a predicate the
            // same, a function's argument an expression and the function.
            // _kinds says which stack the frame on top is on
            enum class Kind : uint8_t {
                path,       // a PathExpr: a location path, or a filter and the steps after it
                function
            };

            struct PathFrame {
                uint32_t delivered = 0;        // the predicate just parsed
                uint32_t head = UINT32_MAX;    // its first step in the data's steps, UINT32_MAX none yet
                uint32_t tail = 0;             // its last, the one being read
                uint32_t at_lo = 0;            // where it starts
                uint16_t at_hi = 0;
                PathState state = PathState::start;
                XpType type = XpType::nodes;   // the primary's
                bool filter : 1 = false;       // a primary first (a filter), not a location path
                bool absolute : 1 = false;
                bool separator : 1 = false;    // the steps start after a '/' or '//'
                bool first : 1 = true;
                bool abbreviated : 1 = false;  // the step is . or ..: no predicates
                bool predicated : 1 = false;   // a step of it has predicates

                size_t at() const noexcept {
                    return size_t(at_lo) | size_t(at_hi) << 32;
                }

                SGCL_API void set_at(size_t at) noexcept;
            };

            struct FnFrame {
                const FnDef* def = nullptr;
                size_t name_at = 0;
                size_t arg_at = 0;
                uint32_t args = 0;
                XpType type = XpType::nodes;   // the argument just parsed
            };

            enum class Next : uint8_t {
                operand,   // an operand of the expression on top
                resume,    // the PathExpr or the function on top goes on
                after      // an operand done: an operator, or the expression's end
            };

            // The frame on top off its stack
            SGCL_API void _pop() noexcept;

            SGCL_API bool _expression(error& failed);

            // An expression nested in the one being read: its mark on _ops;
            // a predicate's code a fragment of its own from here
            SGCL_API void _begin(Mark mark, size_t at = 0);

            SGCL_API void _emit(XpOp op, uint32_t arg = 0, XpFn fn = XpFn::last);

            // The code from `from` to the end made a fragment of the data:
            // its own instructions, the predicates' inside it jumped over
            SGCL_API uint32_t _finish(uint32_t from, XpType type);

            // The start of a UnaryExpr: its '-'s, then a PathExpr (after
            // '|' a PathExpr alone)
            SGCL_API void _operand();

            // A binary operator at the token, and its precedence: or, and,
            // = !=, < <= > >=, + -, * div mod, |
            SGCL_API bool _binary(XpOp& op, uint8_t& precedence) const noexcept;

            // The operators of the expression `e` of `precedence` and
            // higher written to the code, from the last one waiting
            SGCL_API bool _reduce(uint8_t precedence, error& failed);

            // An operand done: an operator after it, or the end of its
            // expression, which goes to what it is part of
            SGCL_API bool _after(Next& next, bool& end, error& failed);

            // A function's argument done: the next one, or the ')'
            SGCL_API bool _argument(Next& next, error& failed);

            // A function's name: its arguments after it, each an expression
            // of its own
            SGCL_API bool _function(PathFrame& f, Next& next, bool& suspended, error& failed);

            // A PathExpr: a location path, or a filter (a primary, its
            // predicates) and maybe a path after it; on until it needs an
            // expression of its own (a predicate, ( ), a function's
            // argument) or is done
            SGCL_API bool _path(Next& next, error& failed);

            // A step of the path f, written to the data's steps where it is
            // read and chained after the path's last
            SGCL_API XpStep& _new_step(PathFrame& f);

            SGCL_API bool _step_starts() const noexcept;

            // A step as far as its predicates: the axis and the node test;
            // `abbreviated` for . and .., which take no predicates
            SGCL_API bool _step(XpStep& s, bool& abbreviated, error& failed);

            // A name written to the data's names
            SGCL_API void _name(uint32_t& at, uint32_t& size, std::string_view name);

            SGCL_API optional<string> _uri(const std::string& prefix) const;

            std::string_view _e;
            const map<string, string>* _ns;
            XPathData& _d;
            size_t _i = 0;           // the lexer's place in the text
            Token _tok;              // the token the parser is at, unless _end
            bool _end = false;
            Tok _prev = Tok::lparen; // the token before it (* and names as operators, §3.7)
            bool _has_prev = false;
            sgcl::detail::ParseStack<Kind, 16> _kinds;       // the kind of each frame, the top last
            sgcl::detail::ParseStack<PathFrame, 8> _paths;
            sgcl::detail::ParseStack<FnFrame, 4> _fns;
            sgcl::detail::ParseStack<Op, 8> _ops;
            sgcl::detail::ParseStack<Operand, 8> _operands;
            sgcl::detail::ParseStack<uint32_t, 8> _preds;   // the predicates of the steps being read, the innermost's last
            uint32_t _uri_at = 0;           // the last namespace written to names, written once for a run of steps
            uint32_t _uri_size = 0;
            uint32_t _fragment = 0;         // the innermost fragment being read: its start in the code
            bool _after_pipe = false;       // the next operand is the right one of '|': a PathExpr, no '-'
        };

        // --- the layout of a tree and the evaluation ---

        struct XpNode {
            xpath::kind kind = xpath::kind::root;
            uint32_t parent = 0;
            uint32_t end = 0;        // one past the last node of the subtree
            uint32_t tree = 0;       // the tree node in XPathLayout::tree (element, text, comment, instruction); the element for attribute, namespace
            uint32_t attribute = 0;  // the index of the attribute in its element's
            uint32_t first_child = 0;      // 0: none
            uint32_t next_sibling = 0;     // 0: none
            uint32_t prefix = 0;     // a namespace node: in XPathLayout::ns
        };

        struct XpLayout {
            std::vector<XpNode> nodes;
            vector<xml> tree;
            std::vector<pair<std::string, std::string>> ns;   // a namespace node's prefix and uri
        };

        class XPathRun {
        public:
            // max_nodes: the nodes the steps may visit on their axes and
            // the predicates' evaluations for a node, in all (SIZE_MAX: no
            // bound)
            SGCL_API XPathRun(const XPathData& d, const xml& tree, size_t max_nodes = SIZE_MAX) noexcept;

            // Whether the run stopped past max_nodes (its value then is
            // none: an empty node-set)
            SGCL_INLINE_HOT bool over() const noexcept {
                return _over;
            }

            // The nodes visited and the predicates evaluated so far
            SGCL_INLINE_HOT size_t used() const noexcept {
                return _used;
            }

            struct Value {
                XpType type = XpType::nodes;
                std::vector<uint32_t> nodes;
                bool boolean = false;
                double number = 0;
                std::string text;
            };

            // A value as the conversions and the comparisons read it
            struct View {
                XpType type = XpType::nodes;
                std::span<const uint32_t> nodes;
                bool boolean = false;
                double number = 0;
                std::string_view text;
            };

            static View view(const Value& v) noexcept {
                return View{v.type, v.nodes, v.boolean, v.number, v.text};
            }

            // The expression's value; none (an empty node-set: "", NaN,
            // false) when the namespace nodes would pass their bound
            SGCL_API Value evaluate();

            const XpLayout& layout() const noexcept {
                return _l;
            }

            // The steps, the comparisons of node-sets and id() taken the
            // plain way, each node's axis whole, every pair of values, every
            // attribute: what the fast ones are checked against
            // (tests/encoding/fuzz/xpath_fuzz.cpp)
            void plain(bool on) noexcept {
                _plain = on;
            }

            // A node's string-value (uncounted: the result's nodes, made after
            // the run): a view, valid for the run. An element's or the
            // root's with no text below it is empty, with one text node a
            // view of that text; with more it is a run of the document's
            // text, which is laid out once
            // a run in document order the first time one is asked for (the
            // texts of a subtree lie together there), so that the values of
            // nested elements share their bytes instead of each being a copy
            // of its subtree's text (//a = //a over 64 nested a held 64
            // copies)
            SGCL_API std::string_view string_value(uint32_t i) const;

            // The text of node j (a text, a comment, an instruction): a
            // view of the tree's string
            SGCL_INLINE_HOT std::string_view _text_of(uint32_t j) const noexcept {
                return XmlNodeText::of(_l.tree[_l.nodes[j].tree]).as_string_view();
            }

            // A node's string-value as the run reads it, counted against
            // max_nodes: the nodes an element's or the root's walk passes
            // (its subtree), and a node for every 64 bytes read, so that
            // string(/) for each of many nodes, or string(.) down a deep
            // chain, is the work it is (DESIGN 560)
            SGCL_API std::string_view _string_value(uint32_t i) const;

            // The name XPath's name() gives: as written; a namespace node's prefix
            SGCL_API std::string qname(uint32_t i) const;

            SGCL_API std::string local(uint32_t i) const;

            SGCL_API std::string uri(uint32_t i) const;

            SGCL_API std::string to_string(const Value& v) const;

            double to_number(const Value& v) const {
                return to_number(view(v));
            }

            static bool to_boolean(const Value& v) noexcept {
                return to_boolean(view(v));
            }

            SGCL_API std::string to_string(const View& v) const;

            SGCL_API double to_number(const View& v) const;

            SGCL_API static bool to_boolean(const View& v) noexcept;

        private:
            // The tree in document order: the root, then each element with
            // its namespace nodes (when asked), its attributes and its
            // children; with an explicit stack
            SGCL_API void _lay_out(const xml& top);

            static bool _principal_attribute(XpAxis a) noexcept {
                return a == XpAxis::attribute;
            }

            SGCL_API bool _test(const XpStep& s, uint32_t i) const;

            // The nodes of an axis from a node, in the axis's order
            // (reverse axes nearest first)
            SGCL_API void _axis(XpAxis a, uint32_t i, std::vector<uint32_t>& out) const;

            static bool _reverse(XpAxis a) noexcept {
                return a == XpAxis::ancestor || a == XpAxis::ancestor_or_self || a == XpAxis::preceding || a == XpAxis::preceding_sibling;
            }

            SGCL_INLINE_HOT bool _content(uint32_t j) const noexcept {
                const auto k = _l.nodes[j].kind;
                return k != xpath::kind::attribute && k != xpath::kind::namespace_node;
            }

            // Where the following axis of a node starts: after its subtree;
            // for an attribute or a namespace node, after its element's
            // start: its children too
            SGCL_API uint32_t _following_from(uint32_t i) const noexcept;

            // The node the preceding axis of a node is taken before: the node
            // itself, or the element of an attribute or a namespace node
            uint32_t _preceding_before(uint32_t i) const noexcept {
                return _content(i) ? i : _l.nodes[i].parent;
            }

            // The nodes of a step's test, for a positional step (_first,
            // `indexed`): made the first time the step asks, in one pass over
            // the document, so that each node's axis is a search and not a
            // walk; kept for the run (_matches), so that a step inside a
            // predicate, run again for each node, makes it once. Asked when
            // the step runs from many nodes at once, or once its walks have
            // passed as many nodes as the document has: a step run from a
            // few nodes walks, never longer than its axis, and the walks of
            // all its runs together cost less than twice the document
            // before the search takes over.
            struct Matches {
                bool all_made = false;
                std::vector<uint32_t> all;        // every node past the root of the test, but attributes and namespace nodes, in document order
                bool siblings_made = false;
                std::vector<uint32_t> next;       // a child's nearest sibling at or after it of the test, 0 none
                std::vector<uint32_t> previous;   // at or before it
                std::vector<uint32_t> before;     // a child's previous sibling, 0 none
            };

            // The context nodes past which a positional step uses Matches
            static constexpr size_t IndexedFrom = 16;

            // made at the first index of a run, one for each distinct test
            // of the positional steps: steps of one axis and one test whose
            // predicates do not filter the index (node_predicates 0) share
            // it, so that /y[1]/../y[1]/.. holds one index, not one a step
            SGCL_API Matches& _match(const XpStep& s);

            // Whether two steps' indexes are the same nodes
            SGCL_API bool _same_index(const XpStep& a, const XpStep& b) const noexcept;

            // The nodes a step's walks have passed: past the tree's size a
            // positional step indexes its test (Matches). A word a step,
            // made at the first walk of a run; the indexes' room only when
            // one is made (an entry of Matches is 104 bytes, every step of a
            // deep expression's, most never indexed)
            SGCL_API size_t& _walked(const XpStep& s);

            // --- the run: frames on stacks of its own ---
            //
            // Each part of the run that may have a predicate's code run for
            // a node is a frame that keeps where it stands: a fragment of
            // code, a path's steps, a step, a predicate over nodes (_filter),
            // the test of whether a path has a node (_exists), a walk of an
            // axis as far as a position or the making of a step's index
            // (_scan). To run a predicate it pushes a frame of code over
            // itself, and goes on when that frame has left its value on the
            // stack of values. Each kind of frame is on a stack of its own
            // and holds only its kind's fields; _kinds says which is on top.
            // The node-sets the frames work on are ranges of one stack of
            // nodes (_ns), each frame's over the ones of the frames below
            // it: a predicate's path filters the nodes of its context in
            // place, a step builds its nodes over its input and moves them
            // down. A path inside a predicate inside a path is so a few
            // frames more, a few dozen bytes each, never a frame of the
            // thread's (DESIGN 549). A step without predicates runs no code
            // and is taken at once (_plain_step).

            enum class FrameKind : uint8_t {
                code,     // a fragment: the loop over its code
                steps,    // a path's steps over a node-set
                step,     // one step over a node-set
                filter,   // a predicate over nodes
                exists,   // whether a path from a node has a node
                scan      // _first's walk of an axis, or a step's index of its test made
            };

            // What a scan walks
            enum class Walk : uint8_t {
                following,
                preceding,
                descendant_or_self,
                descendant,
                following_sibling,
                preceding_sibling,
                child,
                list,      // the nodes of the node's own axis, on _ns: the axes of a node's own few
                index      // every node past the root but attributes and namespace nodes: a step's index (Matches)
            };

            // A value: a node-set's nodes are _ns[begin, the next value's
            // begin), the top one's to the end of _ns
            struct Slot {
                XpType type = XpType::nodes;
                bool boolean = false;
                double number = 0;
                size_t begin = 0;
                std::string text;
            };

            // A fragment of code, run in a context
            struct CodeFrame {
                uint32_t pc = 0;
                uint32_t begin = 0;
                uint32_t end = 0;
                uint32_t node = 0;
                uint32_t position = 1;
                uint32_t size = 1;
            };

            // A path's steps over the nodes _ns[b, end)
            struct StepsFrame {
                size_t b = 0;
                uint32_t next = 0;   // the next step, UINT32_MAX none
                bool started = false;
            };

            // A step over _ns[from_b, from_e); its nodes are built over them
            // (kept, a node's, at kept_b) and moved down to from_b
            struct StepFrame {
                size_t from_b = 0;
                size_t from_e = 0;
                size_t kept_b = 0;
                uint32_t step = 0;
                uint32_t i = 0;       // the input node
                uint32_t k = 0;       // the predicate
                uint32_t limit = 0;   // NoLimit, or the position a number first asks
                uint32_t at = 0;      // the first predicate past the ones of the node alone
                uint8_t state = 0;
                bool many = false;
            };

            // A predicate over _ns[b, e), filtered in place (k read, w kept)
            struct FilterFrame {
                size_t b = 0;
                size_t e = 0;
                uint32_t fragment = 0;
                uint32_t k = 0;
                uint32_t w = 0;
                int32_t path = -1;   // an existence test of paths[path], or -1
                uint8_t state = 0;
            };

            // Whether paths[path] from a node has a node: its nodes on
            // _ns[b, e), the last step's first one over them
            struct ExistsFrame {
                size_t b = 0;
                size_t e = 0;
                uint32_t path = 0;
                uint32_t node = 0;
                uint32_t k = 0;
                uint32_t i = 0;
                uint8_t state = 0;
                bool many = false;
            };

            // _first's walk from a node, its nodes from out_b (from outs: a
            // list walk's axis is on _ns before them), or an index made
            struct ScanFrame {
                size_t out_b = 0;
                size_t outs = 0;
                uint32_t step = 0;
                uint32_t node = 0;
                uint32_t limit = 0;
                uint32_t j = 0;          // a walk's place: an index, a node, a sibling
                uint32_t bound = 0;      // where it started (following, preceding), its end (descendants)
                uint32_t candidate = 0;  // the node whose predicates run
                uint32_t k = 0;          // its predicate
                Walk walk = Walk::list;
                uint8_t state = 0;
                bool indexed = false;
                bool siblings = false;   // an index: Matches' siblings, not all
                bool self = false;       // descendant-or-self: the node itself not yet given
            };

            static constexpr uint32_t NoLimit = UINT32_MAX;

            // The predicates one in another past which a run makes the room
            // of its frames at once
            static constexpr uint32_t DeepFrom = 16;

            SGCL_API void _call_code(uint32_t fragment, uint32_t node, uint32_t position, uint32_t size);

            SGCL_API void _call_filter(uint32_t fragment, size_t b);

            SGCL_API void _call_step(const XpStep& s, size_t b);

            // _first: the first `limit` nodes of the axis from a node that
            // pass the step's test and its predicates of the node alone, on
            // _ns from its end
            SGCL_API void _call_first(const XpStep& s, uint32_t i, uint32_t limit, bool indexed);

            SGCL_API void _pop_frame() noexcept;

            // Runs the frames until none is left
            // The frames run until none is left, or the run is past max_nodes
            // (the frames then are left as they stand)
            SGCL_API void _run();

            SGCL_API Slot& _push(XpType t);

            void _push_number(double d) {
                _push(XpType::number).number = d;
            }

            void _push_bool(bool b) {
                _push(XpType::boolean).boolean = b;
            }

            // The n values on top off the stack, their nodes off _ns
            SGCL_API void _drop(size_t n) noexcept;

            // The value at i as it stands
            SGCL_API View _view(size_t i) const noexcept;

            // _ns[from, end) moved down to `to`
            SGCL_API void _settle(size_t to, size_t from) noexcept;

            // _ns[b, end) sorted, each node once
            SGCL_API void _sort_unique(size_t b);

            // A fragment's code over the stack of values; its value left on top
            SGCL_API void _code();

            // A path's steps over the nodes, one after another, until one
            // gives none
            SGCL_API void _steps();

            SGCL_API void _plain_steps(const XpPath& p, size_t b);

            // A step without predicates over _ns[b, end), in place: what
            // _step does with no code to run
            SGCL_API void _plain_step(const XpStep& s, size_t b);

            // A step without predicates over many nodes, as the union of
            // their axes made in one walk over the part of the document it
            // covers, for the axes whose sets overlap: following (every node
            // from the earliest start on), preceding (the sets are nested:
            // the last node's), the siblings (from a parent's earliest
            // child, up to its last), descendant (the subtrees not inside
            // another). No walk is longer than the one node's axis it
            // replaces. false for the other axes, which the step takes node
            // by node.
            SGCL_API bool _union(const XpStep& s, std::span<const uint32_t> from, std::vector<uint32_t>& out);

            // A step over a node-set: the nodes of the axis that pass the
            // test and the predicates, merged in document order. Without
            // predicates the overlapping axes are one union (_union); with a
            // number first ([1]) each node's axis is taken only as far as
            // that position (_first): an axis to the end of the document for
            // each of many nodes was O(nodes × document) in time and memory
            // (the audit's enc-text-rest 4: //p/following::* over 100 000 p)
            SGCL_API void _step();

            // A predicate over nodes in their axis's order: a number is the
            // position, anything else its boolean. A path whose last step's
            // predicates keep a node by the node alone, asked only whether it
            // has a node ([following::q], [following::*[@x]]): its last step
            // taken as far as its first node (_exists)
            SGCL_API void _filter();

            // Whether a path from a node has a node: the steps before the
            // last as they are, the last (its predicates of the node alone,
            // _passes) only as far as its first node, by a walk or the step's
            // index (_first), so that a predicate testing a path,
            // //p[following::q] over many p, is not each p's axis to the end
            // of the document. The answer in _found
            SGCL_API void _exists();

            // _first: the first `limit` nodes of the axis from a node that
            // pass the test, in the axis's order: what a step whose first
            // predicate is a number ([1], [3]) can select, found without the
            // whole axis. A walk that stops at the position, never longer
            // than the axis; from many nodes (`indexed`), a search in
            // Matches, so that //p/following::q[1] over many p is not each
            // p's axis to the end of the document. A walk runs the step's
            // predicates of the node alone for each node that passes the
            // test (_passes), each a frame of code.
            //
            // An index scan makes a step's Matches: every node past the root
            // but attributes and namespace nodes that passes (_all), or each
            // child's nearest siblings that do (_siblings).
            SGCL_API void _scan();

            // Where a scan starts: false when it has called the making of
            // the step's index (it reads it when that is done) or gave back
            // nothing at once
            SGCL_API bool _scan_start(ScanFrame& f);

            // The step's index of all its nodes or of its siblings: read
            // when made, made first (a scan of its own) the first time
            SGCL_API bool _index(ScanFrame& f, bool siblings);

            // The next node of a walk to run the test and the predicates on;
            // false at its end or once it has `limit` nodes
            SGCL_API bool _next(ScanFrame& f, uint32_t& c) noexcept;

            // A walk ended: the nodes it passed counted, the siblings before
            // a node taken nearest first, a list walk's axis dropped, a
            // step's index made; its nodes left from out_b
            SGCL_API void _scan_end(ScanFrame& f);

            // Matches' siblings from the nodes that pass, in document order
            SGCL_API void _siblings(Matches& m, std::span<const uint32_t> passing);

            // _first from the step's index, onto _ns; the nodes it gives
            // counted
            SGCL_API void _first_indexed(ScanFrame& f);

            SGCL_API void _first_indexed_walk(ScanFrame& f);

            // = != < <= > >= as §3.4 compares
            SGCL_API bool _compare(XpOp op, const View& a, const View& b) const;

            // A function of the core library over its x.arg arguments on top
            // of the stack, which its value replaces
            SGCL_API void _function(const XpCode& x, const CodeFrame& c);

            // The nodes visited and the predicates evaluated, counted against
            // max_nodes (a walk of an axis once it ends, so a run passes its
            // bound by at most one axis)
            SGCL_INLINE_HOT bool _spend(size_t n) const noexcept {
                _used += n;
                if (_used > _max) {
                    _over = true;
                }
                return !_over;
            }

            const XPathData& _d;
            size_t _max;
            mutable size_t _used = 0;   // counted by const readers too (_string_value)
            mutable bool _over = false;
            XpLayout _l;
            bool _plain = false;   // plain(): no fast steps, comparisons or index of id()
            // the namespace nodes laid out stop past MaxNamespaceNodesFloor
            // and MaxNamespaceNodesPerNode times the other nodes: the run
            // gives no result
            static constexpr size_t MaxNamespaceNodesFloor = size_t(1) << 20;
            static constexpr size_t MaxNamespaceNodesPerNode = 64;
            bool _too_many_namespaces = false;
            // the run's frames, each kind on a stack of its own
            sgcl::detail::ParseStack<FrameKind, 16> _kinds;
            sgcl::detail::ParseStack<CodeFrame, 8> _codes;
            sgcl::detail::ParseStack<StepsFrame, 4> _stepses;
            sgcl::detail::ParseStack<StepFrame, 4> _steps_;
            sgcl::detail::ParseStack<FilterFrame, 4> _filters;
            sgcl::detail::ParseStack<ExistsFrame, 4> _exists_;
            sgcl::detail::ParseStack<ScanFrame, 4> _scans;
            std::vector<uint32_t> _ns;            // the frames' and the values' nodes
            // the stack of values: _slots[0, _sp) live, the slots above kept
            // with their strings' buffers
            std::vector<Slot> _slots;
            size_t _sp = 0;
            bool _found = false;                  // _exists's answer
            std::vector<uint32_t> _scratch;       // a step's union, gathered axes (taken at once)
            std::vector<uint32_t> _axis_buffer;   // one node's axis (taken at once)
            // the positional steps' indexes of their tests (_first), made
            // once a run, one a distinct test (a deque: the references taken
            // stay where they are as more are made); each step's entry, by
            // its id, made at its first index
            std::deque<Matches> _matches;
            std::vector<const XpStep*> _match_steps;   // the step each entry was made for
            std::vector<uint32_t> _match_of;           // a step's entry, UINT32_MAX not yet
            // the document's text in document order and, for each node, the
            // bytes of text before it (and the total, past the last node):
            // made at the first string-value of an element or the root
            mutable std::string _all_text;
            mutable std::vector<size_t> _text_at;
            std::vector<size_t> _walked_;         // _walked
            // the elements of each xml:id value (views of the tree's
            // attributes, which _l.tree keeps), made at the first id()
            bool _ids_made = false;
            std::unordered_multimap<std::string_view, uint32_t, sgcl::detail::KeyedHash, std::equal_to<>> _ids;
        };
    }

    // The nodes of the run's node-set: the tree nodes alone (the root as
    // the node given)

    // Every node of the run's node-set

    // xml::select, declared with xml (xml.h)

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::xpath) == 8);
    static_assert(alignof(sgcl::encoding::xpath) == 8);
}
#endif
// ABI layout end
