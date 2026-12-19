//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/txt/catalog.h>       // catalog, catalog_error

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The reader of sgcl/txt/catalog.h, the library's alone (RULES §5 "The
// compiled library", DESIGN 1028): the plural rule and its parser, the
// .po reader and the .mo helpers, and the builder of a catalog's table.
// No inline code of the public header uses them.
namespace sgcl::inline v1::txt {
    namespace detail {
        //----------------------------------------------------------------
        // The plural rule: the C subset of gettext's plural.y — n, decimal
        // constants, ! * / % + - < > <= >= == != && || ?: and parentheses,
        // with C's precedence — over unsigned long, read into a tree of
        // nodes held in an array and evaluated as plural-eval.c does
        // (&& || ?: short), except that a division by zero, a trap there,
        // makes the whole rule answer form 0.
        //----------------------------------------------------------------
        struct PluralNode {
            uint8_t op;          // PluralOp
            uint32_t a, b, c;    // operands (node indices)
            uint64_t value;      // a constant
        };

        enum PluralOp : uint8_t {
            PlNum, PlVar, PlNot, PlMul, PlDiv, PlMod, PlAdd, PlSub, PlLt, PlGt, PlLe, PlGe, PlEq, PlNe,
            PlAnd, PlOr, PlIf,
        };

        struct PluralRule {
            vector<PluralNode> nodes;   // empty: the Germanic n != 1; managed, as the catalog that keeps it (DESIGN 886)
            uint32_t root = 0;
            uint32_t nplurals = 2;
        };

        class PluralParser {
        public:
            explicit PluralParser(std::string_view text) noexcept
            : _s(text) {
            }

            // The expression and what follows it (';', a line end or the
            // end); false on anything else
            SGCL_API bool parse(PluralRule& r) noexcept;

            size_t position() const noexcept {
                return _at;
            }

        private:
            enum Tok : uint8_t {
                TEnd, TBad, TNum, TVar, TNot, TMul, TDiv, TMod, TAdd, TSub, TLt, TGt, TLe, TGe, TEq, TNe,
                TAnd, TOr, TQuest, TColon, TOpen, TClose,
            };

            static constexpr uint32_t MaxDepth = 200;

            std::string_view _s;
            size_t _i = 0;
            size_t _at = 0;
            Tok _tok = TEnd;
            uint64_t _num = 0;
            vector<PluralNode>* _nodes = nullptr;   // the rule being parsed (its owner on the caller's stack or in a managed state)

            SGCL_API void _next() noexcept;

            SGCL_API uint32_t _add(uint8_t op, uint32_t a = 0, uint32_t b = 0, uint32_t c = 0, uint64_t v = 0);

            // The expression: exp ? exp : exp, right associative, the
            // lowest; the binary operators by level, each left associative;
            // ! and the parentheses. Read by a loop over two stacks of its
            // own (DESIGN 549, 1212), where it was a descent of calls a level
            // (_ternary, _binary, _unary: 200 parentheses took 184 KB of a
            // thread's stack): the nodes made in the same order, each after
            // its operands, and refused at the same token, MaxDepth counted
            // as the descent counted it (a parenthesis, a !, a branch of ?:)
            SGCL_API bool _expression(uint32_t& out) noexcept;

            // the binary operators by level: || && (== !=) (< > <= >=) (+ -) (* / %)
            SGCL_API static int _level(Tok t) noexcept;

            SGCL_API static uint8_t _op(Tok t) noexcept;
        };

        // How deep the evaluation of a rule goes, as libintl's (eval-plural.h,
        // EVAL_MAXDEPTH, where a node deeper is 0): a rule deeper is refused
        // when read (DESIGN 585 point 5). The parser builds a chain of
        // binary operators in a loop, so n+n+...+n of 300 000 terms is a
        // tree 300 000 deep that MaxDepth never saw, and an evaluation
        // recursing through all of it ended the process
        inline constexpr uint32_t PluralEvalDepth = 100;

        // false: a division by zero, the whole rule gives form 0
        SGCL_API bool plural_eval(const PluralNode* nodes, uint32_t i, uint64_t n, uint64_t& out, uint32_t depth = PluralEvalDepth) noexcept;

        // The form of n: what libintl's plural_lookup computes before it
        // walks the translation (an index past nplurals is 0)
        SGCL_API uint32_t plural_index(const PluralRule& r, uint64_t n) noexcept;

