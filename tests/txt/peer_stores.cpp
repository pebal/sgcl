//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt: the table of peer stores (package 1270, tests/common/peer_stores.h): a
// row for every store rules_lint G6 lists in txt, held to the lint's list by
// tests/tools/peer_stores_test.py. The stores a text from outside fills (a
// pattern, rules, a template, a catalog, a stylesheet) are read at n and at
// 4n units of that text: the work counted, the bytes per unit in Debug, the
// bound the text's own length or the module's limits give. Each is one
// text, one parse: no store here is shared by clients.
#include <sgcl/txt/catalog.h>
#include <sgcl/txt/css.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>
#include <sgcl/txt/stencil.h>
#include <sgcl/txt/stencil_set.h>
#include <sgcl/txt/transliterate.h>
#include <tests/common/peer_stores.h>
#include <tests/types.h>

#include <cstdio>
#include <string>

namespace {
    using peer_stores::source;
    namespace txt = sgcl::txt;
    using sgcl::string;

    // A word of letters for a number: distinct numbers, distinct words
    std::string word(size_t i) {
        std::string w = "q";
        do {
            w += char('a' + i % 26);
            i /= 26;
        } while (i);
        return w;
    }

    // ---- transliteration rules: n variables, each used in a rule with a
    // set holding a string and a segment before it, and in a rule of its own
    std::string rules_of(size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            const std::string w = word(i);
            r += "$v" + w + " = " + w + " ;\n";
            r += "[a-c {" + w + "z}] $v" + w + " > x ;\n";
            r += "(k) $v" + w + " > $1 ;\n";
        }
        return r;
    }

    size_t rules_compile(const std::string& rules) {
        auto t = txt::transliterator::from_rules(string(rules));
        return t ? 1 : 0;
    }

    void translit_rules(const peer_stores::row& r) {
        // the bound: 1 MiB of rules and 65 536 rules and steps (transliterator::from_rules)
        ASSERT_EQ(rules_compile(rules_of(500)), 1u);
        std::string past;
        for (size_t i = 0; i < 70000; ++i) {
            past += "a > b ;\n";
        }
        EXPECT_EQ(rules_compile(past), 0u);   // past 65 536 rules: refused
        peer_stores::work(r, rules_of, rules_compile, linearity::Options{.n = 200, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 2 999.2 B of peak and 4 118.8 B allocated a unit (n = 200 against 4n; DESIGN 1310:
        // each set's count of uses, 4 B); the bound those figures times 1.5 (the peak) and 1.25 (allocated),
        // rounded up to 8
        peer_stores::memory(r, rules_of, rules_compile,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 4504, .allocated_per_unit = 5152});
    }

    // ---- ONE set of n members: n strings, or n nested sets of a code
    // point each (each nested set a union with the set so far)
    std::string hex_point(size_t i) {
        char b[24];
        std::snprintf(b, sizeof b, "\\x{%zx}", size_t(0x100) + 2 * i);
        return b;
    }

    std::string set_strings_of(size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += "{" + word(i) + "}";
        }
        return r + "] ;\n$v > x ;\n";
    }

    std::string set_ranges_of(size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += "[" + hex_point(i) + "]";
        }
        return r + "] ;\n$v > x ;\n";
    }

    // The bound of a set's work (DESIGN 1310): a set read again and again
    // with one more member ([$v a] in k rules, $v of 4 096 members) costs
    // the variable's members at each use, 64 steps a code point of the rules
    // and 16 Mi at most; past it the rules are refused with its reason
    std::string set_uses_of(const std::string& members, size_t k) {
        std::string r = "$v = [" + members + "] ;\n";
        for (size_t i = 0; i < k; ++i) {
            r += "[$v a] > x ;\n";
        }
        return r;
    }

    void refused_at_the_set_work(const std::string& members, size_t read, size_t past) {
        ASSERT_EQ(rules_compile(set_uses_of(members, read)), 1u);
        auto t = txt::transliterator::from_rules(string(set_uses_of(members, past)));
        ASSERT_FALSE(t.has_value());
        EXPECT_EQ(std::string(t.error().message().as_string_view()),
                  "rules whose sets take more than 64 steps a code point of them and 16 Mi "
                  "(sets of variables and properties combined)");
    }

    // One set of n strings: the work and the bytes linear (DESIGN 1310: a
    // union's members merged by doubling), the set's work at its bound
    void uset_strings_one(const peer_stores::row& r) {
        ASSERT_EQ(rules_compile(set_strings_of(100)), 1u);
        std::string strings;
        for (size_t i = 0; i < 4096; ++i) {
            strings += "{" + word(i) + "}";
        }
        // measured: 39 558 steps a use (a string counts its code points too), 400 uses read, 500 refused
        refused_at_the_set_work(strings, 100, 1000);
        peer_stores::work(r, set_strings_of, rules_compile, linearity::Options{.n = 250, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 110.1 B of peak and 269.7 B allocated a unit (n = 250 against 4n); the
        // bound those figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, set_strings_of, rules_compile,
                            memory_linearity::Options{.n = 250, .peak_per_unit = 168, .allocated_per_unit = 344});
    }

    // One set of n nested sets: the work and the bytes linear (DESIGN 1310),
    // the set's work at its bound
    void uset_ranges_one(const peer_stores::row& r) {
        ASSERT_EQ(rules_compile(set_ranges_of(100)), 1u);
        std::string points;
        for (size_t i = 0; i < 4096; ++i) {
            points += hex_point(i);
        }
        // measured: 8 194 steps a use, 2 500 uses read, 3 000 refused
        refused_at_the_set_work(points, 1000, 4000);
        peer_stores::work(r, set_ranges_of, rules_compile, linearity::Options{.n = 250, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 130.4 B of peak and 275.8 B allocated a unit (n = 250 against 4n); the
        // bound those figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, set_ranges_of, rules_compile,
                            memory_linearity::Options{.n = 250, .peak_per_unit = 200, .allocated_per_unit = 352});
    }

    // ---- n rule sets of one rule each: a rule after a step begins a rule set
    std::string rule_sets_of(size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            r += word(i) + " > x ;\n::Lower ;\n";
        }
        return r;
    }

    void translit_rule_sets(const peer_stores::row& r) {
        // the bound: 65 536 rules and steps together (MaxRules), refused past it
        ASSERT_EQ(rules_compile(rule_sets_of(500)), 1u);
        EXPECT_EQ(rules_compile(rule_sets_of(40000)), 0u);   // 80 000 rules and steps: refused
        peer_stores::work(r, rule_sets_of, rules_compile, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 1 166.3 B of peak and 1 551.4 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, rule_sets_of, rules_compile,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 1752, .allocated_per_unit = 1944});
    }

    // ---- a transform of n steps (::Lower;)
    std::string steps_of(size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            r += "::Lower ;\n";
        }
        return r;
    }

    void translit_steps(const peer_stores::row& r) {
        ASSERT_EQ(rules_compile(steps_of(1000)), 1u);
        EXPECT_EQ(rules_compile(steps_of(70000)), 0u);   // past 65 536 steps: refused
        peer_stores::work(r, steps_of, rules_compile, linearity::Options{.n = 1000, .max_n = size_t(1) << 15});
        // Debug 2026-11-12: 243.8 B of peak and 425.2 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, steps_of, rules_compile,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 368, .allocated_per_unit = 536});
    }

    // ---- regular expressions: n classes, or one class of n items

    std::string classes_of(size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += "[" + hex_point(i) + "a]";
        }
        return p;
    }

    std::string items_of(size_t n) {
        std::string p = "[";
        for (size_t i = 0; i < n; ++i) {
            p += hex_point(i);
        }
        return p + "]";
    }

    size_t regex_compile(const std::string& p) {
        auto re = txt::regex::compile(string(p));
        return re ? 1 : 0;
    }

    void regex_classes(const peer_stores::row& r) {
        // the bound: the program's instructions, MaxRegexInsts (20 000), checked as it is built
        ASSERT_EQ(regex_compile(classes_of(1000)), 1u);
        EXPECT_EQ(regex_compile(classes_of(30000)), 0u);
        peer_stores::work(r, classes_of, regex_compile, linearity::Options{.n = 500, .max_n = size_t(1) << 14});
        // Debug 2026-11-13: 259.5 B of peak and 403.5 B allocated a unit (n = 500 against 4n; DESIGN 1378: the
        // class's copy in the kept program's managed blocks, 32 B and its items, and its instruction's, 16 B,
        // beside the compiler's); the bound those figures times 1.5 (the peak) and 1.25 (allocated), rounded up
        // to 8
        peer_stores::memory(r, classes_of, regex_compile,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 392, .allocated_per_unit = 512});
    }

    void regex_items(const peer_stores::row& r) {
        // the bound: an item a member written, the pattern's length
        ASSERT_EQ(regex_compile(items_of(1000)), 1u);
        peer_stores::work(r, items_of, regex_compile, linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
        // Debug 2026-11-13: 57.0 B of peak and 73.3 B allocated a unit (n = 1000 against 4n; DESIGN 1378: the
        // item's copy in the kept program's managed block, 16 B, beside the compiler's); the bound those figures
        // times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, items_of, regex_compile,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 88, .allocated_per_unit = 96});
    }

    // ---- a set of n patterns
    sgcl::vector<string> patterns_of(size_t n) {
        sgcl::vector<string> v;
        for (size_t i = 0; i < n; ++i) {
            v.push_back(string(word(i) + "[0-9]+"));
        }
        return v;
    }

    size_t set_compile(const sgcl::vector<string>& v) {
        auto s = txt::regex_set::compile(v);
        return s ? s->size() : 0;
    }

    void regex_set_patterns(const peer_stores::row& r) {
        // the bound: the patterns given, each MaxRegexInsts (20 000) at most; a part and an owner an instruction
        ASSERT_EQ(set_compile(patterns_of(300)), 300u);
        peer_stores::work(r, patterns_of, set_compile, linearity::Options{.n = 200, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 1 844.9 B of peak and 2 370.1 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8. Debug 2026-11-13, the joined program
        // managed (DESIGN 1378): 1 745.1 and 2 270.3, under the same bound
        peer_stores::memory(r, patterns_of, set_compile,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 2768, .allocated_per_unit = 2968});
    }

    // ---- a message pattern of n arguments, each plain, a number, a date
    // and a select
    std::string message_of(size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            const std::string a = "a" + std::to_string(i);
            p += "{" + a + "} {" + a + ", number} {" + a + ", date} {" + a + ", select, k" + std::to_string(i) +
                 " {x} other {y}} ";
        }
        return p;
    }

    size_t message_parse(const std::string& p) {
        auto m = txt::message_format::parse(string(p), txt::locale(string("en")));
        return m ? 1 : 0;
    }

    void message_parts(const peer_stores::row& r) {
        // the bound: a node, case, number or date an argument written, the pattern's length
        ASSERT_EQ(message_parse(message_of(200)), 1u);
        peer_stores::work(r, message_of, message_parse, linearity::Options{.n = 200, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 3 248.8 B of peak and 3 751.2 B allocated a unit (n = 200 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, message_of, message_parse,
                            memory_linearity::Options{.n = 200, .peak_per_unit = 4880, .allocated_per_unit = 4696});
    }

    // ---- a .po catalog of n messages
    std::string po_of(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "msgid \"k" + std::to_string(i) + "\"\nmsgstr \"v" + std::to_string(i) + "\"\n\n";
        }
        return t;
    }

    size_t po_parse(const std::string& t) {
        auto c = txt::catalog::parse_po(t);
        return c ? c->size() : 0;
    }

    void catalog_tables(const peer_stores::row& r) {
        // the bound: an entry a message of the file, the file's length
        ASSERT_EQ(po_parse(po_of(500)), 500u);
        peer_stores::work(r, po_of, po_parse, linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
        // Debug 2026-11-12: 324.9 B of peak and 456.0 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, po_of, po_parse,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 488, .allocated_per_unit = 576});
    }

    // ---- a stylesheet: a rule of n declarations, each followed by an item
    // that is no declaration (an error)
    std::string sheet_of(size_t n) {
        std::string t = "a {";
        for (size_t i = 0; i < n; ++i) {
            t += " p" + std::to_string(i) + ": v; 1;";
        }
        return t + " }";
    }

    size_t sheet_parse(const std::string& t) {
        auto s = txt::css_stylesheet::parse(t);
        return s.rules().empty() ? 0 : s.rules()[0].declarations.size() + s.errors().size();
    }

    void css_sheet(const peer_stores::row& r) {
        // the bound: a declaration or an error a token of the sheet, the sheet's length
        ASSERT_EQ(sheet_parse(sheet_of(300)), 600u);
        peer_stores::work(r, sheet_of, sheet_parse, linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
        // Debug 2026-11-12: 912.7 B of peak and 1 174.9 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, sheet_of, sheet_parse,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 1376, .allocated_per_unit = 1472});
    }

    // ---- a stylesheet of n rules, one declaration each
    std::string rules_sheet_of(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "r" + std::to_string(i) + " { p: v; } ";
        }
        return t;
    }

    size_t rules_parse(const std::string& t) {
        auto s = txt::css_stylesheet::parse(t);
        size_t d = 0;
        for (auto& rule : s.rules()) {
            d += rule.declarations.size();
        }
        return d;
    }

    void css_rules(const peer_stores::row& r) {
        // the bound: a declaration a token of its block, the sheet's length
        ASSERT_EQ(rules_parse(rules_sheet_of(300)), 300u);
        peer_stores::work(r, rules_sheet_of, rules_parse, linearity::Options{.n = 1000, .max_n = size_t(1) << 17});
        // Debug 2026-11-12: 1 136.6 B of peak and 1 398.7 B allocated a unit (n = 1000 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, rules_sheet_of, rules_parse,
                            memory_linearity::Options{.n = 1000, .peak_per_unit = 1712, .allocated_per_unit = 1752});
    }

    // ---- a template of n distinct names, literals and calls of a function
    std::string template_of(size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "{{ .f" + std::to_string(i) + " | upper }}{{ \"s" + std::to_string(i) + "\" }}";
        }
        return t;
    }

    size_t template_parse(const std::string& t) {
        auto s = txt::stencil::parse(string(t));
        return s ? 1 : 0;
    }

    void stencil_tables(const peer_stores::row& r) {
        // the bound: a name, literal or call a token of the template, the template's length
        ASSERT_EQ(template_parse(template_of(300)), 1u);
        peer_stores::work(r, template_of, template_parse, linearity::Options{.n = 500, .max_n = size_t(1) << 16});
        // Debug 2026-11-12: 409.6 B of peak and 423.9 B allocated a unit (n = 500 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, template_of, template_parse,
                            memory_linearity::Options{.n = 500, .peak_per_unit = 616, .allocated_per_unit = 536});
    }

    // ---- a set of n files, each a define and a call of it, and a shared
    // file of n defines; read as a set of stencils and of html stencils
    txt::stencil_files files_of(size_t n) {
        txt::stencil_files fs;
        std::string shared;
        for (size_t i = 0; i < n; ++i) {
            const std::string k = std::to_string(i);
            fs.insert_or_assign(string("p" + k + ".html"),
                                string("<p>{{ define \"d" + k + "\" }}x{{ .a }}{{ end }}{{ template \"d" + k +
                                       "\" . }}{{ template \"s" + k + "\" . }}</p>"));
            shared += "{{ define \"s" + k + "\" }}<b>{{ .b }}</b>{{ end }}";
        }
        fs.insert_or_assign(string("_shared.html"), string(shared));
        return fs;
    }

    size_t set_parse(const txt::stencil_files& fs) {
        auto a = txt::stencil_set::parse(fs);
        auto b = txt::html_stencil_set::parse(fs);
        return a && b ? a->names().size() : 0;
    }

    void stencil_set_tables(const peer_stores::row& r) {
        // the bound: a file, entry, routine, call or copy a file or a define of the set, the files' length
        ASSERT_EQ(set_parse(files_of(100)), 201u);   // 100 files, their 100 shared defines and the shared file
        peer_stores::work(r, files_of, set_parse, linearity::Options{.n = 100, .max_n = size_t(1) << 13});
        // Debug 2026-11-12: 5 024.4 B of peak and 7 534.2 B allocated a unit (n = 100 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, files_of, set_parse,
                            memory_linearity::Options{.n = 100, .peak_per_unit = 7544, .allocated_per_unit = 9424});
    }

    // ---- ONE file of n defines, each called in the file
    txt::stencil_files one_file_of(size_t n) {
        txt::stencil_files fs;
        std::string t = "<p>";
        for (size_t i = 0; i < n; ++i) {
            const std::string k = std::to_string(i);
            t += "{{ define \"d" + k + "\" }}x{{ .a }}{{ end }}{{ template \"d" + k + "\" . }}";
        }
        fs.insert_or_assign(string("p.html"), string(t + "</p>"));
        return fs;
    }

    void stencil_file_links(const peer_stores::row& r) {
        // the bound: a routine a define, a call a template action of the file: the file's length
        // the set names the file alone: a define of a file not shared stays the file's own (its routine)
        ASSERT_EQ(set_parse(one_file_of(100)), 1u);
        peer_stores::work(r, one_file_of, set_parse, linearity::Options{.n = 100, .max_n = size_t(1) << 14});
        // Debug 2026-11-12: 1 978.0 B of peak and 2 959.7 B allocated a unit (n = 100 against 4n); the bound those
        // figures times 1.5 (the peak) and 1.25 (allocated), rounded up to 8
        peer_stores::memory(r, one_file_of, set_parse,
                            memory_linearity::Options{.n = 100, .peak_per_unit = 2968, .allocated_per_unit = 3704});
    }

    const char* const OneText = "one text, one parse: the store is the parse's own";

    using peer_stores::grows;

    const peer_stores::row Rows[] = {
        // the transliterator's rules (transliterator::from_rules: a program's, or rules read from outside). One
        // compile holds one Patterns and one Transform; a rule set is a run of rules between two steps; a set and a
        // variable are as many as the rules write
        {"sgcl::txt::detail::translit::USet::ranges", source::input, grows::both,
         "a range a member written, 1 MiB of rules (MaxRulesBytes), the sets' work 64 steps a code point of the "
         "rules and 16 Mi (RulesSetWorkPerCodePoint); the property sets of the process's cache a finite list of "
         "Unicode's properties",
         OneText, {&uset_ranges_one}, {&translit_rules}},
        {"sgcl::txt::detail::translit::USet::strings", source::input, grows::both,
         "a string a {…} written, 1 MiB of rules, the sets' work 64 steps a code point of the rules and 16 Mi",
         OneText, {&uset_strings_one}, {&translit_rules}},
        {"sgcl::txt::detail::translit::Patterns::nodes", source::input, grows::one_store,
         "a node an element written, 1 MiB of rules", OneText, {&translit_rules}, {}},
        {"sgcl::txt::detail::translit::Patterns::pool", source::input, grows::one_store,
         "a node of a sequence an element written", OneText, {&translit_rules}, {}},
        {"sgcl::txt::detail::translit::Patterns::sets", source::input, grows::one_store, "a set a [ ] written",
         OneText, {&translit_rules}, {}},
        {"sgcl::txt::detail::translit::RuleSet::rules", source::input, grows::both, "65 536 rules (MaxRules)",
         OneText, {&translit_rules}, {&translit_rule_sets}},
        {"sgcl::txt::detail::translit::RuleSet::exact", source::input, grows::both,
         "an entry a rule's first code point, the rules", OneText, {&translit_rules}, {&translit_rule_sets}},
        {"sgcl::txt::detail::translit::RuleSet::buckets", source::input, grows::both, "an entry a rule, the rules",
         OneText, {&translit_rules}, {&translit_rule_sets}},
        {"sgcl::txt::detail::translit::RuleSet::any", source::input, grows::both, "an entry a rule, the rules",
         OneText, {&translit_rules}, {&translit_rule_sets}},
        // a variable's patterns: one a count of segments before a use, nine at most (a variable's own store is
        // held to that constant); the variables are as many as the rules define
        {"sgcl::txt::detail::translit::Reader::Var::pat_more", source::input, grows::stores,
         "nine a variable at most (a count of the segments before a use), the variables the rules' length",
         OneText, {}, {&translit_rules}},
        {"sgcl::txt::detail::translit::Transform::steps", source::input, grows::one_store, "65 536 steps (MaxRules)",
         OneText, {&translit_steps}, {}},
        // a regular expression's kept program (DESIGN 1378: the compiler's program copied once into managed blocks,
        // the compiler's own freed by the call): one program a pattern, a regex_set's the patterns' programs joined
        {"sgcl::txt::detail::KeptProgram::items", source::input, grows::one_store,
         "an item a member written, the pattern's length: every class's items in the program's one block",
         OneText, {&regex_items}, {}},
        {"sgcl::txt::detail::KeptProgram::insts", source::input, grows::one_store,
         "MaxRegexInsts (20 000) a pattern, compared as the compiler's program is built and copied at its size",
         OneText, {&regex_classes}, {}},
        {"sgcl::txt::detail::KeptProgram::classes", source::input, grows::one_store,
         "a class an instruction, MaxRegexInsts", OneText, {&regex_classes}, {}},
        {"sgcl::txt::detail::RegexSetState::patterns", source::input, grows::one_store,
         "a pattern given, the patterns' list", OneText, {&regex_set_patterns}, {}},
        {"sgcl::txt::detail::RegexSetState::parts", source::input, grows::one_store, "a part a pattern given",
         OneText, {&regex_set_patterns}, {}},
        {"sgcl::txt::detail::RegexSetState::owner", source::input, grows::one_store,
         "an owner an instruction, MaxRegexInsts (20 000) a pattern", OneText, {&regex_set_patterns}, {}},
        // a message pattern (ICU MessageFormat): one MessageData a pattern, its lists flat
        {"sgcl::txt::detail::MessageData::nodes", source::input, grows::one_store,
         "a node an argument or a run of text written", OneText, {&message_parts}, {}},
        {"sgcl::txt::detail::MessageData::cases", source::input, grows::one_store,
         "a case a selector's case written", OneText, {&message_parts}, {}},
        {"sgcl::txt::detail::MessageData::numbers", source::input, grows::one_store,
         "a format a number argument written", OneText, {&message_parts}, {}},
        {"sgcl::txt::detail::MessageData::dates", source::input, grows::one_store, "a format a date argument written",
         OneText, {&message_parts}, {}},
        // a catalog's tables (.po, .mo): one catalog a file
        {"sgcl::txt::detail::CatalogData::first", source::input, grows::one_store,
         "an entry a message of the file, plus one", OneText, {&catalog_tables}, {}},
        {"sgcl::txt::detail::CatalogData::hashes", source::input, grows::one_store, "an entry a message of the file",
         OneText, {&catalog_tables}, {}},
        // a stylesheet: a rule's declarations, the sheet's errors
        {"sgcl::txt::css_rule::declarations", source::input, grows::both,
         "a declaration a token of the block, the sheet's length", OneText, {&css_sheet}, {&css_rules}},
        {"sgcl::txt::detail::CssSheetState::errors", source::input, grows::one_store,
         "an error a token of the sheet at most", OneText, {&css_sheet}, {}},
        // a template (one state a template) and a set of templates (one state a set, links a file)
        {"sgcl::txt::detail::StencilState::names", source::input, grows::one_store, "a distinct name a path written",
         OneText, {&stencil_tables}, {}},
        {"sgcl::txt::detail::StencilState::literals", source::input, grows::one_store, "a literal a token written",
         OneText, {&stencil_tables}, {}},
        {"sgcl::txt::detail::StencilState::functions", source::input, grows::one_store, "a function a call written",
         OneText, {&stencil_tables}, {}},
        {"sgcl::txt::detail::StencilLinks::routines", source::input, grows::both,
         "a routine a define or block of the file", OneText, {&stencil_file_links}, {&stencil_set_tables}},
        {"sgcl::txt::detail::StencilLinks::calls", source::input, grows::both, "a call a template action of the file",
         OneText, {&stencil_file_links}, {&stencil_set_tables}},
        {"sgcl::txt::detail::StencilSetState::files", source::input, grows::one_store, "a file given", OneText,
         {&stencil_set_tables}, {}},
        {"sgcl::txt::detail::StencilSetState::entries", source::input, grows::one_store,
         "a file or a define of a shared file", OneText, {&stencil_set_tables}, {}},
        {"sgcl::txt::detail::StencilSetState::copies", source::input, grows::one_store,
         "a copy a routine and a context it is entered in (html), the routines times the contexts its text writes",
         OneText, {&stencil_set_tables}, {}},
        // the program's own data
        {"sgcl::txt::detail::ValueObject::fields", source::program, grows::one_store,
         "a field the program writes; a pair a stencil makes holds two", "the program's own data", {}, {}},
        {"sgcl::txt::stencil_functions::_named", source::program, grows::one_store, "a function the program adds",
         "the program's own table", {}, {}},
        {"sgcl::txt::detail::TabCoreOf::_cells", source::program, grows::one_store,
         "the cells of the lines written since the last flush; the program's text", "the program's own writer", {},
         {}},
        {"sgcl::txt::detail::TabCoreOf::_line_start", source::program, grows::one_store,
         "a line written since the last flush", "the program's own writer", {}, {}},
    };
}

PEER_STORES_TABLE(PeerStores_Txt, Rows);
