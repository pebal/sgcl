//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

// The bidirectional classes of RFC 5893 are the ones UAX #9 gives, so the
// rule reads them out of that header rather than carrying a second copy;
// bidi.h brings normalize.h and properties.h with it
// the full case folding, which is half of the mapping: UTS #46 maps
// what NFKC_Casefold maps, and identifier.h works that out rather than
// tabling it
#include <sgcl/txt/detail/idna_tables.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/tables.h>
#include <sgcl/txt/normalize.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// The name of a host, written in somebody's own script and written the
// way the DNS carries it.
//
// This is text work and not network work, which is why it lives here: what
// "bücher.de" is called in the DNS follows from case, from normalization
// and from the bidirectional classes, and all three are in this module
// already. A socket never sees any of it — it is given the ASCII the name
// turns into, and hands back the ASCII a lookup answered.
//
// Two things, the second built on the first:
//
//   punycode   one label between Unicode and ASCII (RFC 3492)
//   idna       a whole domain name, both ways (UTS #46, RFC 5890-5894)
//
// The other half of the text of a URL — the bytes of a path, escaped as
// %XX — is percent.h, which shares nothing with this: a different
// specification, no tables, and nobody looking for it would open a file
// called idna.
//
// Here, unlike anywhere else in the module, an operation can really fail.
// A name may hold a character no domain name may hold, a label may be
// longer than the 63 bytes the DNS allows, a punycode label may be
// nonsense. None of that is a text to be repaired the way an invalid byte
// becomes U+FFFD: a name that is wrong must not be looked up, so the
// answer is an expected and the caller cannot walk past it.
namespace sgcl::inline v1::txt {
    namespace detail {
        //----------------------------------------------------------------
        // punycode (RFC 3492)
        //----------------------------------------------------------------
        // The parameters the RFC fixes for the "punycode" profile. They
        // are not a choice: a decoder that used others would read a
        // different string out of the same label.
        inline constexpr uint32_t PunyBase = 36;
        inline constexpr uint32_t PunyTMin = 1;
        inline constexpr uint32_t PunyTMax = 26;
        inline constexpr uint32_t PunySkew = 38;
        inline constexpr uint32_t PunyDamp = 700;
        inline constexpr uint32_t PunyInitialBias = 72;
        inline constexpr char32_t PunyInitialN = 128;

        // Every counter of the algorithm is a 32 bit unsigned in the RFC,
        // and the RFC says in as many words that an implementation must
        // detect the overflow rather than let it wrap (section 6.4). A
        // wrap is not a wrong answer that a test would notice, it is a
        // decoder that writes a code point somebody else chose: this is
        // where the security advisories against punycode implementations
        // have been. So the arithmetic is done 64 bits wide, which cannot
        // itself overflow at these magnitudes, and every step is compared
        // against the 32 bit bound before it is taken.
        inline constexpr uint64_t PunyMaxInt = 0xFFFFFFFF;

        constexpr uint32_t puny_adapt(uint64_t delta, uint32_t points, bool first) noexcept {
            delta = first ? delta / PunyDamp : delta / 2;
            delta += delta / points;
            uint32_t k = 0;
            while (delta > ((PunyBase - PunyTMin) * PunyTMax) / 2) {
                delta /= PunyBase - PunyTMin;
                k += PunyBase;
            }
            return k + uint32_t(((PunyBase - PunyTMin + 1) * delta) / (delta + PunySkew));
        }

        SGCL_INLINE_HOT constexpr uint32_t puny_threshold(uint32_t k, uint32_t bias) noexcept {
            return k <= bias ? PunyTMin : (k >= bias + PunyTMax ? PunyTMax : k - bias);
        }

        // The digits are the letters and then the numbers, and a decoder
        // takes either case: a label may have passed through something
        // that upper cased it
        SGCL_INLINE_HOT constexpr int puny_digit(char c) noexcept {
            if (c >= 'a' && c <= 'z') {
                return c - 'a';
            }
            if (c >= 'A' && c <= 'Z') {
                return c - 'A';
            }
            if (c >= '0' && c <= '9') {
                return c - '0' + 26;
            }
            return -1;
        }

