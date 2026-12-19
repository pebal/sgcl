//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/aliases.h>   // span
#include <sgcl/core/string.h>
#include <sgcl/txt/names/detail/lookup.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

// A language, and where and how it is written: the value every function of
// the module that depends on a language takes. It reads a BCP-47 tag or
// the name of a POSIX locale and keeps three of its parts — the language,
// the script and the region — and one key of the Unicode extension,
// -u-nu-latn, the one a formatter of numbers is asked for most. The rest
// of a tag (variants, other extensions, private use) is read past.
//
// The data that a locale selects lives in the headers of each group
// (numbers, dates, lists...); what this header carries is what the type
// itself answers: the likely subtags of every language CLDR knows, the
// parents CLDR names, the language matching, and each locale's own name.
namespace sgcl::inline v1::txt {
    class locale;

    namespace detail::cldr {
        struct LocaleAccess;
    }

    // Why a text is not a code of ISO 4217 (a currency), of ISO 3166 or
    // UN M.49 (a region) or of ISO 15924 (a script): the byte the reading
    // stopped on, and what was expected there
    class SGCL_TYPE_VISIBLE code_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        enum class kind : uint8_t {
            currency,   // three ASCII letters
            region,     // two ASCII letters or three digits
            script,     // four ASCII letters
        };

        SGCL_INLINE_HOT constexpr code_error(kind what, size_t offset) noexcept
        : _what(what)
        , _offset(offset) {
        }

        SGCL_INLINE_HOT constexpr size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT constexpr kind what() const noexcept {
            return _what;
        }

        SGCL_API string message() const;

        friend constexpr bool operator==(const code_error&, const code_error&) noexcept = default;

