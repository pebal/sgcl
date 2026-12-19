//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::format over a pattern from outside, and the segmentation and bidi
// of any text, without an oracle but std::format. The first byte picks the
// path; a pattern and a text are split at a NUL. What must hold:
//   - format(runtime(pattern), ...) answers nullopt for a pattern that does
//     not fit its values and never throws for one (only {:c} of a number
//     no character holds may, as documented); what it answers is what
//     fits<...>() said, format_to's size is its size, and where
//     std::vformat takes the pattern too, the text is std's — widths of
//     controls, joiners and leading marks included; not compared: text
//     that is not UTF-8 (its width is the implementation's) or holds
//     CR LF (one cluster, two to libc++) or a control right before an
//     emoji or a regional indicator (libc++ forgets GB11 and GB12 there), {:#g}
//     below one, where libc++ counts the zero before the point, and a
//     width or a precision a value gives ({:>{}}) outside 0..32767,
//     which this holds within a field's bounds and std does not;
//   - graphemes, word_breaks, sentences and line_breaks cut the text into
//     pieces that are its bytes in order, none empty; words are among the
//     word pieces; grapheme_count counts the graphemes, and grapheme_next
//     and grapheme_prev step over their boundaries both ways; wrap's lines
//     with characters lie in order inside the text and hold its owner, an
//     empty line is the empty slice;
//   - levels() has a level for every code point, none past 126;
//     visual_order is a permutation of the byte positions of code points
//     (the ones X9 removes left out); bidi_runs are pieces of the text that
//     cover the bytes visual_order names; mirrored() keeps the code point
//     count.
// The pattern and the text are read from buffers of exactly their size
// (tests/fuzz/input.h; the text's tail copied into one, the owner its
// slice holds, DESIGN 825, 832). What reads that buffer:
// format's walk; the grapheme readers (grapheme_count, grapheme_next,
// grapheme_prev, grapheme_start); the word and the sentence rules of
// UAX #29, walked by the readers the ranges cut with (detail::word_end,
// detail::sentence_end) over the buffer's view, each cut held to the
// piece of word_breaks and of sentences at the same place; and the bidi
// paragraph the string forms forward to. What reads a managed copy: the
// ranges, wrap and bidi_runs hold their text — a slice with an owner as
// it is, any other text copied once into an object of its size
// (docs/sgcl/txt/README.md, "The rules" 2) — so they are given one
// managed string of it, which they must hold as it is, with every piece
// a piece of that string; graphemes and bidi_runs are built once over
// the buffer too, whose copy they must hold and cut the same. The line
// breaks, wrap and bidi_runs' runs have no reader over a view, so they
// read only a copy (a question for the library, not for this harness).
// The string forms (levels, visual_order, mirrored, paragraph_direction)
// read the string.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/layout_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/txt.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A control (CR, LF, Control) right before an Extended_Pictographic or
    // a Regional_Indicator code point. The cluster after a control starts
    // afresh (GB4, GB5), and an emoji ZWJ sequence or a flag in it is one
    // cluster (GB11, GB12) — "\x02👨‍👩" is two clusters, as grapheme_count
    // says; libc++ does not carry the rule over the break and counts the
    // two emoji, or the two indicators, apart: a column or two wider
    bool control_before_pictographic(std::string_view text) {
        using txt::detail::Gcb;
        bool after_control = false;
        for (size_t i = 0; i < text.size();) {
            auto [c, n] = utf8::decode(text, i);
            i += n;
            auto k = txt::detail::gcb_of(c);
            if (after_control && (k == Gcb::regional_indicator || txt::detail::is_emoji_fn(c))) {
                return true;
            }
            after_control = k == Gcb::cr || k == Gcb::lf || k == Gcb::control;
        }
        return false;
    }

    // Whether a field of the pattern takes its width or its precision from
    // a value: a '{' inside the specification of a field
    bool takes_a_size(std::string_view pattern) {
        bool field = false, spec = false;
        for (size_t i = 0; i < pattern.size(); ++i) {
            char c = pattern[i];
            if (!field) {
                if (c == '{' && i + 1 < pattern.size() && pattern[i + 1] == '{') {
                    ++i;
                } else if (c == '{') {
                    field = true;
                    spec = false;
                }
            } else if (c == ':') {
                spec = true;
            } else if (c == '{' && spec) {
                return true;
            } else if (c == '}') {
                field = false;
            }
        }
        return false;
    }

    void formatting(std::string_view pattern, std::string_view text, int64_t n, double d, bool b) {
        // the pattern and the text where the format reads them: buffers
        // of exactly their size, through the walk format(runtime) runs
        sgcl_fuzz::exact pc(pattern);
        sgcl_fuzz::exact tc(text);
        std::string_view pv = pc.view();
        std::string_view tv = tc.view();
        char room[64];
        txt::format_sink first(room, sizeof room);
        bool fit = false;
        bool threw = false;
        try {
            fit = txt::detail::run_checked(first, pv, n, d, tv, b);
        } catch (const std::exception&) {
            threw = true;
        }
        if (threw) {
            // {:c} of a number no character holds, the one fault of a value
            check(pattern.find('c') != std::string_view::npos);
            return;
        }
        check(fit == txt::detail::pattern_fits<int64_t, double, std::string_view, bool>(pv));
        if (!fit) {
            return;
        }
        std::string whole(first.size(), '\0');
        txt::format_sink second(whole.data(), whole.size());
        check(txt::detail::run_checked(second, pv, n, d, tv, b) && second.size() == whole.size());
        check(std::string_view(room, std::min(sizeof room, whole.size())) == std::string_view(whole).substr(0, std::min(sizeof room, whole.size())));
        // the public form over managed copies says the same
        string p(pattern);
        string s(text);
        auto ours = txt::format(txt::runtime(p), n, d, s, b);
        check(ours.has_value() && ours->as_string_view() == whole);
        // ill-formed UTF-8, whose width the standard leaves to the
        // implementation (a byte a U+FFFD here, libc++ its own count), is
        // not compared
        if (!utf8::valid(text)) {
            return;
        }
        // CR LF, one cluster to UAX #29 (GB3) and two to libc++
        if (text.find("\r\n") != std::string_view::npos) {
            return;
        }
        // an emoji sequence or a flag right after a control, one cluster
        // to UAX #29 (GB11, GB12) and two to libc++
        if (control_before_pictographic(text)) {
            return;
        }
        // libc++ counts the zero before the point of a value below one
        // among the digits of {:#g} ({:#.3g} of 0.5 is "0.50" there,
        // "0.500" in printf and here): '#' with g is not compared
        if (pattern.find('#') != std::string_view::npos
            && (pattern.find('g') != std::string_view::npos || pattern.find('G') != std::string_view::npos)) {
            return;
        }
        // a width or a precision a value gives ({:>{}}) is held to what a
        // field holds, 0 to 65535 columns and a precision to 32767, where
        // std pads to whatever it is told (two thousand million columns of
        // a number read from the text) and throws for a negative one: not
        // compared outside those bounds, and std not asked to pad that far
        if ((n < 0 || n > 32767) && takes_a_size(pattern)) {
            return;
        }
        std::string theirs;
        try {
            std::string st(text);
            theirs = std::vformat(std::string_view(pattern), std::make_format_args(n, d, st, b));
        } catch (const std::exception&) {
            return;   // a pattern std refuses: nothing to compare
        }
        check(ours->as_string_view() == theirs);
    }

    // the pieces as offsets and sizes: a slice holds a tracked pointer,
    // which does not live in the standard vector's memory
    struct Piece {
        size_t at;
        size_t size;
        bool operator==(const Piece&) const = default;
    };

    // The text a range holds: the slice given, as it is, with its owner
    // (a slice always has one, DESIGN 825; until 830 a text without one
    // was copied when the range was built, txt::detail::kept). The
    // pieces lie in that text, so they are checked against it, never
    // against a buffer the range does not hold (fix-txt-fuzz, DESIGN 758:
    // until then this checked the given buffer, which every text without
    // an owner tripped)
    template<class Range>
    const string_slice& held(const Range& r, const string_slice& given) {
        const string_slice& text = r.text();
        check(text.size() == given.size());
        check(given.empty() || std::memcmp(text.data(), given.data(), given.size()) == 0);
        if (given.owner()) {
            check(text.data() == given.data());
        } else {
            check(given.empty() || bool(text.owner()));
        }
        return text;
    }

    template<class Range>
    std::vector<Piece> pieces_of(const Range& r, const string_slice& given) {
        const string_slice& text = held(r, given);
        std::vector<Piece> out;
        {
            sgcl_fuzz::unmetered off;   // the harness's model, not the library's (a piece a byte at most)
            out.reserve(text.size());
        }
        size_t at = 0;
        for (auto piece : r) {
            check(!piece.empty());
            check(piece.data() == text.data() + at);
            out.push_back({at, piece.size()});
            at += piece.size();
        }
        check(at == text.size());
        return out;
    }

    // The cuts of a reader of the ranges (detail::word_end,
    // detail::sentence_end) walked over the buffer's view from 0 to its
    // end: each the piece of the range at the same place and of the same
    // size, and as many cuts as pieces. The rules of UAX #29 read the text
    // where libFuzzer put it, which the ranges, holding a copy, do not
    template<size_t (*End)(std::string_view, size_t) noexcept>
    void cuts_over_the_buffer(std::string_view view, const std::vector<Piece>& pieces) {
        size_t k = 0;
        for (size_t pos = 0; pos < view.size(); ++k) {
            size_t end = End(view, pos);
            check(k < pieces.size() && pieces[k].at == pos && pieces[k].size == end - pos);
            pos = end;
        }
        check(k == pieces.size());
    }

    // `text` lies where libFuzzer put it, in a buffer of exactly its size:
    // the readers (grapheme_count, grapheme_next, grapheme_prev,
    // grapheme_start, word_end, sentence_end) read it there. The ranges and
    // wrap hold their text (held() above), so they are given one managed
    // string of it, which they hold as it is, and every piece is checked to
    // lie in that string; graphemes is also built over the buffer itself,
    // whose copy it must cut the same
    void segments(const string_slice& text) {
        string copy(text.as_string_view());
        string_slice owned(copy);
        auto g = pieces_of(txt::graphemes(owned), owned);
        check(pieces_of(txt::graphemes(text), text) == g);
        check(txt::grapheme_count(text) == g.size());
        size_t at = 0;
        for (auto& piece : g) {
            size_t next = txt::grapheme_next(text, at);
            check(next == at + piece.size);
            check(txt::grapheme_start(text, at) == at);
            at = next;
        }
        for (size_t k = g.size(); k > 0; --k) {
            size_t prev = txt::grapheme_prev(text, at);
            check(prev == at - g[k - 1].size);
            at = prev;
        }
        check(at == 0);
        auto w = pieces_of(txt::word_breaks(owned), owned);
        cuts_over_the_buffer<txt::detail::word_end>(text.as_string_view(), w);
        size_t k = 0;
        txt::words words(owned);
        (void)held(words, owned);
        for (auto word : words) {
            size_t word_at = size_t(word.data() - owned.data());
            while (k < w.size() && w[k].at != word_at) {
                ++k;
            }
            check(k < w.size() && w[k].size == word.size());
        }
        cuts_over_the_buffer<txt::detail::sentence_end>(text.as_string_view(), pieces_of(txt::sentences(owned), owned));
        (void)pieces_of(txt::line_breaks(owned), owned);
        size_t width = 1 + text.size() % 13;
        // a line with characters holds the text's owner and lies in its
        // bytes, after the line before; an empty line (a blank line of the
        // text, a hard break after a hard break) is the empty slice, owner
        // and data() null, as every empty piece of a slice is (DESIGN 1025):
        // until package 1212 every line was checked by its place, which
        // every text with a blank line tripped (seed regress_blank_line)
        const char* last = owned.data();
        for (auto line : txt::wrap(owned, width)) {
            if (line.empty()) {
                check(!line.owner() && line.data() == nullptr);
                continue;
            }
            check(line.owner() == owned.owner());
            check(line.data() >= last && line.data() + line.size() <= owned.data() + owned.size());
            last = line.data() + line.size();
        }
    }

    void bidi(const string_slice& text, uint8_t which) {
        auto paragraph = txt::direction(which % 3);
        // levels(), visual_order() and paragraph_direction() are this
        // reader over the string's bytes: here over the bytes where they lie
        // the harness's own lists, a code point a byte at most, kept out of
        // the memory mode's count (tests/fuzz/memory.h): 25 bytes a code
        // point beside the library's (fuzz 2026-10-15: 5.4 MB of 14.6)
        std::vector<uint8_t> levels;
        std::vector<size_t> order;
        std::vector<size_t> starts;
        {
            sgcl_fuzz::unmetered off;
            levels.reserve(text.size());
            order.reserve(text.size());
            starts.reserve(text.size());
        }
        {
            txt::detail::Paragraph p(text.as_string_view(), paragraph);
            levels.assign(p.levels().begin(), p.levels().end());
            for (auto i : p.order()) {
                order.push_back(p.positions()[i]);
            }
            (void)(p.level() % 2);
        }
        size_t runes = 0;
        for (size_t i = 0; i < text.size();) {
            starts.push_back(i);
            i += utf8::decode(text.as_string_view(), i).second;
            ++runes;
        }
        check(levels.size() == runes);
        for (auto l : levels) {
            check(l <= 126);
        }
        std::vector<size_t> sorted;
        {
            sgcl_fuzz::unmetered off;
            sorted.assign(order.begin(), order.end());
        }
        std::sort(sorted.begin(), sorted.end());
        check(std::adjacent_find(sorted.begin(), sorted.end()) == sorted.end());
        for (auto at : sorted) {
            check(std::binary_search(starts.begin(), starts.end(), at));
        }
        // the runs hold their text (held() above): over a managed string of
        // it, held as it is, every run a piece of that string; and once over
        // the buffer, whose copy the runs must hold
        string copy(text.as_string_view());
        string_slice owned(copy);
        size_t covered = 0;
        txt::bidi_runs runs(owned, paragraph);
        (void)held(runs, owned);
        for (auto& run : runs) {
            check(!run.text.empty());
            check(run.text.data() >= owned.data() && run.text.data() + run.text.size() <= owned.data() + owned.size());
            check(run.level <= 126);
            covered += run.text.size();
        }
        check(covered <= text.size());
        {
            txt::bidi_runs again(text, paragraph);
            const string_slice& their = held(again, text);
            size_t n = 0;
            for (auto& run : again) {
                check(run.text.data() >= their.data() && run.text.data() + run.text.size() <= their.data() + their.size());
                ++n;
            }
            check(n == runs.count());
        }
        // the string forms over the managed copy agree with the reader
        auto public_levels = txt::levels(copy, paragraph);
        check(public_levels.size() == levels.size() && std::equal(levels.begin(), levels.end(), public_levels.begin()));
        auto public_order = txt::visual_order(copy, paragraph);
        check(public_order.size() == order.size() && std::equal(order.begin(), order.end(), public_order.begin()));
        auto m = txt::mirrored(copy, paragraph);
        check(m.rune_count() == runes);
        (void)txt::paragraph_direction(copy);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    uint8_t mode = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (mode % 3) {
        case 0: {
            size_t nul = rest.find('\0');
            std::string_view pattern = rest.substr(0, nul);
            std::string_view text = nul == std::string_view::npos ? std::string_view() : rest.substr(nul + 1);
            int64_t n = 0;
            double d = 0;
            std::memcpy(&n, text.data(), std::min(sizeof n, text.size()));
            if (text.size() >= 16) {
                std::memcpy(&d, text.data() + 8, sizeof d);
            }
            formatting(pattern, text, n, d, (mode >> 2) & 1);
            break;
        }
        case 1: {   // the input's tail in a buffer of exactly its size, the owner of the slice (DESIGN 825, 832)
            const sgcl_fuzz::exact own(rest);
            segments(own.chars());
            break;
        }
        case 2: {
            const sgcl_fuzz::exact own(rest);
            bidi(own.chars(), mode >> 2);
            break;
        }
    }
    return 0;
}