        SGCL_INLINE_HOT constexpr char puny_char(uint32_t d) noexcept {
            return char(d < 26 ? 'a' + d : '0' + (d - 26));
        }

        // The most code points a label above ASCII may have to be encoded,
        // a ceiling no name in use comes near. A label of more than 59 is
        // refused all the same where the lengths are checked ("xn--" and
        // at least a byte a code point past it are more than 63 bytes), but
        // after it is encoded, O(L log L): UTS #46 (IdnaTestV2) writes the
        // refused label encoded in the text, and one refused before it was
        // left standing mapped, ZWJ and ZWNJ in it.
        inline constexpr size_t PunyMostEncoded = 1024;

        // The digits of one delta, and the bias after it (section 6.3)
        SGCL_API void puny_emit(uint64_t delta, uint32_t& bias, size_t h, size_t basic, std::string& out) noexcept;

        // The labels past which the encoder counts with a Fenwick tree
        inline constexpr size_t PunyLongLabel = 64;

        // Section 6.3 over a long label, in O(L log L): the RFC's loop makes
        // a pass over the label for every distinct code point in it, which
        // over 90 000 distinct ones was 8·10⁹ steps (the audit of
        // 2026-10-09, txt-unicode 9). The same deltas, counted otherwise:
        // the code points are taken in the order of their values and,
        // among equal ones, of their places, and what the RFC's pass adds
        // for each place it walks over (one for every smaller code point
        // standing before) is a prefix sum of a Fenwick tree over the
        // places of the code points already taken.
        SGCL_API bool puny_encode_long(const CodePoints& in, size_t basic, std::string& out) noexcept;

        // Section 6.3. The basic code points come out as they are, then
        // the rest as deltas over an integer that only ever grows.
        SGCL_API bool puny_encode(const CodePoints& in, std::string& out) noexcept;

        // Section 6.2, and the one that is given somebody else's bytes.
        // Every addition and every multiplication is bounded before it is
        // made, and the code point that comes out is checked to be one:
        // the RFC's own decoder lets n run to 2^32 and leaves it to the
        // caller to notice.
        SGCL_API bool puny_decode(std::string_view text, CodePoints& out) noexcept;
    }

    // One label, between the two ways of writing it. Neither takes or
    // gives the "xn--" prefix: that belongs to IDNA, which is what knows
    // whether a label has one, and punycode itself is only the encoding.
    //
    // Nothing comes back when the label cannot be written that way at
    // all: for encode, a delta past the 2^32 the RFC gives it, which a
    // label of some thousands of characters with a supplementary code
    // point in it reaches; for decode, a digit that is not one, a number
    // that stops in the middle, a counter run past its bound, or a code
    // point that no text can hold.
    namespace punycode {
        SGCL_API optional<string> encode(string_view label);

        SGCL_INLINE_HOT optional<string> decode(string_view label) {
            detail::Lent<detail::CodePoints> points;
            if (!detail::puny_decode(label, *points)) {
                return nullopt;
            }
            return detail::encoded(*points);
        }
    }

    //--------------------------------------------------------------------
    // IDNA (UTS #46, RFC 5890-5894)
    //--------------------------------------------------------------------
    namespace idna {
        // Which rule the name broke. One name can break several at once
        // and this is the first of them; the numbers in the comments are
        // the steps of UTS #46 and the codes IdnaTestV2.txt writes, so
        // that a failure can be read against the standard.
        enum class error : uint8_t {
            none,
            disallowed,           // V7: a code point no domain name may hold
            not_normalized,       // V1: a decoded label that is not NFC
            hyphen,               // V2, V3: "--" in the third and fourth place, or a hyphen at an end
            label_prefix,         // V4: "xn--" where the hyphens are not being checked
            label_separator,      // V5: a full stop inside a label
            leading_combining,    // V6: a label beginning with a mark
            joiner,               // C1, C2: a zero width joiner where the script does not call for one
            bidi,                 // B1-B6: RFC 5893, in a name that runs right to left
            std3,                 // U1: an ASCII character that is not a letter, a digit or a hyphen
            punycode,             // P4, A3: an "xn--" label that is not punycode
            empty_label,          // X4_2, A4_2: a label with nothing in it
            label_too_long,       // A4_2: more than 63 bytes
            name_too_long,        // A4_1: more than 253 bytes
        };

