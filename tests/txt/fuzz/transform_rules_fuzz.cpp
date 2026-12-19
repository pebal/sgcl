//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::transliterator::from_rules on any text (DESIGN 615): the rules of UTS
// #35 from outside the program. What must hold: they are read or refused
// (an error's offset within the text, its reason given); read, they
// transform a fixed text and the rules' own text within the bound of 32
// times the input and 1 MiB, twice alike, into valid UTF-8; their inverse,
// where they have one, transforms the same within the same bound; a bound
// passed (the output, the work, rules that loop) answers limit_exceeded with
// a place in the text, alike twice, and never a text cut short (DESIGN 1013).
// A text answered with a value stays one, the same text and the code point,
// when a code point no rule can read follows it (the review of DESIGN 1013,
// D1: a work bound running out at the last code point of a pass answered a
// text; with a code point after it the same cut was limit_exceeded). The
// rules: at most 64 statements "ante { key } post > out" of ASCII letters,
// digits and + alone (no set, variable, anchor, call, segment, * or ?), each
// with a key or a context after it; the text: 1 024 code points or more,
// followed by U+E000. No rule matches at U+E000 (a key begins with a letter
// or a digit, an empty key's context after it with one), the rules tried
// there (an empty key, a key that begins quantified) fail at 3 steps each at
// most, 192 in all, and the work grows by 1 024 with the code point; the
// growth and the stall bounds grow too; nothing else of the call reads it, so
// the call does what it did without it. The harness counts the inputs that
// reach the invariant; a run of ten inputs or more (any replay of the seeds)
// reaching none fails.
// The same invariant over a wider grammar (DESIGN 1028, the re-review of
// 1013's O1): an input whose first byte is 0xFF is no text of rules but the
// choices of a generator (Grammar below) that writes up to 64 statements
// whose key begins with a code point it must read (a letter, a digit or a
// set of them, never negated), followed by any of letters, sets and
// segments, each quantified by *, + or ? or not, with contexts before and
// after the key (letters, sets, quantifiers), outputs of letters, $1 … $9 of
// the segments the key has and the cursor's | and @; with the second byte's
// bits a filter of the whole first (::[a-z0-9];), `::` steps between the
// statements (::Null; ::Lower; ::Upper; ::NFD; ::NFC; ::[a-m] Lower;, none of
// which changes U+E000) and a filter of the inverse last. No anchor and no
// negated set: U+E000 is in no set and no key begins without a code point,
// so no rule reads it and no context's empty match differs before it from
// the end of the text. The harness counts the generated inputs and, of those
// that reach the invariant, the ones with quantifiers, sets, segments, a
// filter and steps; a run of ten generated inputs or more (the seeds named
// grammar-*) reaching none of a kind fails.
// The sets (DESIGN 1310): an input whose first byte is 0xFE is the choices
// of the generator of tests/txt/set_model.h, which writes up to three
// variables and a rule of one set (code points, ranges, strings,
// properties, variables, nested sets, complements, & and -; with the second
// byte's low bit a code point or a string beside an operator too) and builds
// the same set member by member in a plain model (a std::set of code points
// and one of strings); the rules are read, and what they make of a probe
// text, every member of the model's domain apart and side by side, is what
// the model's set makes of it. The harness counts the inputs of the kind and
// those with &, -, a complement, a string, a property and a variable; a run
// of ten such inputs or more (the seeds named sets-*) reaching none of one
// fails.
// Built with libFuzzer: tests/fuzz/run.sh tests/txt/fuzz/transform_rules_fuzz.cpp 300
// fuzz timeout: 20
// (the timeout: rules of a few bytes may grow a text to the bound, 32 times
// it and 1 Mi code points, a rule applied for each code point of the growth;
// the harness transforms three texts, under the sanitizers about 2 s each)
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>
#include <tests/txt/set_model.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Reach {
        size_t inputs = 0;
        size_t unread_after = 0;   // a value checked again with U+E000 after its text
        size_t generated = 0;      // inputs of the grammar (first byte 0xFF)
        size_t generated_after = 0;   // of them, reaching the invariant
        size_t quantified = 0, sets = 0, segments = 0, filtered = 0, stepped = 0;   // of those, with each kind
        size_t set_inputs = 0;     // inputs of the sets' generator (first byte 0xFE)
        size_t set_ands = 0, set_minuses = 0, set_complements = 0, set_strings = 0, set_properties = 0, set_variables = 0;
    };
    Reach reach;
    constexpr size_t ReachInputs = 10;

    void report_reach() {
        std::fprintf(stderr, "transform_rules: %zu inputs; a value checked again with a code point no rule reads in %zu; "
                     "generated %zu, reaching it %zu (quantifiers %zu, sets %zu, segments %zu, a filter %zu, steps %zu)\n",
                     reach.inputs, reach.unread_after, reach.generated, reach.generated_after, reach.quantified, reach.sets,
                     reach.segments, reach.filtered, reach.stepped);
        check(reach.inputs < ReachInputs || reach.unread_after > 0);
        check(reach.generated < ReachInputs
              || (reach.generated_after > 0 && reach.quantified > 0 && reach.sets > 0 && reach.segments > 0
                  && reach.filtered > 0 && reach.stepped > 0));
        std::fprintf(stderr, "transform_rules: sets %zu (& %zu, - %zu, complements %zu, strings %zu, properties %zu, "
                     "variables %zu)\n", reach.set_inputs, reach.set_ands, reach.set_minuses, reach.set_complements,
                     reach.set_strings, reach.set_properties, reach.set_variables);
        check(reach.set_inputs < ReachInputs
              || (reach.set_ands > 0 && reach.set_minuses > 0 && reach.set_complements > 0 && reach.set_strings > 0
                  && reach.set_properties > 0 && reach.set_variables > 0));
    }

    // the choices of the sets' generator: a byte each, zeros past the end
    struct BytePick {
        const uint8_t* at;
        const uint8_t* end;

        int operator()(int n) noexcept {
            const uint8_t b = at < end ? *at++ : 0;
            return n <= 1 ? 0 : int(b % unsigned(n));
        }
    };

    // The rules of one set against the plain model (above)
    void sets_against_the_model(const uint8_t* bytes, size_t size) {
        ++reach.set_inputs;
        const bool char_operands = size > 1 && (bytes[1] & 1);
        set_model::Generator<BytePick> g{BytePick{bytes + std::min<size_t>(size, 2), bytes + size}, char_operands};
        set_model::Set made;
        const std::string rules = g.rules(made);
        auto t = txt::transliterator::from_rules(string(rules));
        check(t.has_value());   // the generator writes rules, never a text refused
        const std::u32string probe = set_model::probe();
        auto out = t->transform(string(set_model::utf8(probe)));
        check(out.has_value());
        sgcl_fuzz::output(2 * out->size());
        check(std::string(out->as_string_view()) == set_model::utf8(set_model::transform(made, probe)));
        reach.set_ands += g.ands > 0;
        reach.set_minuses += g.minuses > 0;
        reach.set_complements += g.complements > 0;
        reach.set_strings += g.strings > 0;
        reach.set_properties += g.properties > 0;
        reach.set_variables += g.variables > 0;
    }

    // The rules of the wider grammar, written from the bytes after the first
    // (0xFF): each choice a byte, the bytes run out read as zeros
    struct Grammar {
        const uint8_t* at;
        const uint8_t* end;
        bool quantified = false, sets = false, segments = false, filtered = false, stepped = false;

        uint8_t next() noexcept {
            return at < end ? *at++ : 0;
        }

        int pick(int n) noexcept {
            return int(next() % uint8_t(n));
        }

        // a code point it must read: a letter, a digit or a set of them
        std::string atom() {
            switch (pick(4)) {
                case 0: return std::string(1, char('a' + pick(6)));
                case 1: return std::string(1, char('0' + pick(3)));
                case 2: sets = true; return "[a-c]";
                default: sets = true; return "[b0-2]";
            }
        }

        std::string quantifier() {
            static const char* const q[] = {"", "", "*", "+", "?"};
            const char* s = q[pick(5)];
            quantified |= *s != 0;
            return s;
        }

        // what follows the first code point of a key: atoms and segments,
        // each quantified or not (a segment holds atoms, quantified or not)
        std::string rest(int& segs, int most) {
            std::string out;
            for (int k = 0, n = pick(most + 1); k < n; ++k) {
                if (segs < 9 && pick(3) == 0) {
                    ++segs;
                    segments = true;
                    std::string inner;
                    for (int j = 0, m = 1 + pick(2); j < m; ++j) {
                        inner += atom() + quantifier();
                    }
                    out += " (" + inner + ")" + quantifier();
                } else {
                    out += " " + atom() + quantifier();
                }
            }
            return out;
        }

        std::string context() {
            std::string out;
            for (int k = 0, n = 1 + pick(2); k < n; ++k) {
                out += " " + atom() + quantifier();
            }
            return out;
        }

        std::string statement() {
            int segs = 0;
            std::string key = atom() + rest(segs, 3);
            std::string left = key;
            if (pick(3) == 0) {
                left = context() + " {" + key;
                if (pick(2)) {
                    left += " }" + context();
                } else {
                    left += " }";
                }
            } else if (pick(3) == 0) {
                left = key + " }" + context();
            }
            // the output: letters and segment references, and at most one
            // cursor, an @ only beside it (UTS #35: a cursor's offset is
            // written next to the |)
            std::string out;
            const int n = pick(4);
            const int cursor_at = pick(n + 2);   // n + 1: no cursor
            static const char* const cursors[] = {" |", " | @", " @ |", " | @ @"};
            for (int k = 0; k <= n; ++k) {
                if (k == cursor_at) {
                    out += cursors[pick(4)];
                }
                if (k == n) {
                    break;
                }
                if (segs && pick(3) == 0) {
                    out += " $" + std::to_string(1 + pick(segs));
                } else {
                    out += " " + std::string(1, char('a' + pick(6)));
                }
            }
            return left + " >" + out + ";\n";
        }

        std::string rules() {
            const uint8_t flags = next();
            std::string out;
            if (flags & 1) {
                filtered = true;
                out += "::[a-z0-9];\n";
            }
            for (int k = 0, n = 1 + pick(64); k < n; ++k) {
                if ((flags & 2) && pick(6) == 0) {
                    stepped = true;
                    static const char* const steps[] = {"::Null;\n", "::Lower;\n", "::Upper;\n", "::NFD;\n",
                                                        "::NFC;\n", "::[a-m] Lower;\n"};
                    out += steps[pick(6)];
                }
                out += statement();
            }
            if (flags & 4) {
                out += "::([a-z]);\n";
            }
            return out;
        }
    };

    // The invariant of D1 over texts of 1 024 code points or more, one
    // ending in each of a few letters (its pass's last code point): a value
    // followed by U+E000 is the same value followed by it. True when one
    // text reached it
    bool unread_after(const txt::transliterator& t) {
        std::string mixed;
        while (mixed.size() < 1024) {
            mixed += "ab ba 12 aab ";
        }
        bool reached = false;
        for (const std::string& few : {mixed, std::string(1023, 'x') + "a", std::string(1023, 'x') + "1"}) {
            auto made = t.transform(string(few));
            if (!made) {
                continue;
            }
            reached = true;
            ++reach.unread_after;
            const std::string with_unread = few + "\uE000";
            auto again = t.transform(string(with_unread));
            check(again.has_value());
            sgcl_fuzz::output(2 * again->size());
            check(*again == string(std::string(made->as_string_view()) + "\uE000"));
        }
        return reached;
    }

    // the statements the invariant holds for (above): "ante { key } post >
    // out", the patterns of letters, digits and +, the output of letters,
    // digits and the cursor's | and @, a key or a context after it
    bool reads_ascii_alone(std::string_view rules) {
        auto only = [](std::string_view part, std::string_view extra) {
            for (char c : part) {
                const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' '
                             || c == '\n' || extra.find(c) != std::string_view::npos;
                if (!ok) {
                    return false;
                }
            }
            return true;
        };
        auto has_letter = [](std::string_view part) {
            for (char c : part) {
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
                    return true;
                }
            }
            return false;
        };
        size_t statements = 0;
        while (!rules.empty()) {
            const size_t end = rules.find(';');
            std::string_view st = rules.substr(0, end);
            rules = end == std::string_view::npos ? std::string_view() : rules.substr(end + 1);
            if (!has_letter(st) && only(st, "")) {
                continue;   // empty
            }
            if (++statements > 64) {
                return false;
            }
            const size_t arrow = st.find('>');
            if (arrow == std::string_view::npos || st.find('>', arrow + 1) != std::string_view::npos
                || !only(st.substr(arrow + 1), "|@")) {
                return false;
            }
            std::string_view left = st.substr(0, arrow);
            const size_t open = left.find('{');
            if (open != std::string_view::npos) {
                left = left.substr(open + 1);   // the context before
            }
            const size_t close = left.find('}');
            const std::string_view key = left.substr(0, close);
            const std::string_view post = close == std::string_view::npos ? std::string_view() : left.substr(close + 1);
            if (!only(st.substr(0, arrow), "+{}") || (!has_letter(key) && !has_letter(post))) {
                return false;
            }
            // the first of the key, or of the context after an empty key, a letter or a digit
            const std::string_view first = has_letter(key) ? key : post;
            for (char c : first) {
                if (c == '+') {
                    return false;
                }
                if (c != ' ' && c != '\n') {
                    break;
                }
            }
        }
        return statements > 0;
    }

    void run(const txt::transliterator& t, const string& text) {
        auto made = t.transform(text);
        if (!made) {
            // a bound passed: limit_exceeded, never the rest of the text as
            // it is (DESIGN 1013), its place a byte of the text, the same
            // answer twice
            check(made.error().why() == txt::transform_error::reason::limit_exceeded);
            // what the call held before it stopped: up to the growth bound
            // in code points, each at least a byte of the text it would have
            // made, reported as the output the row counts (as the result
            // was before DESIGN 1013 answered with an error)
            sgcl_fuzz::output(2 * (32 * text.size() + (size_t(1) << 20)));
            check(made.error().offset() <= text.size());
            check(!made.error().message().empty());
            if (text.size() <= (size_t(1) << 16)) {
                auto again = t.transform(text);
                check(!again && again.error().offset() == made.error().offset()
                      && again.error().message() == made.error().message());
            }
            return;
        }
        const string& out = *made;
        sgcl_fuzz::output(2 * out.size());
        // the bound counts code points of 4 bytes at most each: no application
        // of a rule, and no step, that would pass it is made
        check(out.size() <= 4 * (32 * text.size() + (size_t(1) << 20)));
        check(utf8::valid(out.as_string_view()));
        if (out.size() <= (size_t(1) << 16)) {
            check(t.transform(text) == out);   // the same twice (a short page: a long one costs the time)
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    static const bool reported = std::atexit(report_reach) == 0;
    (void)reported;
    ++reach.inputs;
    if (size > (size_t(1) << 20)) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(bytes), size);
    if (size > 0 && bytes[0] == 0xFE) {
        sets_against_the_model(bytes, size);
        return 0;
    }
    if (size > 0 && bytes[0] == 0xFF) {
        // the wider grammar: rules written from the choices
        ++reach.generated;
        Grammar g{bytes + 1, bytes + size};
        const std::string made = g.rules();
        auto t = txt::transliterator::from_rules(string(made));
        check(t.has_value());   // the grammar writes rules, never a text refused
        run(*t, string("Hello, Привет, abc 123 aaa."));
        if (unread_after(*t)) {
            ++reach.generated_after;
            reach.quantified += g.quantified;
            reach.sets += g.sets;
            reach.segments += g.segments;
            reach.filtered += g.filtered;
            reach.stepped += g.stepped;
        }
        return 0;
    }
    string rules(text);
    auto t = txt::transliterator::from_rules(rules);
    if (!t) {
        check(t.error().offset() <= size);
        check(!t.error().message().empty());
        return 0;
    }
    const string sample("Hello, Привет, Ελληνικά, 中文, abc 123 aaa.");
    run(*t, sample);
    if (reads_ascii_alone(text)) {
        unread_after(*t);
    }
    if (size <= 4096) {
        run(*t, rules);
    }
    if (t->has_inverse()) {
        run(t->inverse(), sample);
    }
    return 0;
}
