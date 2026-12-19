//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/identifier.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/detail/case_tables.h>
#include <sgcl/txt/detail/identifier_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/normalize_tables.h>
#include <sgcl/txt/detail/tables.h>
#include <sgcl/txt/identifier.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/properties.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt {
    bool detail::allowed_identifier_text(std::string_view v) noexcept {
        for (size_t i = 0; i < v.size();) {
            auto [c, n] = utf8::decode(v, i);
            i += n;
            if (detail::identifier_status_of_fn(c) != identifier_status::allowed) {
                return false;
            }
        }
        return !v.empty();
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        void nfkc_casefold_points(CodePoints& out, std::string_view text) noexcept {
            Lent<CodePoints> lent_taken;
            auto& taken = *lent_taken;
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                i += n;
                if (in_set(c, identifier_tables::DefaultIgnorable)) {
                    continue;
                }
                taken.clear();
                decompose_into<true>(taken, c);
                for (auto x : taken) {
                    // the folding of a decomposed code point is itself
                    // decomposed, and neither a decomposition nor a
                    // folding of a code point that is not ignorable ever
                    // brings an ignorable one in — the generator asserts
                    // both, so nothing here is taken apart or dropped a
                    // second time
                    if (auto d = full_of(x, case_tables::FullFold)) {
                        append(out, d);
                    } else {
                        out.push_back(unicode::to_lower(x));
                    }
                }
            }
            canonical_order(out);
            compose_buffer(out);
        }

        bool nfkc_casefold_quick(std::string_view text, bool& maybe) noexcept {
            uint8_t last = 0;
            maybe = false;
            for (size_t i = 0; i < text.size();) {
                auto [c, n] = utf8::decode(text, i);
                i += n;
                if (in_set(c, identifier_tables::ChangesWhenNfkcCasefolded)) {
                    return false;
                }
                uint8_t cc = ccc_fn(c);
                if (last > cc && cc != 0) {
                    return false;                  // the marks are out of order
                }
                unsigned q = quick_check(c, form_index(nfc));
                if (q == QuickCheckNo) {
                    return false;
                }
                maybe = maybe || q == QuickCheckMaybe;
                last = cc;
            }
            return true;
        }

        // The walks of scripts_of_text and one_writing_system, inline into
        // single_script_text too: is_single_script's one call (regress-txt2)
        namespace {
            SGCL_INLINE_HOT size_t scripts_in(std::string_view text, script* out, size_t room, bool& more) noexcept {
                size_t count = 0;
                more = false;
                for (size_t i = 0; i < text.size();) {
                    auto [c, n] = utf8::decode(text, i);
                    i += n;
                    auto s = script_of_fn(c);
                    if (s == script::common || s == script::inherited || s == script::unknown) {
                        continue;
                    }
                    bool seen = false;
                    for (size_t k = 0; k < count; ++k) {
                        seen = seen || out[k] == s;
                    }
                    if (seen) {
                        continue;
                    }
                    if (count == room) {
                        more = true;
                        return count;
                    }
                    out[count++] = s;
                }
                return count;
            }

            SGCL_INLINE_HOT bool one_system(const script* scripts, size_t count) noexcept {
                if (count <= 1) {
                    return true;
                }
                bool japanese = true, korean = true, han_with_bopomofo = true;
                for (size_t i = 0; i < count; ++i) {
                    script s = scripts[i];
                    japanese = japanese && (s == script::han || s == script::hiragana || s == script::katakana);
                    korean = korean && (s == script::han || s == script::hangul);
                    han_with_bopomofo = han_with_bopomofo && (s == script::han || s == script::bopomofo);
                }
                return japanese || korean || han_with_bopomofo;
            }

            // The scripts of a text past an ASCII head of `from` bytes: the
            // walk from the first byte over 127, then the head's letters as
            // Latin (the rest of ASCII is Common). False where the scripts
            // are more than `scripts_held` (`count` then means nothing): more
            // than the stack holds is more than one, whichever they are
            SGCL_INLINE_HOT bool scripts_past_head(std::string_view text, size_t from, script* scripts,
                                                   size_t& count) noexcept {
                bool more = false;
                count = scripts_in(text.substr(from), scripts, scripts_held, more);
                if (more) {
                    return false;
                }
                for (size_t i = 0; i < from; ++i) {
                    if (unsigned((uint8_t(text[i]) | 0x20) - 'a') < 26) {
                        bool seen = false;
                        for (size_t k = 0; k < count; ++k) {
                            seen = seen || scripts[k] == script::latin;
                        }
                        if (!seen) {
                            if (count == scripts_held) {
                                return false;
                            }
                            scripts[count++] = script::latin;
                        }
                        break;
                    }
                }
                return true;
            }
        }

        size_t scripts_of_text(std::string_view text, script* out, size_t room, bool& more) noexcept {
            return scripts_in(text, out, room, more);
        }

        bool single_script_text(std::string_view text, size_t from) noexcept {
            script scripts[scripts_held];
            size_t count = 0;
            return scripts_past_head(text, from, scripts, count) && one_system(scripts, count);
        }

        bool one_writing_system(const script* scripts, size_t count) noexcept {
            return one_system(scripts, count);
        }

        bool covered_by_a_writing_system(const script* scripts, size_t count) noexcept {
            bool japanese = true, chinese = true, korean = true;
            for (size_t i = 0; i < count; ++i) {
                script s = scripts[i];
                bool latin_or_han = s == script::latin || s == script::han;
                japanese = japanese && (latin_or_han || s == script::hiragana || s == script::katakana);
                chinese = chinese && (latin_or_han || s == script::bopomofo);
                korean = korean && (latin_or_han || s == script::hangul);
            }
            return japanese || chinese || korean;
        }
    }

    string nfkc_casefold(const string& text) {
        auto v = text.as_string_view();
        // over ASCII the whole mapping is the one bit of the case: the
        // only ASCII code points it touches are A to Z, and what comes
        // out is ASCII and so already composed
        if (utf8::all_ascii(v)) {
            return detail::ascii_cased<'A', 'Z', 32>(text);
        }
        // and a text that is in the form already comes back as the
        // object it came in as, which is what most names that arrive
        // are: the quick check costs 14.4 ns over a name where the fold
        // costs 100, and a string of the library is shared by copying,
        // so nothing is allocated for it
        bool maybe = false;
        if (detail::nfkc_casefold_quick(v, maybe) && !maybe) {
            return text;
        }
        detail::Lent<detail::CodePoints> out;
        out->reserve(v.size());
        detail::nfkc_casefold_points(*out, v);
        auto made = detail::encoded(*out);
        return made == text ? text : made;
    }

    bool detail::nfkc_casefold_same(std::string_view text) {
        detail::Lent<detail::CodePoints> out;
        out->reserve(text.size());
        detail::nfkc_casefold_points(*out, text);
        return detail::encoded(*out) == text;
    }

    string skeleton(const string& text) {
        auto made = detail::skeleton_text(text.as_string_view());
        return made == text ? text : made;
    }

    string detail::skeleton_text(std::string_view text) {
        detail::Lent<detail::CodePoints> lent_points;
        detail::normalized_points(text, nfd, *lent_points);
        auto& points = *lent_points;
        // The second decomposition of the three steps is folded into
        // the mapping: a code point the table does not name came out of
        // the first one decomposed already, and a prototype is taken
        // apart where it is written rather than on a pass of its own —
        // two buffers instead of three, and 210 ns over a short ASCII
        // name where the three passes cost 338
        detail::Lent<detail::CodePoints> lent_out;
        detail::Lent<detail::CodePoints> lent_prototype;
        auto& out = *lent_out;
        auto& prototype = *lent_prototype;
        out.reserve(points.size());
        for (auto c : points) {
            auto d = detail::decomposition_of(c, detail::identifier_tables::Confusables);
            if (!d) {
                out.push_back(c);
                continue;
            }
            prototype.clear();
            detail::append(prototype, d);
            for (auto x : prototype) {
                detail::decompose_into<false>(out, x);
            }
        }
        detail::canonical_order(out);
        return detail::encoded(out);
    }

    restriction_level restriction_level_of(string_view text) noexcept {
        auto v = text;
        // The ASCII head from the set is_allowed_identifier reads, nothing
        // decoded: an ASCII name is answered here, and the head of a Latin
        // one is not decoded twice (perf-txt 2026-10-18, bench_identifier
        // level: the decoding loop over every byte read an ASCII name in
        // 10.0 ns on 15.10 and 12.0 on the head of 2026-10-18, the same
        // instructions placed elsewhere; 6.4 with the byte loop, 3.3 in
        // blocks of sixteen. A Latin one 29.8 / 31.5 / 25.6, and 25.9 in
        // blocks: allowed_ascii_head says why)
        const size_t head = detail::allowed_ascii_head(v);
        if (head == v.size()) {
            return v.empty() ? restriction_level::unrestricted : restriction_level::ascii_only;
        }
        if (uint8_t(v[head]) < 0x80) {
            return restriction_level::unrestricted;
        }
        // past it a byte over 127, so not ASCII only: a broken sequence
        // decodes as U+FFFD, which is not allowed
        for (size_t i = head; i < v.size();) {
            auto [c, n] = utf8::decode(v, i);
            i += n;
            if (detail::identifier_status_of_fn(c) != identifier_status::allowed) {
                return restriction_level::unrestricted;
            }
        }
        script scripts[detail::scripts_held];
        size_t count = 0;
        // A ninth script settles every rung below the last one: it is
        // not one script, it is not one of the three sets of Table 2,
        // which are four at their widest, and it is not Latin with one
        // other. Every code point is allowed — the loop above said so —
        // so what is left is the rung where the scripts mix freely
        if (!detail::scripts_past_head(v, head, scripts, count)) {
            return restriction_level::minimally_restrictive;
        }
        if (detail::one_writing_system(scripts, count)) {
            return restriction_level::single_script;
        }
        if (detail::covered_by_a_writing_system(scripts, count)) {
            return restriction_level::highly_restrictive;
        }
        // Latin and one other, and that other not one of the three whose
        // letters are the ones Latin is mistaken for. Every script that
        // gets this far is a recommended one: the characters of the
        // limited use scripts are Restricted, and the loop above has
        // already turned those away
        if (count == 2) {
            bool latin = scripts[0] == script::latin || scripts[1] == script::latin;
            auto other = scripts[0] == script::latin ? scripts[1] : scripts[0];
            if (latin && other != script::latin && other != script::cyrillic
                && other != script::greek && other != script::cherokee) {
                return restriction_level::moderately_restrictive;
            }
        }
        return restriction_level::minimally_restrictive;
    }
}
