//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML Schema 1.0 Part 2, Appendix F (regular expressions), translated to
// txt::regex's syntax a token at a time: a pattern's structure (groups,
// branches, quantifiers) is the same in both and is copied, checked as it
// goes (balanced groups, a quantifier after an atom, counts in order); its
// atoms are rewritten — a character as \x{...}, a class as the ranges of its
// set. Nothing recurses on the pattern: groups are a counter, a class's
// nested subtractions ([A-[B-[C]]] = A - (B - C)) a list folded from inside.
#include <src/encoding/detail/xsd_regex.h>

#include <sgcl/txt/properties.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    void XsdCharSet::add(char32_t lo, char32_t hi) {
        if (lo > hi) {
            return;
        }
        _r.emplace_back(lo, hi);
        _normalize();
    }

    void XsdCharSet::append(char32_t lo, char32_t hi) {
        if (!_r.empty() && lo <= _r.back().second + 1) {
            _r.back().second = std::max(_r.back().second, hi);
        } else {
            _r.emplace_back(lo, hi);
        }
    }

    void XsdCharSet::add(const XsdCharSet& s) {
        _r.insert(_r.end(), s._r.begin(), s._r.end());
        _normalize();
    }

    XsdCharSet XsdCharSet::of(std::vector<Range> ranges) {
        XsdCharSet s;
        s._r = std::move(ranges);
        s._normalize();
        return s;
    }

    void XsdCharSet::_normalize() {
        std::sort(_r.begin(), _r.end());
        size_t out = 0;
        for (size_t i = 0; i < _r.size(); ++i) {
            if (out && _r[i].first <= _r[out - 1].second + 1) {
                _r[out - 1].second = std::max(_r[out - 1].second, _r[i].second);
            } else {
                _r[out++] = _r[i];
            }
        }
        _r.resize(out);
    }

    XsdCharSet XsdCharSet::complement() const {
        XsdCharSet c;
        char32_t next = 0;
        for (auto& [lo, hi] : _r) {
            if (lo > next) {
                c._r.emplace_back(next, lo - 1);
            }
            next = hi + 1;
        }
        if (next <= 0x10FFFF) {
            c._r.emplace_back(next, 0x10FFFF);
        }
        return c;
    }

    XsdCharSet XsdCharSet::minus(const XsdCharSet& s) const {
        // A ∩ ¬B, the two sorted lists walked together
        XsdCharSet not_s = s.complement();
        XsdCharSet out;
        size_t i = 0, j = 0;
        while (i < _r.size() && j < not_s._r.size()) {
            char32_t lo = std::max(_r[i].first, not_s._r[j].first);
            char32_t hi = std::min(_r[i].second, not_s._r[j].second);
            if (lo <= hi) {
                out._r.emplace_back(lo, hi);
            }
            if (_r[i].second < not_s._r[j].second) {
                ++i;
            } else {
                ++j;
            }
        }
        return out;
    }

    bool XsdCharSet::contains(char32_t c) const noexcept {
        auto it = std::upper_bound(_r.begin(), _r.end(), c, [](char32_t v, const Range& r) { return v < r.first; });
        return it != _r.begin() && (it - 1)->second >= c;
    }

    namespace {
        // The general categories, each a set, made in one walk of the code
        // points the first time a pattern names one
        struct Categories {
            std::array<XsdCharSet, 30> sets;   // by txt::category
        };

        const Categories& categories() {
            static const Categories c = [] {
                Categories out;
                char32_t start = 0;
                unsigned current = unsigned(txt::category_of(char32_t(0)));
                for (char32_t cp = 1; cp <= 0x110000; ++cp) {
                    unsigned k = cp <= 0x10FFFF ? unsigned(txt::category_of(cp)) : 255;
                    if (k != current) {
                        if (current < 30) {
                            out.sets[current].append(start, cp - 1);
                        }
                        start = cp;
                        current = k;
                    }
                }
                return out;
            }();
            return c;
        }

        using Cat = txt::category;

        struct CategoryName {
            const char* name;
            std::initializer_list<Cat> members;
        };

        // XML Schema 1.0 Part 2, F.1.1: the categories by their codes (C
        // without Cs: a surrogate is no character of XML)
        const CategoryName CategoryNames[] = {
            {"L", {Cat::uppercase_letter, Cat::lowercase_letter, Cat::titlecase_letter, Cat::modifier_letter, Cat::other_letter}},
            {"Lu", {Cat::uppercase_letter}},
            {"Ll", {Cat::lowercase_letter}},
            {"Lt", {Cat::titlecase_letter}},
            {"Lm", {Cat::modifier_letter}},
            {"Lo", {Cat::other_letter}},
            {"M", {Cat::nonspacing_mark, Cat::spacing_mark, Cat::enclosing_mark}},
            {"Mn", {Cat::nonspacing_mark}},
            {"Mc", {Cat::spacing_mark}},
            {"Me", {Cat::enclosing_mark}},
            {"N", {Cat::decimal_number, Cat::letter_number, Cat::other_number}},
            {"Nd", {Cat::decimal_number}},
            {"Nl", {Cat::letter_number}},
            {"No", {Cat::other_number}},
            {"P", {Cat::connector_punctuation, Cat::dash_punctuation, Cat::open_punctuation, Cat::close_punctuation, Cat::initial_punctuation,
                   Cat::final_punctuation, Cat::other_punctuation}},
            {"Pc", {Cat::connector_punctuation}},
            {"Pd", {Cat::dash_punctuation}},
            {"Ps", {Cat::open_punctuation}},
            {"Pe", {Cat::close_punctuation}},
            {"Pi", {Cat::initial_punctuation}},
            {"Pf", {Cat::final_punctuation}},
            {"Po", {Cat::other_punctuation}},
            {"Z", {Cat::space_separator, Cat::line_separator, Cat::paragraph_separator}},
            {"Zs", {Cat::space_separator}},
            {"Zl", {Cat::line_separator}},
            {"Zp", {Cat::paragraph_separator}},
            {"S", {Cat::math_symbol, Cat::currency_symbol, Cat::modifier_symbol, Cat::other_symbol}},
            {"Sm", {Cat::math_symbol}},
            {"Sc", {Cat::currency_symbol}},
            {"Sk", {Cat::modifier_symbol}},
            {"So", {Cat::other_symbol}},
            {"C", {Cat::control, Cat::format, Cat::private_use, Cat::unassigned}},
            {"Cc", {Cat::control}},
            {"Cf", {Cat::format}},
            {"Co", {Cat::private_use}},
            {"Cn", {Cat::unassigned}},
        };

        struct Block {
            const char* name;   // XML Schema's name: the Unicode name without spaces
            char32_t lo, hi;
        };

        // XML Schema 1.0 Part 2, F.1.1: the blocks of Unicode 3.1 by the
        // names the Recommendation lists (PrivateUse and Specials twice)
        const Block Blocks[] = {
            {"BasicLatin", 0x0000, 0x007F},
            {"Latin-1Supplement", 0x0080, 0x00FF},
            {"LatinExtended-A", 0x0100, 0x017F},
            {"LatinExtended-B", 0x0180, 0x024F},
            {"IPAExtensions", 0x0250, 0x02AF},
            {"SpacingModifierLetters", 0x02B0, 0x02FF},
            {"CombiningDiacriticalMarks", 0x0300, 0x036F},
            {"Greek", 0x0370, 0x03FF},
            {"Cyrillic", 0x0400, 0x04FF},
            {"Armenian", 0x0530, 0x058F},
            {"Hebrew", 0x0590, 0x05FF},
            {"Arabic", 0x0600, 0x06FF},
            {"Syriac", 0x0700, 0x074F},
            {"Thaana", 0x0780, 0x07BF},
            {"Devanagari", 0x0900, 0x097F},
            {"Bengali", 0x0980, 0x09FF},
            {"Gurmukhi", 0x0A00, 0x0A7F},
            {"Gujarati", 0x0A80, 0x0AFF},
            {"Oriya", 0x0B00, 0x0B7F},
            {"Tamil", 0x0B80, 0x0BFF},
            {"Telugu", 0x0C00, 0x0C7F},
            {"Kannada", 0x0C80, 0x0CFF},
            {"Malayalam", 0x0D00, 0x0D7F},
            {"Sinhala", 0x0D80, 0x0DFF},
            {"Thai", 0x0E00, 0x0E7F},
            {"Lao", 0x0E80, 0x0EFF},
            {"Tibetan", 0x0F00, 0x0FFF},
            {"Myanmar", 0x1000, 0x109F},
            {"Georgian", 0x10A0, 0x10FF},
            {"HangulJamo", 0x1100, 0x11FF},
            {"Ethiopic", 0x1200, 0x137F},
            {"Cherokee", 0x13A0, 0x13FF},
            {"UnifiedCanadianAboriginalSyllabics", 0x1400, 0x167F},
            {"Ogham", 0x1680, 0x169F},
            {"Runic", 0x16A0, 0x16FF},
            {"Khmer", 0x1780, 0x17FF},
            {"Mongolian", 0x1800, 0x18AF},
            {"LatinExtendedAdditional", 0x1E00, 0x1EFF},
            {"GreekExtended", 0x1F00, 0x1FFF},
            {"GeneralPunctuation", 0x2000, 0x206F},
            {"SuperscriptsandSubscripts", 0x2070, 0x209F},
            {"CurrencySymbols", 0x20A0, 0x20CF},
            {"CombiningMarksforSymbols", 0x20D0, 0x20FF},
            {"LetterlikeSymbols", 0x2100, 0x214F},
            {"NumberForms", 0x2150, 0x218F},
            {"Arrows", 0x2190, 0x21FF},
            {"MathematicalOperators", 0x2200, 0x22FF},
            {"MiscellaneousTechnical", 0x2300, 0x23FF},
            {"ControlPictures", 0x2400, 0x243F},
            {"OpticalCharacterRecognition", 0x2440, 0x245F},
            {"EnclosedAlphanumerics", 0x2460, 0x24FF},
            {"BoxDrawing", 0x2500, 0x257F},
            {"BlockElements", 0x2580, 0x259F},
            {"GeometricShapes", 0x25A0, 0x25FF},
            {"MiscellaneousSymbols", 0x2600, 0x26FF},
            {"Dingbats", 0x2700, 0x27BF},
            {"BraillePatterns", 0x2800, 0x28FF},
            {"CJKRadicalsSupplement", 0x2E80, 0x2EFF},
            {"KangxiRadicals", 0x2F00, 0x2FDF},
            {"IdeographicDescriptionCharacters", 0x2FF0, 0x2FFF},
            {"CJKSymbolsandPunctuation", 0x3000, 0x303F},
            {"Hiragana", 0x3040, 0x309F},
            {"Katakana", 0x30A0, 0x30FF},
            {"Bopomofo", 0x3100, 0x312F},
            {"HangulCompatibilityJamo", 0x3130, 0x318F},
            {"Kanbun", 0x3190, 0x319F},
            {"BopomofoExtended", 0x31A0, 0x31BF},
            {"EnclosedCJKLettersandMonths", 0x3200, 0x32FF},
            {"CJKCompatibility", 0x3300, 0x33FF},
            {"CJKUnifiedIdeographsExtensionA", 0x3400, 0x4DB5},
            {"CJKUnifiedIdeographs", 0x4E00, 0x9FFF},
            {"YiSyllables", 0xA000, 0xA48F},
            {"YiRadicals", 0xA490, 0xA4CF},
            {"HangulSyllables", 0xAC00, 0xD7A3},
            {"HighSurrogates", 0xD800, 0xDB7F},
            {"HighPrivateUseSurrogates", 0xDB80, 0xDBFF},
            {"LowSurrogates", 0xDC00, 0xDFFF},
            {"PrivateUse", 0xE000, 0xF8FF},
            {"CJKCompatibilityIdeographs", 0xF900, 0xFAFF},
            {"AlphabeticPresentationForms", 0xFB00, 0xFB4F},
            {"ArabicPresentationForms-A", 0xFB50, 0xFDFF},
            {"CombiningHalfMarks", 0xFE20, 0xFE2F},
            {"CJKCompatibilityForms", 0xFE30, 0xFE4F},
            {"SmallFormVariants", 0xFE50, 0xFE6F},
            {"ArabicPresentationForms-B", 0xFE70, 0xFEFE},
            {"Specials", 0xFEFF, 0xFEFF},
            {"HalfwidthandFullwidthForms", 0xFF00, 0xFFEF},
            {"Specials", 0xFFF0, 0xFFFD},
            {"OldItalic", 0x10300, 0x1032F},
            {"Gothic", 0x10330, 0x1034F},
            {"Deseret", 0x10400, 0x1044F},
            {"ByzantineMusicalSymbols", 0x1D000, 0x1D0FF},
            {"MusicalSymbols", 0x1D100, 0x1D1FF},
            {"MathematicalAlphanumericSymbols", 0x1D400, 0x1D7FF},
            {"CJKUnifiedIdeographsExtensionB", 0x20000, 0x2A6D6},
            {"CJKCompatibilityIdeographsSupplement", 0x2F800, 0x2FA1F},
            {"Tags", 0xE0000, 0xE007F},
            {"PrivateUse", 0xF0000, 0xFFFFD},
            {"PrivateUse", 0x100000, 0x10FFFD},
        };

        XsdCharSet make_name_start() {
            // XML 1.0 (fifth edition) 2.3, NameStartChar
            XsdCharSet s;
            s.add(':', ':');
            s.add('A', 'Z');
            s.add('_', '_');
            s.add('a', 'z');
            s.add(0xC0, 0xD6);
            s.add(0xD8, 0xF6);
            s.add(0xF8, 0x2FF);
            s.add(0x370, 0x37D);
            s.add(0x37F, 0x1FFF);
            s.add(0x200C, 0x200D);
            s.add(0x2070, 0x218F);
            s.add(0x2C00, 0x2FEF);
            s.add(0x3001, 0xD7FF);
            s.add(0xF900, 0xFDCF);
            s.add(0xFDF0, 0xFFFD);
            s.add(0x10000, 0xEFFFF);
            return s;
        }

        XsdCharSet make_name() {
            XsdCharSet s = make_name_start();
            s.add('-', '-');
            s.add('.', '.');
            s.add('0', '9');
            s.add(0xB7, 0xB7);
            s.add(0x300, 0x36F);
            s.add(0x203F, 0x2040);
            return s;
        }

        XsdCharSet categories_of(std::initializer_list<Cat> cats) {
            XsdCharSet s;
            for (Cat c : cats) {
                s.add(categories().sets[size_t(c)]);
            }
            return s;
        }

        // A code point of the pattern: its length in bytes, 0 for bytes that are no UTF-8
        size_t decode(std::string_view s, size_t i, char32_t& cp) noexcept {
            uint8_t b = uint8_t(s[i]);
            if (b < 0x80) {
                cp = b;
                return 1;
            }
            size_t n = b >= 0xF0 ? 4 : b >= 0xE0 ? 3 : b >= 0xC0 ? 2 : 0;
            if (!n || b >= 0xF8 || i + n > s.size()) {
                return 0;
            }
            char32_t v = b & (0x7F >> n);
            for (size_t k = 1; k < n; ++k) {
                uint8_t c = uint8_t(s[i + k]);
                if ((c & 0xC0) != 0x80) {
                    return 0;
                }
                v = (v << 6) | (c & 0x3F);
            }
            static const char32_t Least[] = {0, 0, 0x80, 0x800, 0x10000};
            if (v < Least[n] || v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) {
                return 0;
            }
            cp = v;
            return n;
        }

        void put_cp(std::string& out, char32_t c) {
            char buf[16];
            std::snprintf(buf, sizeof buf, "\\x{%X}", unsigned(c));
            out += buf;
        }

        // A set as a class of txt::regex: its ranges, the surrogates left
        // out (no text of UTF-8 holds one); an empty set as a class of none
        void put_set(std::string& out, const XsdCharSet& s, uint64_t& work) {
            XsdCharSet sur;
            sur.add(0xD800, 0xDFFF);
            XsdCharSet t = s.minus(sur);
            work += 2 * s.ranges().size() + 1;   // minus(): a complement and a pass
            if (t.empty()) {
                out += "[^\\x{0}-\\x{10FFFF}]";
                return;
            }
            if (t.ranges().size() == 1 && t.ranges()[0].first == t.ranges()[0].second) {
                put_cp(out, t.ranges()[0].first);
                return;
            }
            out += '[';
            for (auto& [lo, hi] : t.ranges()) {
                put_cp(out, lo);
                if (hi != lo) {
                    out += '-';
                    put_cp(out, hi);
                }
            }
            out += ']';
        }


        class Translator {
        public:
            Translator(std::string_view p, std::string& out, std::string& error, uint32_t max_count, size_t max_output)
            : _p(p), _out(out), _error(error), _max_count(max_count), _max_output(max_output) {
            }

            uint64_t work() const noexcept {
                return _work;
            }

            bool run() {
                _out.clear();
                int depth = 0;
                bool atom = false;          // an atom just ended: a quantifier may follow
                bool quantified = false;    // a quantifier just ended: no second one
                while (_i < _p.size()) {
                    if (_out.size() > _max_output) {
                        return fail("a pattern whose classes spell out past " + std::to_string(_max_output) + " bytes");
                    }
                    char c = _p[_i];
                    switch (c) {
                        case '(':
                            ++_i;
                            ++depth;
                            _out += "(?:";
                            atom = quantified = false;
                            break;
                        case ')':
                            if (depth == 0) {
                                return fail("a ')' with no '(' before it");
                            }
                            ++_i;
                            --depth;
                            _out += ')';
                            atom = true;
                            quantified = false;
                            break;
                        case '|':
                            ++_i;
                            _out += '|';
                            atom = quantified = false;
                            break;
                        case '?':
                        case '*':
                        case '+':
                        case '{': {
                            if (!atom || quantified) {
                                return fail(std::string("a quantifier '") + c + "' with no atom before it");
                            }
                            if (!quantifier()) {
                                return false;
                            }
                            atom = false;
                            quantified = true;
                            break;
                        }
                        case '}':
                            return fail("a '}' outside a quantifier (written \\} for the character)");
                        case ']':
                            return fail("a ']' outside a class (written \\] for the character)");
                        case '[': {
                            XsdCharSet s;
                            if (!char_class(s)) {
                                return false;
                            }
                            put_set(_out, s, _work);
                            atom = true;
                            quantified = false;
                            break;
                        }
                        case '.': {
                            ++_i;
                            XsdCharSet s;
                            s.add('\n', '\n');
                            s.add('\r', '\r');
                            put_set(_out, s.complement(), _work);
                            atom = true;
                            quantified = false;
                            break;
                        }
                        case '\\': {
                            XsdCharSet s;
                            char32_t cp;
                            int k = escape(s, cp);
                            if (k < 0) {
                                return false;
                            }
                            if (k == 0) {
                                put_cp(_out, cp);
                            } else {
                                put_set(_out, s, _work);
                            }
                            atom = true;
                            quantified = false;
                            break;
                        }
                        default: {
                            char32_t cp;
                            size_t n = decode(_p, _i, cp);
                            if (!n) {
                                return fail("bytes that are no UTF-8");
                            }
                            _i += n;
                            put_cp(_out, cp);
                            atom = true;
                            quantified = false;
                            break;
                        }
                    }
                }
                if (depth) {
                    return fail("a '(' with no ')'");
                }
                return true;
            }

        private:
            bool fail(std::string why) {
                _error = std::move(why);
                return false;
            }

            bool number(uint32_t& v) {
                size_t start = _i;
                uint64_t n = 0;
                while (_i < _p.size() && _p[_i] >= '0' && _p[_i] <= '9') {
                    n = n * 10 + uint64_t(_p[_i] - '0');
                    if (n > _max_count) {
                        return fail("a count past " + std::to_string(_max_count));
                    }
                    ++_i;
                }
                if (_i == start) {
                    return fail("a quantifier without its count");
                }
                v = uint32_t(n);
                return true;
            }

            bool quantifier() {
                char c = _p[_i];
                if (c != '{') {
                    ++_i;
                    _out += c;
                    return true;
                }
                ++_i;
                uint32_t lo, hi = 0;
                if (!number(lo)) {
                    return false;
                }
                bool open = false, range = false;
                if (_i < _p.size() && _p[_i] == ',') {
                    ++_i;
                    range = true;
                    if (_i < _p.size() && _p[_i] == '}') {
                        open = true;
                    } else if (!number(hi)) {
                        return false;
                    }
                }
                if (_i >= _p.size() || _p[_i] != '}') {
                    return fail("a quantifier without its '}'");
                }
                ++_i;
                if (range && !open && hi < lo) {
                    return fail("a quantifier {" + std::to_string(lo) + "," + std::to_string(hi) + "} whose bounds are reversed");
                }
                _out += '{' + std::to_string(lo);
                if (range) {
                    _out += ',';
                    if (!open) {
                        _out += std::to_string(hi);
                    }
                }
                _out += '}';
                return true;
            }

            // A set an escape made: its ranges counted (twice: a complement
            // or a union of categories goes over them again); 1
            int made(const XsdCharSet& s) noexcept {
                _work += 2 * s.ranges().size() + 1;
                return 1;
            }

            // An escape at _i ('\'): 0 with the character in cp, 1 with a set in s, -1 failed
            int escape(XsdCharSet& s, char32_t& cp) {
                if (_i + 1 >= _p.size()) {
                    fail("a '\\' at the end");
                    return -1;
                }
                char c = _p[_i + 1];
                _i += 2;
                switch (c) {
                    case 'n': cp = '\n'; return 0;
                    case 'r': cp = '\r'; return 0;
                    case 't': cp = '\t'; return 0;
                    case '\\': case '|': case '.': case '?': case '*': case '+': case '(': case ')':
                    case '{': case '}': case '-': case '[': case ']': case '^':
                        cp = char32_t(uint8_t(c));
                        return 0;
                    case 's': case 'S':
                        s.add(' ', ' ');
                        s.add('\t', '\t');
                        s.add('\n', '\n');
                        s.add('\r', '\r');
                        if (c == 'S') s = s.complement();
                        return made(s);
                    case 'i': case 'I':
                        s = xsd_name_start_chars();
                        if (c == 'I') s = s.complement();
                        return made(s);
                    case 'c': case 'C':
                        s = xsd_name_chars();
                        if (c == 'C') s = s.complement();
                        return made(s);
                    case 'd': case 'D':
                        s = categories_of({Cat::decimal_number});
                        if (c == 'D') s = s.complement();
                        return made(s);
                    case 'w': case 'W': {
                        XsdCharSet pzc;
                        xsd_property("P", pzc);
                        XsdCharSet z, cc;
                        xsd_property("Z", z);
                        xsd_property("C", cc);
                        pzc.add(z);
                        pzc.add(cc);
                        s = c == 'w' ? pzc.complement() : pzc;
                        return made(s);
                    }
                    case 'p': case 'P': {
                        if (_i >= _p.size() || _p[_i] != '{') {
                            fail(std::string("a \\") + c + " without its {name}");
                            return -1;
                        }
                        size_t close = _p.find('}', _i);
                        if (close == std::string_view::npos) {
                            fail(std::string("a \\") + c + "{ without its '}'");
                            return -1;
                        }
                        std::string_view name = _p.substr(_i + 1, close - _i - 1);
                        _i = close + 1;
                        if (!xsd_property(name, s)) {
                            fail("no category or block of that name: \\" + std::string(1, c) + "{" + std::string(name.substr(0, 64)) + "}");
                            return -1;
                        }
                        if (c == 'P') s = s.complement();
                        return made(s);
                    }
                    default:
                        fail(std::string("an escape XML Schema has not: \\") + c);
                        return -1;
                }
            }

            // A character of a class at _i: 0 with cp, 1 with a set, -1 failed
            int class_item(XsdCharSet& s, char32_t& cp) {
                char c = _p[_i];
                if (c == '\\') {
                    return escape(s, cp);
                }
                if (c == '[') {
                    fail("a '[' inside a class (written \\[ for the character)");
                    return -1;
                }
                size_t n = decode(_p, _i, cp);
                if (!n) {
                    fail("bytes that are no UTF-8");
                    return -1;
                }
                _i += n;
                return 0;
            }

            // A class at _i ('['): its set. Its subtractions nest to the
            // right, each level a positive or negative group: read level by
            // level into a list, folded from the innermost out
            bool char_class(XsdCharSet& result) {
                struct Level {
                    std::vector<XsdCharSet::Range> items;   // made a set once, at the end: no sort an item
                    size_t merged = 0;                      // the items' count when last merged
                    bool negative = false;
                };
                std::vector<Level> levels;
                for (;;) {
                    // _i at '['
                    ++_i;
                    Level level;
                    if (_i < _p.size() && _p[_i] == '^') {
                        level.negative = true;
                        ++_i;
                    }
                    bool any = false, sub = false;
                    for (;;) {
                        if (_i >= _p.size()) {
                            return fail("a class without its ']'");
                        }
                        if (_p[_i] == ']') {
                            break;
                        }
                        if (_p[_i] == '-' && _i + 1 < _p.size() && _p[_i + 1] == '[') {
                            if (!any) {
                                return fail("a subtraction from an empty group");
                            }
                            ++_i;   // to the '[' of the class subtracted
                            sub = true;
                            break;
                        }
                        XsdCharSet s;
                        char32_t lo;
                        int k = class_item(s, lo);
                        if (k < 0) {
                            return false;
                        }
                        any = true;
                        if (k == 1) {
                            level.items.insert(level.items.end(), s.ranges().begin(), s.ranges().end());
                            if (level.items.size() > level.merged * 2 + 4096) {
                                _work += level.items.size();
                                // merged now and then: the list stays within twice what its set holds
                                XsdCharSet m = XsdCharSet::of(std::move(level.items));
                                level.items.assign(m.ranges().begin(), m.ranges().end());
                                level.merged = level.items.size();
                            }
                            continue;
                        }
                        // a range: '-' and an end that is neither ']' nor a subtraction's '['
                        if (_i + 1 < _p.size() && _p[_i] == '-' && _p[_i + 1] != ']' && _p[_i + 1] != '[') {
                            ++_i;
                            XsdCharSet end_set;
                            char32_t hi;
                            int e = class_item(end_set, hi);
                            if (e < 0) {
                                return false;
                            }
                            if (e == 1) {
                                return fail("a range whose end is a class escape");
                            }
                            if (hi < lo) {
                                return fail("a range whose end is before its start");
                            }
                            level.items.emplace_back(lo, hi);
                        } else {
                            level.items.emplace_back(lo, lo);
                        }
                    }
                    if (!any) {
                        return fail("an empty class");
                    }
                    levels.push_back(std::move(level));
                    if (!sub) {
                        ++_i;   // the ']'
                        break;
                    }
                }
                // each subtracted class closes with the ']' of the class around it
                for (size_t k = 1; k < levels.size(); ++k) {
                    if (_i >= _p.size() || _p[_i] != ']') {
                        return fail("a class without its ']' after a subtraction");
                    }
                    ++_i;
                }
                XsdCharSet acc;
                for (size_t k = levels.size(); k-- > 0;) {
                    _work += levels[k].items.size() + 1;
                    XsdCharSet set = XsdCharSet::of(std::move(levels[k].items));
                    XsdCharSet own = levels[k].negative ? set.complement() : set;
                    acc = k + 1 == levels.size() ? own : own.minus(acc);
                    _work += 2 * (own.ranges().size() + acc.ranges().size());
                }
                result = std::move(acc);
                return true;
            }

            std::string_view _p;
            std::string& _out;
            std::string& _error;
            uint32_t _max_count;
            size_t _max_output;
            size_t _i = 0;
            uint64_t _work = 0;   // the sets' ranges made (xsd_regex_translate's `work`)
        };
    }

    const XsdCharSet& xsd_name_start_chars() {
        static const XsdCharSet s = make_name_start();
        return s;
    }

    const XsdCharSet& xsd_name_chars() {
        static const XsdCharSet s = make_name();
        return s;
    }

    bool xsd_property(std::string_view name, XsdCharSet& out) {
        out = XsdCharSet();
        if (name.size() > 2 && name.substr(0, 2) == "Is") {
            std::string_view block = name.substr(2);
            bool found = false;
            for (const Block& b : Blocks) {
                if (block == b.name) {
                    out.add(b.lo, b.hi);
                    found = true;
                }
            }
            return found;
        }
        for (const CategoryName& c : CategoryNames) {
            if (name == c.name) {
                out = categories_of(c.members);
                return true;
            }
        }
        return false;
    }

    bool xsd_regex_translate(std::string_view pattern, std::string& out, std::string& error, uint32_t max_count, size_t max_output, uint64_t* work) {
        Translator t(pattern, out, error, max_count, max_output);
        bool ok = t.run();
        if (work) *work = t.work();
        return ok;
    }
}