        // A line for a log or a message. Not a sentence: the caller
        // writes the sentence, this says which rule it was
        constexpr const char* message_of(error e) noexcept {
            switch (e) {
                case error::none: return "no error";
                case error::disallowed: return "a code point that is not allowed in a domain name";
                case error::not_normalized: return "a label that is not in normalization form C";
                case error::hyphen: return "a hyphen in the third and fourth place, or at an end";
                case error::label_prefix: return "a label beginning with xn--";
                case error::label_separator: return "a full stop inside a label";
                case error::leading_combining: return "a label beginning with a combining mark";
                case error::joiner: return "a zero width joiner the context does not allow";
                case error::bidi: return "a label that breaks the bidirectional rule of RFC 5893";
                case error::std3: return "an ASCII character outside letters, digits and the hyphen";
                case error::punycode: return "an xn-- label that is not punycode";
                case error::empty_label: return "a label with nothing in it";
                case error::label_too_long: return "a label longer than 63 bytes";
                case error::name_too_long: return "a name longer than 253 bytes";
            }
            return "";
        }

        // The flags of UTS #46. They are a value and not a set of tags,
        // because a program does not choose them where it is compiled: a
        // URL parser is told what profile to follow, and the same call
        // site serves a strict lookup and a lenient one.
        //
        // The defaults are the strict reading — everything checked, the
        // name held to what the DNS will carry. A browser's URL parser
        // wants whatwg() instead, which is a looser profile on purpose:
        // the WHATWG URL Standard leaves the hyphens and the lengths
        // alone so that names already in the wild keep working.
        struct options {
            // Transitional processing, which UTS #46 deprecates. It maps
            // the four deviation characters instead of leaving them:
            // "faß.de" becomes "fass.de" rather than "xn--fa-hia.de",
            // and a Greek final sigma becomes an ordinary one. That was
            // meant to carry IDNA2003 over, it silently sends two
            // different names to the same host, and nothing new should
            // ask for it.
            bool transitional = false;
            // Only the letters, the digits and the hyphen are let
            // through in ASCII (RFC 1123). Off by default, as the
            // browsers have it: an underscore in a host name is common
            // enough that refusing it surprises people
            bool use_std3_ascii_rules = false;
            bool check_hyphens = true;
            bool check_bidi = true;
            bool check_joiners = true;
            // An empty label is refused (but a last one after another:
            // "example.com."), by to_ascii and to_unicode both; to_ascii
            // also holds each label to 1..63 bytes and the name to 253
            bool verify_dns_length = true;
            // A label that says "xn--" and is not punycode is left as it
            // stands rather than refused. Off by default and only there
            // for a parser that must not lose a name it cannot read
            bool ignore_invalid_punycode = false;

            SGCL_INLINE_HOT static constexpr options standard() noexcept {
                return options{};
            }

            // What the WHATWG URL Standard asks for: the deviations kept,
            // the hyphens and the lengths not checked, the bidirectional
            // and joiner rules still checked
            SGCL_INLINE_HOT static constexpr options whatwg() noexcept {
                options o;
                o.check_hyphens = false;
                o.verify_dns_length = false;
                return o;
            }
        };

        // What was wrong, and where. A name is refused for something one
        // of its labels did, and saying only that the name is wrong is
        // not enough for the caller that has to show it: a browser
        // underlines the label, it does not grey out the address bar. So
        // the label is named — which one it is, counting from zero, and
        // the bytes it took up in the text that was handed in, which are
        // not the bytes of the converted text and are what a caller can
        // point at.
        //
        // The range is of the label as it arrived, so it covers what was
        // mapped away and what was ignored: "a­b.com" is one label
        // of five bytes even though the soft hyphen leaves no trace in
        // the answer.
        struct SGCL_TYPE_VISIBLE failure {
            using families = sgcl::families<sgcl::family::error>;
            // The name as a whole, not any one label: only the length of
            // the whole name is wrong in this way
            static constexpr size_t whole_name = size_t(-1);