        inline bool is_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
        }

        // The rule of a header, found as libintl finds it (plural-exp.c):
        // "nplurals=" and "plural=" anywhere in it, the number then the
        // expression. 0: no rule there (the Germanic one); 1: read; -1: a
        // rule that is not one, with where it stopped
        SGCL_API int read_plural_header(std::string_view header, PluralRule& r, size_t& where) noexcept;

        //----------------------------------------------------------------
        // The table. Per message: its id, its context, its plural id and
        // its forms, each a string of the library (so a translation goes
        // back as a word), and the hash of id and context; an
        // open-addressing index over them, a power of two at most half
        // full.
        //----------------------------------------------------------------
        struct CatalogData;   // src/txt/catalog_state.h (the library's alone)

        // A context, even an empty one (msgctxt ""), is part of the key;
        // none is not a context
        SGCL_INLINE_HOT uint64_t catalog_hash(uint64_t id_hash, std::string_view context, bool has_context) noexcept {
            if (!has_context) {
                return id_hash;
            }
            uint64_t c = string::hash_of(context);
            return id_hash ^ (c + 0x9e3779b97f4a7c15ull + (id_hash << 6) + (id_hash >> 2));
        }

        // One message as read, before the table is built
        struct CatalogEntry {
            std::string context;
            std::string id;
            std::string plural;
            std::vector<std::string> forms;
            bool has_context = false;
            bool has_plural = false;
            bool fuzzy = false;
            size_t offset = 0, line = 0, column = 0;
        };
    }

    namespace detail {
        SGCL_API expected<catalog, catalog_error> parse_po_text(std::string_view text) noexcept;
    }

    namespace detail {
        // Reads .po and .mo into a catalog's table
        struct CatalogReader {
            SGCL_API static size_t table_size(size_t n) noexcept;

            static string to_string(const std::string& s) {
                return s.empty() ? string() : string(std::string_view(s));
            }

            // The table of entries already checked (no duplicates)
            SGCL_API static catalog build(std::vector<CatalogEntry>& entries, const std::string* header);

            SGCL_API static void set_rule(catalog& c, const PluralRule& r) noexcept;

            static const CatalogData* data(const catalog& c) noexcept {
                return c._data.get();
            }

            SGCL_API static catalog empty_with_rule(const PluralRule& r);
        };

        //----------------------------------------------------------------
        // .po, as gettext's po-lex.c and read-catalog.c read it
        //----------------------------------------------------------------
        class PoReader {
        public:
            SGCL_API explicit PoReader(std::string_view text) noexcept;

            SGCL_API optional<catalog_error> read(std::vector<CatalogEntry>& out, std::string& header, bool& has_header);

            // messages defined but not translated, to catch a definition twice
            struct Skipped {
                std::string context, id;
                bool has_context;
                size_t offset, line, column;
            };

            std::vector<Skipped> _skipped;
            size_t header_offset = 0, header_line = 0, header_column = 0;

        private:
            std::string_view _s;
            size_t _i = 0;
            size_t _line = 1;
            size_t _line_start = 0;

            size_t _column() const noexcept {
                return _i - _line_start + 1;
            }

            catalog_error _error(size_t at, size_t line, size_t column, const char* why) const noexcept {
                return catalog_error(at, line, column, why);
            }

            SGCL_API void _skip_blanks() noexcept;

            SGCL_API void _newline() noexcept;

            SGCL_API void _skip_line() noexcept;

            SGCL_API bool _has_fuzzy_flag() const noexcept;

            SGCL_API std::string_view _word() noexcept;

            // msgfmt's check of a translation: the id, the plural id and
            // every form all begin with a line feed or none does, and the
            // same for the end
            SGCL_API static const char* _newlines(const CatalogEntry& e) noexcept;

            SGCL_API static int _hex(char c) noexcept;

            // "...", C's escapes, appended to out
            SGCL_API optional<catalog_error> _string(std::string& out);
        };

        SGCL_API uint32_t mo_u32(const unsigned char* p, bool swap) noexcept;

        // gettext's hashpjw over a key (to its first NUL)
        SGCL_API uint32_t mo_hash(std::string_view s) noexcept;

        SGCL_API bool mo_is_prime(uint32_t n) noexcept;
    }
}