    private:
        kind _what;
        size_t _offset;
    };

    // The widths CLDR writes names and phrases in: "September", "Sep",
    // "S"; "a, b, and c", "a, b, & c", "a, b, c"; "in 3 days", "in 3
    // days", "in 3d". Shared by lists, relative time and the names of
    // months and days.
    enum class width : uint8_t {
        wide,
        abbreviated,
        narrow,
    };

    // The form of a name: the one it takes inside a phrase ("24 września",
    // the format form) or the one it takes standing alone, in a list or a
    // heading ("wrzesień"). Languages that inflect their names tell them
    // apart; for the others they are one.
    enum class name_context : uint8_t {
        format,
        standalone,
    };

    // A region: a code of ISO 3166 (two letters) or UN M.49 (three digits),
    // in two bytes, packed as a locale packs its region
    class region {
    public:
        constexpr region() noexcept = default;

        // A code the program itself writes; anything else throws
        // bad_expected_access<code_error> (parse's error)
        SGCL_API explicit region(string_view code);

        // A null pointer is no text: refused where it is written, which a
        // string_view would take in C++20 and read as undefined (DESIGN 962 Q2)
        region(std::nullptr_t) = delete;

        // Two ASCII letters in any case ("pl" is PL) or three digits ("419")
        SGCL_API static expected<region, code_error> parse(string_view code) noexcept;

        constexpr bool operator==(const region&) const noexcept = default;

    private:
        friend struct detail::cldr::LocaleAccess;

        // the reading itself, of text where it lies
        SGCL_API static expected<region, code_error> _parse(std::string_view s) noexcept;

    public:
        SGCL_INLINE_HOT constexpr explicit operator bool() const noexcept {
            return _code != 0;
        }

        // The code: "PL", "419"; empty for no region
        SGCL_API string code() const;

        // The region's name in the language of in: "Polen" in German, from
        // in's display names (sgcl/txt/names/<in>.h); the code where they
        // are not included
        SGCL_API string display_name(const locale& in) const;

    private:
        friend class locale;

        uint16_t _code = 0;
    };

    // A script: a code of ISO 15924, four letters, in four bytes, packed as
    // a locale packs its script. Not txt::script, which is the enumeration
    // of the script property of Unicode a code point has (properties.h)
    class script_code {
    public:
        constexpr script_code() noexcept = default;

        // A code the program itself writes; anything else throws
        // bad_expected_access<code_error> (parse's error)
        SGCL_API explicit script_code(string_view code);

        // A null pointer is no text: refused where it is written, which a
        // string_view would take in C++20 and read as undefined (DESIGN 962 Q2)
        script_code(std::nullptr_t) = delete;

        // Four ASCII letters in any case: "latn" is Latn
        SGCL_API static expected<script_code, code_error> parse(string_view code) noexcept;

        constexpr bool operator==(const script_code&) const noexcept = default;

    private:
        friend struct detail::cldr::LocaleAccess;

        // the reading itself, of text where it lies
        SGCL_API static expected<script_code, code_error> _parse(std::string_view s) noexcept;

    public:

        SGCL_INLINE_HOT constexpr explicit operator bool() const noexcept {
            return _code != 0;
        }

        // The code in title case: "Latn"; empty for no script
        SGCL_API string code() const;

        // The script's name in the language of in: "łacińskie" in Polish;
        // the code where in's display names are not included
        SGCL_API string display_name(const locale& in) const;

    private:
        friend class locale;

        uint32_t _code = 0;
    };

    class locale {
    public:
        constexpr locale() noexcept = default;

        SGCL_INLINE_HOT explicit locale(string_view tag) noexcept {
            _parse(tag);
        }

        // A null pointer is no text: refused where it is written, which a
        // string_view would take in C++20 and read as undefined (DESIGN 962 Q2)
        locale(std::nullptr_t) = delete;

        SGCL_INLINE_HOT static constexpr locale root() noexcept {
            return locale();
        }

        SGCL_INLINE_HOT static constexpr locale turkish() noexcept {
            return locale(_packed("tr"), 0);
        }

        SGCL_INLINE_HOT static constexpr locale azerbaijani() noexcept {
            return locale(_packed("az"), 0);
        }

        SGCL_INLINE_HOT static constexpr locale lithuanian() noexcept {
            return locale(_packed("lt"), 0);
        }

        // The user's locale as the environment names it: LC_ALL, else
        // LC_MESSAGES, else LANG; "C" and "POSIX" are the root locale
        SGCL_API static locale system() noexcept;

        constexpr bool operator==(const locale&) const noexcept = default;

        // Whether the language writes an i the Turkish way, which is the
        // one question the case mappings ask
        SGCL_INLINE_HOT constexpr bool dotted_i() const noexcept {
            return _letters() == _packed("tr") || _letters() == _packed("az");
        }

        SGCL_INLINE_HOT constexpr bool keeps_dot() const noexcept {
            return _letters() == _packed("lt");
        }

        // The language subtag in four bytes, which is what a table keyed
        // by language is looked up with — the collator's tailorings are
        // one such table
        SGCL_INLINE_HOT constexpr uint32_t subtag() const noexcept {
            return _letters();
        }

        // Whether the tag asked for Latin digits (-u-nu-latn)
        SGCL_INLINE_HOT constexpr bool latin_digits() const noexcept {
            return _rest & 1;
        }

        // The calendar the tag asked for (-u-ca-): "buddhist", "japanese",
        // "islamic-umalqura", one of the keywords of BCP 47's calendar key
        // (CLDR bcp47/calendar.xml); empty where it asks for none
        SGCL_INLINE_HOT constexpr std::string_view calendar_keyword() const noexcept {
            uint32_t k = _language >> 24;
            return k ? CalendarKeywords[k - 1] : std::string_view();
        }

        // The keywords of the calendar key, in the order _calendar numbers them
        static constexpr std::string_view CalendarKeywords[] = {
            "buddhist", "chinese", "coptic", "dangi", "ethioaa", "ethiopic", "gregory", "hebrew", "indian", "islamic",
            "islamic-civil", "islamic-rgsa", "islamic-tbla", "islamic-umalqura", "iso8601", "japanese", "persian", "roc",
        };

        string language() const {
            return _language_text();
        }

    private:
        SGCL_API string _language_text() const;

    public:
        SGCL_API string script() const;

        SGCL_API string region() const;

        // The tag in BCP-47's canonical case: "sr-Latn-RS", "und" for the
        // root locale
        SGCL_API string to_string() const;

        // The likely subtags added (TR35 §4.3): "sr" is sr-Cyrl-RS,
        // "zh-TW" zh-Hant-TW, "und-PL" pl-Latn-PL; a language CLDR does
        // not know stays as it is
        SGCL_API locale maximize() const noexcept;

        // The likely subtags taken away: zh-Hant-TW is zh-TW
        SGCL_API locale minimize() const noexcept;

        // The locale CLDR inherits from: es-MX is es-419, es-419 is es, es
        // is the root locale; -u-nu-latn is kept on the way, not on root
        SGCL_API locale parent() const noexcept;

        // The locale's name in its own language: "polski", "Deutsch",
        // "British English"; the language subtag for a language CLDR has
        // no data for, and an empty string for the root locale
        SGCL_API string autonym() const;

        // The locale's name in the language of in, from the display names
        // of in's header (sgcl/txt/names/<in>.h): "niemiecki (Szwajcaria)",
        // or CLDR's own name for the whole tag, "szwajcarski
        // wysokoniemiecki"; the tag where in's names are not included
        SGCL_API string display_name(const locale& in) const;

        // Whether the display names of this locale are included: its
        // header or the header of one of its parents
        SGCL_API bool has_names() const noexcept;

    private:
        friend struct detail::cldr::LocaleAccess;

        SGCL_INLINE_HOT explicit constexpr locale(uint32_t language, uint32_t rest) noexcept
        : _language(language)
        , _rest(rest) {
        }

        static constexpr uint32_t _packed(std::string_view letters) noexcept {
            uint32_t out = 0;
            for (char c : letters) {
                out = (out << 8) | uint32_t(uint8_t(c));
            }
            return out;
        }

        static constexpr char _lower(char c) noexcept {
            return c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }

        static constexpr bool _alpha(char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        }

        static constexpr bool _digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        static constexpr bool _all(std::string_view s, bool (*f)(char)) noexcept {
            for (char c : s) {
                if (!f(c)) {
                    return false;
                }
            }
            return true;
        }

        static constexpr bool _alnum(char c) noexcept {
            return _alpha(c) || _digit(c);
        }

        // The tag read. The language is two or three letters, anything
        // else the whole of it is the root locale (C, POSIX, an empty
        // tag); after it, an extended language subtag is read past, four
        // letters are a script, two letters or three digits a region, a
        // variant is read past, and the extensions are walked for
        // u-nu-latn. A POSIX name ends at the '.' of its codeset; its
        // '@latin' or '@cyrillic' is a script. Whatever is not one of
        // these ends the reading with what was read so far.
        constexpr void _parse(std::string_view tag) noexcept {
            _language = 0;
            _rest = 0;
            std::string_view modifier;
            if (size_t at = tag.find('@'); at != std::string_view::npos) {
                modifier = tag.substr(at + 1);
                tag = tag.substr(0, at);
            }
            if (size_t dot = tag.find('.'); dot != std::string_view::npos) {
                tag = tag.substr(0, dot);
            }
            size_t pos = 0;
            auto next = [&]() {
                size_t start = pos;
                while (pos < tag.size() && tag[pos] != '-' && tag[pos] != '_') {
                    ++pos;
                }
                std::string_view s = tag.substr(start, pos - start);
                if (pos < tag.size()) {
                    ++pos;
                }
                return s;
            };
            std::string_view first = next();
            if (first.size() < 2 || first.size() > 3 || !_all(first, _alpha)) {
                return;
            }
            char lang[3] = {};
            for (size_t i = 0; i < first.size(); ++i) {
                lang[i] = _lower(first[i]);
            }
            uint32_t language = _packed(std::string_view(lang, first.size()));
            uint32_t script = 0, region = 0;
            bool nu_latn = false;
            uint8_t calendar = 0;
            int state = 0;   // 0: extlang may come, 1: script, 2: region, 3: variants, 4: extensions
            while (pos < tag.size()) {
                std::string_view s = next();
                if (s.empty()) {
                    break;
                }
                if (state == 0 && s.size() == 3 && _all(s, _alpha)) {
                    continue;   // an extended language subtag: zh-yue
                }
                if (state <= 1 && s.size() == 4 && _all(s, _alpha)) {
                    script = _pack_script(s);
                    state = 2;
                    continue;
                }
                if (state <= 2 && ((s.size() == 2 && _all(s, _alpha)) || (s.size() == 3 && _all(s, _digit)))) {
                    region = _pack_region(s);
                    state = 3;
                    continue;
                }
                if (state <= 3 && ((s.size() >= 5 && s.size() <= 8) || (s.size() == 4 && _digit(s[0])))
                    && _all(s, _alnum)) {
                    state = 3;
                    continue;   // a variant
                }
                if (s.size() == 1 && _alnum(s[0])) {
                    char single = _lower(s[0]);
                    if (single == 'x') {
                        break;   // private use: the rest is not ours
                    }
                    // an extension: its subtags up to the next singleton
                    std::string_view key;
                    while (pos < tag.size()) {
                        size_t save = pos;
                        std::string_view e = next();
                        if (e.size() == 1) {
                            pos = save;
                            break;
                        }
                        if (single == 'u') {
                            if (e.size() == 2) {
                                key = e;
                            } else if (key.size() == 2 && _lower(key[0]) == 'n' && _lower(key[1]) == 'u') {
                                nu_latn = e.size() == 4 && _lower(e[0]) == 'l' && _lower(e[1]) == 'a'
                                       && _lower(e[2]) == 't' && _lower(e[3]) == 'n';
                            } else if (key.size() == 2 && _lower(key[0]) == 'c' && _lower(key[1]) == 'a') {
                                // a calendar's keyword: one subtag, or islamic and its second
                                std::string_view word = e;
                                size_t save2 = pos;
                                if (e.size() == 7 && _same(e, "islamic") && pos < tag.size()) {
                                    std::string_view second = next();
                                    if (_same(second, "civil") || _same(second, "rgsa") || _same(second, "tbla")
                                        || _same(second, "umalqura")) {
                                        word = tag.substr(size_t(e.data() - tag.data()), size_t(second.data() + second.size() - e.data()));
                                    } else {
                                        pos = save2;
                                    }
                                }
                                calendar = _calendar_of(word);
                                key = std::string_view();
                            }
                        }
                    }
                    state = 4;
                    continue;
                }
                break;
            }
            if (!script && modifier.size() >= 5) {
                if (_lower(modifier[0]) == 'l' && _lower(modifier[1]) == 'a' && _lower(modifier[2]) == 't'
                    && _lower(modifier[3]) == 'i' && _lower(modifier[4]) == 'n') {
                    script = _pack_script("Latn");
                } else if (modifier.size() >= 8 && _lower(modifier[0]) == 'c' && _lower(modifier[1]) == 'y'
                           && _lower(modifier[2]) == 'r') {
                    script = _pack_script("Cyrl");
                }
            }
            // the deprecated codes CLDR replaces (supplementalMetadata):
            // in, iw, ji, jw, mo, and the legacy sh and tl
            switch (language) {
                case _packed("in"): language = _packed("id"); break;
                case _packed("iw"): language = _packed("he"); break;
                case _packed("ji"): language = _packed("yi"); break;
                case _packed("jw"): language = _packed("jv"); break;
                case _packed("mo"): language = _packed("ro"); break;
                case _packed("tl"): language = _packed("fil"); break;
                case _packed("sh"):
                    language = _packed("sr");
                    if (!script) {
                        script = _pack_script("Latn");
                    }
                    break;
                case _packed("und"): language = 0; break;
                default: break;
            }
            _language = language;
            _rest = (script << 12) | (region << 1) | (nu_latn ? 1 : 0);
            _language |= uint32_t(calendar) << 24;   // the letters take three bytes; -u-ca- the fourth
        }

        // two texts the same but for the ASCII case
        static constexpr bool _same(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (_lower(a[i]) != _lower(b[i])) {
                    return false;
                }
            }
            return true;
        }

        // the number of a calendar's keyword (the separator - or _), 0 for none
        static constexpr uint8_t _calendar_of(std::string_view w) noexcept {
            for (size_t k = 0; k < std::size(CalendarKeywords); ++k) {
                std::string_view c = CalendarKeywords[k];
                bool same = c.size() == w.size();
                for (size_t i = 0; same && i < c.size(); ++i) {
                    char x = w[i] == '_' ? '-' : _lower(w[i]);
                    same = x == c[i];
                }
                if (same) {
                    return uint8_t(k + 1);
                }
            }
            return 0;
        }

        static constexpr uint32_t _pack_script(std::string_view s) noexcept {
            uint32_t v = 0;
            for (char c : s) {
                v = (v << 5) | uint32_t(_lower(c) - 'a' + 1);
            }
            return v;
        }

        static constexpr uint32_t _pack_region(std::string_view s) noexcept {
            if (_digit(s[0])) {
                return 729 + uint32_t((s[0] - '0') * 100 + (s[1] - '0') * 10 + (s[2] - '0'));
            }
            auto up = [](char c) { return c >= 'a' && c <= 'z' ? char(c - 32) : c; };
            return uint32_t(up(s[0]) - 'A' + 1) * 27 + uint32_t(up(s[1]) - 'A' + 1);
        }

        SGCL_API size_t _script_text(char* out) const noexcept;

        SGCL_API size_t _region_text(char* out) const noexcept;

        uint32_t _language = 0;   // the letters in the low three bytes, as subtag() gives them; -u-ca- in the fourth

        SGCL_INLINE_HOT constexpr uint32_t _letters() const noexcept {
            return _language & 0xFFFFFF;
        }
        uint32_t _rest = 0;       // script << 12 | region << 1 | nu-latn
    };

    namespace detail::cldr {
        // What the tables of the module are keyed by: the packing of a
        // locale, and the index of the locale whose data it reads
        struct LocaleAccess {
            SGCL_INLINE_HOT static constexpr uint64_t key(const locale& l) noexcept {
                return (uint64_t(l._letters()) << 32) | (l._rest & ~uint32_t(1));
            }

            // the readings of text where it lies (a fuzzer's buffer): what
            // locale's, region's and script_code's constructors and parse read
            SGCL_API static locale parse(std::string_view tag) noexcept;

            static expected<txt::region, code_error> parse_region(std::string_view s) noexcept {
                return txt::region::_parse(s);
            }

            static expected<script_code, code_error> parse_script(std::string_view s) noexcept {
                return script_code::_parse(s);
            }

            SGCL_INLINE_HOT static constexpr locale make(uint64_t key, bool latin = false) noexcept {
                return locale(uint32_t(key >> 32), (uint32_t(key) & ~uint32_t(1)) | (latin ? 1 : 0));
            }

            SGCL_INLINE_HOT static constexpr uint32_t language(uint64_t key) noexcept {
                return uint32_t(key >> 32);
            }

            SGCL_INLINE_HOT static constexpr uint32_t script(uint64_t key) noexcept {
                return uint32_t(key) >> 12;
            }

            SGCL_INLINE_HOT static constexpr uint32_t region(uint64_t key) noexcept {
                return (uint32_t(key) >> 1) & 0x7FF;
            }

            SGCL_INLINE_HOT static constexpr uint64_t compose(uint32_t language, uint32_t script,
                                                              uint32_t region) noexcept {
                return (uint64_t(language) << 32) | (script << 12) | (region << 1);
            }
        };

        // The index (cldr_locales.h) of the data a locale reads: the
        // script filled from the region where the language's script
        // depends on it, the default script dropped, then the locale with
        // its region, without it, root
        // The key of a locale as the data's locales are keyed: the script
        // filled from the region where the language's script depends on
        // it, the default script dropped; 0 for a language without data
        SGCL_API uint64_t normalized_key(const locale& l) noexcept;

        SGCL_API uint16_t locale_index(const locale& l) noexcept;

        SGCL_API uint32_t pack15(uint32_t language) noexcept;

        // The likely script and region of a language alone, 0 when CLDR
        // does not know it
        SGCL_API uint64_t likely_language(uint32_t language) noexcept;

        SGCL_API uint64_t likely_pair(uint64_t key) noexcept;

        // TR35 §4.3, Add Likely Subtags: the first of language_script_region,
        // language_region, language_script, language, und_script that CLDR
        // has, its fields filling the ones the locale lacks
        SGCL_API uint64_t maximize(uint64_t key) noexcept;

        SGCL_API uint64_t parent(uint64_t key) noexcept;
    }

    // TR35 §4.3, Remove Likely Subtags: the shortest of language,
    // language_region, language_script that maximizes to the same

    // The chain of parents ends at the root locale itself, the key of the
    // digits dropped there, so that a loop to root ends

    namespace detail::cldr {
        // The fields' distance of TR35 §4.4 (languageInfo.xml): the first
        // rule of the level whose fields match, both ways unless the rule
        // is one way
        SGCL_API bool in_variable(uint32_t region, uint32_t variable) noexcept;

        SGCL_API bool field_matches(int level, uint32_t pattern, uint32_t value) noexcept;

        SGCL_API int rule_distance(int level, const uint32_t (&d)[3], const uint32_t (&s)[3]) noexcept;

        SGCL_API int distance(uint64_t desired, uint64_t supported) noexcept;

        SGCL_API size_t best_match(const locale* desired, size_t nd, const locale* supported, size_t ns) noexcept;
    }

    // The supported locale closest to what the user wants (TR35 §4.4:
    // the distances of languageInfo.xml, each desired locale after the
    // first a little further), or the first supported one when none is
    // close enough — a different language or script; the root locale
    // when nothing is supported
    SGCL_API locale best_match(span<const locale> desired, span<const locale> supported) noexcept;

    // The same for the value of an Accept-Language header (RFC 9110
    // §12.5.4): the languages in the order of their weights, those of
    // weight 0 and "*" left out; at most 32 are read
    namespace detail::cldr {
        SGCL_API locale best_match_text(std::string_view text, span<const locale> supported) noexcept;
    }

    inline locale best_match(string_view accept_language, span<const locale> supported) noexcept {
        return detail::cldr::best_match_text(accept_language, supported);
    }

    // an Accept-Language header where it lies

    namespace detail::names {
        // The registered tables of a locale's chain: its own, by its key
        // normalized as the data's locales are, else its CLDR parents'; a
        // Debug build says once when none is registered
        SGCL_API Chain chain_of(const locale& in) noexcept;

        // a pattern of {0} and {1}: "{0} ({1})", "{0}, {1}"
        SGCL_API string joined(std::string_view pattern, std::string_view a, std::string_view b);

        // the first format of the chain that a table gives
        SGCL_API std::string_view chain_format(const Chain& c, uint32_t which, std::string_view otherwise) noexcept;
    }

    // The locale display name of TR35 §3.3 in its standard form, as ICU's
    // uloc_getDisplayName writes it: the language's name with the script's
    // and the region's in the locale pattern, "niemiecki (Szwajcaria)",
    // "serbski (łacińskie, Czarnogóra)"; codes for the parts without a name

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::code_error) == 16);
    static_assert(alignof(sgcl::txt::code_error) == 8);
    static_assert(sizeof(sgcl::txt::region) == 2);
    static_assert(alignof(sgcl::txt::region) == 2);
    static_assert(sizeof(sgcl::txt::script_code) == 4);
    static_assert(alignof(sgcl::txt::script_code) == 4);
    static_assert(sizeof(sgcl::txt::locale) == 8);
    static_assert(alignof(sgcl::txt::locale) == 4);
}
#endif
// ABI layout end