            error rule = error::none;   // which rule the name broke (none: it broke none)
            size_t label = 0;           // which label, counting from zero
            size_t at = 0;              // where that label begins in the text given
            size_t size = 0;            // and how many bytes of it there were

            // Which rule it broke, in words (message_of(rule))
            SGCL_INLINE_HOT string message() const noexcept {
                return string(message_of(rule));
            }
        };

        // What came out and what was wrong with it. UTS #46 converts as
        // far as it can even when it fails, and that text is worth
        // having: a browser shows the user the name it would not look up,
        // with the label that failure names marked. A caller that only
        // wants the name uses to_ascii and to_unicode below, which hand
        // back nothing at all when something was wrong.
        struct outcome {
            string text;
            failure reason;

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return reason.rule == error::none;
            }
        };
    }

    namespace detail {
        SGCL_INLINE_HOT constexpr IdnaStatus idna_status_of(char32_t c) noexcept {
            return IdnaStatus(value_of(c, idna_tables::IdnaStatus));
        }

        SGCL_INLINE_HOT constexpr Joining idna_joining_of(char32_t c) noexcept {
            return Joining(value_of(c, idna_tables::JoiningType));
        }

        // What a mapped code point becomes, and no table for it.
        //
        // The mapping of UTS #46 is NFKC_Casefold with three exceptions
        // and nothing else: of the 6350 code points the standard's table
        // maps, 6347 are exactly what NFKC_Casefold gives, which the
        // generator asserts against IdnaMappingTable.txt before it writes
        // anything. identifier.h had already found that NFKC_Casefold
        // needs no table either — it is the compatibility decomposition
        // folded and put back together, out of the tables normalization
        // and the case mappings carry anyway — so the 58.6 KB this
        // header used to spend saying the same thing a second time is
        // gone, and the three exceptions are a switch.
        //
        // The three are not arbitrary. The capital sharp s folds to "ss"
        // for everybody else, and UTS #46 sends it to the small sharp s
        // instead, so that it lands on a deviation character and
        // nontransitional processing can leave it there. And the two
        // ideographic full stops are label separators here and ordinary
        // characters everywhere else, so UTS #46 folds them to the ASCII
        // stop where NFKC_Casefold does not.
        //
        // Two more come in below them, and they are not a difference
        // from NFKC_Casefold but from the way this header computes it:
        // the zero width joiners map to nothing, which NFKC_Casefold also
        // says, by dropping the default ignorable code points. Nothing
        // here drops those — no other mapped code point is one, which the
        // generator asserts — so the two are written out. They are only
        // ever reached under transitional processing, the joiners being
        // deviation characters.
        //
        // What comes out is composed, one code point's worth at a time,
        // because that is what the property value is: NFC of the folded
        // decomposition of that one code point. Leaving it decomposed
        // would give the same name in the end — the step after this one
        // normalizes the whole thing — but it would give it the long
        // way: "BÜCHER.DE" would arrive as a U and a diaeresis and the
        // quick check would have to say no, where composed here it stays
        // a name that is already in form C. Measured: 1028 ns against
        // 673 for a name of capitals with accents in it.
        //
        // What is not done is taking the run apart as a whole. Each code
        // point is decomposed and folded on its own, because U+0345 has
        // a combining class of 240 and folds to an iota that has none,
        // and decomposing a run first would sort it past what follows it
        // — which is what cost identifier.h 311 differences before it
        // was found.
        SGCL_API void idna_mapped(CodePoints& out, CodePoints& taken,
                                CodePoints& folded, char32_t c) noexcept;

        // Step 1 of section 4, and it answers whether everything that came
        // out is ASCII: an ASCII text is in every normalization form, so
        // the step after this one can be skipped for the names that most
        // of the world's traffic is addressed to.
        //
        // It can also write down where every separator stood in the text
        // it was given — the byte it began at and how wide it was — which
        // is what lets a failure name the label at fault in the caller's
        // own bytes. Nobody asks for that on the way through: it is asked
        // for afterwards, by mapping the name a second time, and only
        // when the name has already failed. Writing the positions down on
        // every pass cost 150 ns on every name that was fine — two heap
        // arrays for an answer almost nobody wants — where a second pass
        // costs nothing at all on the road that matters and one more walk
        // on the road where nothing is waiting.
        //
        // Only the separators, not an origin per code point: the count
        // and the order of them survive everything that comes after, so
        // the k-th stop here is the k-th stop in the converted name.
        // Normalization cannot make one, lose one or move one — a full
        // stop is a starter, a mark never crosses one, and nothing
        // composes with it.
        SGCL_API bool idna_map(std::string_view text, bool transitional, CodePoints& out,
                             std::vector<pair<size_t, size_t>>* stops = nullptr) noexcept;

        // Normalization form C over code points rather than over a text:
        // the name is taken apart into them once and put together once,
        // and normalize.h's own steps do the work
        // Whether a run of code points is in form C already, by the
        // quick check properties alone — the same question normalize.h
        // asks of a text, over code points that have been mapped. It is
        // "maybe" that costs: a name of letters with accents already on
        // them answers yes and the work below is not done at all
        SGCL_API bool idna_quick_nfc(const CodePoints& in) noexcept;

        SGCL_API void idna_nfc(const CodePoints& in, CodePoints& out) noexcept;

        SGCL_API bool idna_is_nfc(const char32_t* p, size_t n) noexcept;

        // Appendix A.1 and A.2 of RFC 5892, the rules that say when a
        // zero width joiner is there to shape a script and when it is
        // there to make two names look alike. A.2 is the short one: a
        // joiner is allowed only after a virama. A.1 also allows a non
        // joiner between two letters that would otherwise join, which is
        // what Persian needs to write a word with a visible break in it.
        //
        // A.1 and A.2 are the whole of CONTEXTJ, and CONTEXTJ is the
        // whole of what is here. CONTEXTO — appendices A.3 to A.9, the
        // rules for the middle dot between two l's in Catalan, the Greek
        // keraia, the Hebrew geresh and gershayim, the katakana middle
        // dot and the two families of Arabic-Indic digits — is not
        // implemented, and that is a decision and not an oversight.
        //
        // Where it stops being the right one: those rules exist to stop
        // a name being *registered*, and this library is the other end.
        // A client looks a name up, and the registry it is looking it up
        // in is what applied them — IdnaTestV2.txt says as much, calling
        // the CONTEXTO tests optional for client software and carrying
        // none of them, and a client that enforced them would refuse
        // names that are registered and resolve today. The day something
        // here decides whether a name may be taken rather than whether
        // one may be resolved, they are needed, and they want the Script
        // property (which properties.h has) and a table for the digits;
        // it is an afternoon's work, not a design question.
        SGCL_API bool idna_joiners_ok(const char32_t* p, size_t n) noexcept;

        // The six conditions of RFC 5893 section 2, over a label of a
        // name that has something right to left in it anywhere. They are
        // there so that a name reads the same way whichever end of it a
        // reader starts from — a label that mixes the two directions can
        // be drawn in an order that is not the order it is stored in, and
        // two different names would then look like one.
        SGCL_API bool idna_bidi_ok(const char32_t* p, size_t n) noexcept;

        // Section 4.1, everything but the bidirectional rule, which needs
        // to know about the whole name and is asked after every label has
        // been converted. `nfc` says whether the form has to be checked:
        // a label taken out of the name is in it already, the name having
        // been normalized whole, and only one that came out of punycode
        // has not been.
        SGCL_API idna::error idna_validate(const char32_t* p, size_t n, bool check_nfc,
                                         bool transitional, const idna::options& o) noexcept;

        // The whole name, mapped, normalized, broken into labels and
        // every label converted out of punycode: the four steps of
        // section 4. The labels are kept as one run of code points with
        // the stops still between them, and the indices of where each one
        // begins beside it — a vector of vectors would be a container of
        // containers, which is a page of its own per label.
        struct IdnaName {
            CodePoints points;
            ScratchVector<size_t> starts;          // one past the stop that begins the label
            ScratchVector<size_t> ends;
            idna::failure reason;

            SGCL_INLINE_HOT size_t count() const noexcept {
                return starts.size();
            }

            // The first rule broken wins, and it takes the label with
            // it; where that label stood in the caller's own bytes is
            // filled in afterwards, by idna_locate, and only if there
            // was a failure at all
            SGCL_API void fail(idna::error e, size_t label) noexcept;

            SGCL_API void fail_name(idna::error e, size_t bytes) noexcept;
        };

        // A name lent by the thread (detail/lent.h) goes back empty
        template<class F>
        SGCL_INLINE_HOT void lent_each(IdnaName& name, F& f) noexcept {
            f(name.points);
            f(name.starts);
            f(name.ends);
            name.reason = {};
        }

        // Most of the names a program is ever given are already what the
        // DNS carries: lower case letters, digits, hyphens and stops.
        // There is nothing in such a name to map, nothing to normalize,
        // no label to decode, no mark to trip over, no character the
        // bidirectional rule would look at twice and none the joiner
        // rule would — so it is checked over its bytes and comes back as
        // the object it went in as, a string being shared and immutable.
        // Nothing is allocated at all, where the road below allocates six
        // times: "www0.example0.com" cost 370 ns and costs 60.
        //
        // An "xn--" label is not plain, however plain its bytes: it has
        // to be decoded before anything can be said about it.
        SGCL_API bool idna_plain(std::string_view v) noexcept;

        // The criteria that can still bite such a name: the hyphens, an
        // empty label, and the lengths the DNS imposes. They are asked in
        // the order the long road asks them, so that a name wrong in two
        // ways names the same rule either way it was checked.
        SGCL_API idna::failure idna_plain_check(std::string_view v, const idna::options& o,
                                              bool dns_length) noexcept;

        // Where the label a failure names stood in the text that was
        // handed in. The mapping is run again to find out, which is a
        // second walk over the name — and it is run only after the name
        // has already failed, where nothing is waiting on the answer and
        // the caller is about to draw a red line under something.
        //
        // Doing it this way rather than on the way through is what keeps
        // the measured cost of the whole business at nothing: writing the
        // positions down for every name took to_ascii of a German name
        // from 527 ns to 677 and reading an encoded one back from 498 to
        // 677, all of it two heap arrays and their growth, for an answer
        // that is wanted once in however many thousand names.
        SGCL_API void idna_locate(idna::failure& f, std::string_view text, bool transitional) noexcept;

        // Into `name`, which comes empty: a name lent by the thread, so
        // that the arrays of one name are not allocated for every name
        SGCL_API void idna_process(std::string_view text, const idna::options& o, IdnaName& name) noexcept;
    }

    namespace idna {
        // Section 4.3. The name as a reader would write it: every label
        // that was punycode read back into the script it was written in.
        // The text comes out even when something was wrong with it,
        // because that is the text there is to show somebody.
        SGCL_API outcome unicode_form(const string& name, options o = {});

        // Section 4.2. The name as the DNS carries it: every label with
        // something above ASCII in it encoded and prefixed with "xn--".
        SGCL_API outcome ascii_form(const string& name, options o = {});

        // The two the rest of the library calls. A name that is wrong in
        // any of the ways above is not a name: nothing comes back but the
        // rule it broke, and there is no text to use by mistake.
        SGCL_INLINE_HOT expected<string, failure> to_unicode(const string& name, options o = {}) {
            auto made = unicode_form(name, o);
            if (!made) {
                return unexpected<failure>(made.reason);
            }
            return made.text;
        }

        SGCL_INLINE_HOT expected<string, failure> to_ascii(const string& name, options o = {}) {
            auto made = ascii_form(name, o);
            if (!made) {
                return unexpected<failure>(made.reason);
            }
            return made.text;
        }

        // The version of the tables, which is the version of Unicode:
        // what a name maps to is fixed by it, and two programs that
        // disagree about it disagree about where a name points
        inline constexpr const char* version = unicode::version;
    }
}
