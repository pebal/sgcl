//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/collate.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/case.h>
#include <sgcl/txt/collate.h>
#include <sgcl/txt/detail/collate_tables.h>
#include <sgcl/txt/detail/lent.h>
#include <sgcl/txt/detail/tables.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/normalize.h>
#include <sgcl/txt/properties.h>
#include <src/txt/collate_state.h>
#include <sgcl/core/root_ptr.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::txt {
    namespace detail {
        uint8_t case_rank(const char32_t* points, size_t size) noexcept {
            bool upper = false, lower = false, mixed = false;
            for (size_t i = 0; i < size; ++i) {
                auto what = category_of_fn(points[i]);
                if (what == category::titlecase_letter) {
                    mixed = true;
                } else if (what == category::uppercase_letter) {
                    upper = true;
                } else if (is_cased(points[i])) {
                    lower = true;
                }
            }
            if (mixed || (upper && lower)) {
                return CaseMixed;
            }
            return upper ? CaseUpper : CaseLower;
        }

        uint8_t kana_case(uint8_t rank, const Element* elements, size_t count) noexcept {
            if (rank != CaseLower) {
                return rank;
            }
            for (size_t i = 0; i < count; ++i) {
                if (!elements[i].primary) {
                    continue;
                }
                uint16_t t = uint16_t(elements[i].tertiary & ~QuaternaryFlag);
                if (t & ((1u << TertiaryShift) - 1)) {
                    return rank;              // a language's weight: no band to read
                }
                uint16_t raw = uint16_t(t >> TertiaryShift);
                return raw == 0x0E || raw == 0x11 || raw == 0x12 ? CaseUpper : rank;
            }
            return rank;
        }

        void implicit_weights(ElementSink& out, char32_t c) noexcept {
            uint32_t aaaa, bbbb;
            for (auto& r : collate_tables::Implicit) {
                if (c >= r.lo && c <= r.hi) {
                    // the distance is counted from the first range of
                    // that base: Tangut is written as two of them and the
                    // supplement weighs after the components, not beside
                    // the first ideograph
                    char32_t from = r.lo;
                    for (auto& x : collate_tables::Implicit) {
                        if (x.base == r.base) {
                            from = x.lo;
                            break;
                        }
                    }
                    out.push_back(element_of({r.base, DefaultSecondary, DefaultTertiary}));
                    out.push_back(element_of({uint16_t((c - from) | 0x8000), 0, 0}));
                    return;
                }
            }
            if (in_set(c, collate_tables::UnifiedIdeograph)) {
                aaaa = (in_set(c, collate_tables::CoreIdeograph) ? HanCoreBase : HanOtherBase) + (c >> 15);
            } else {
                aaaa = UnassignedBase + (c >> 15);
            }
            bbbb = (c & 0x7FFF) | 0x8000;
            out.push_back(element_of({uint16_t(aaaa), DefaultSecondary, DefaultTertiary}));
            out.push_back(element_of({uint16_t(bbbb), 0, 0}));
        }

        void weights_of(ElementSink& out, char32_t c) noexcept {
            // the two-stage table answers in two reads: a weight of zero
            // means the code point is not one of the letters whose weight
            // runs with it, and the index below has it
            if (uint16_t primary = value_of(c, collate_tables::Primary)) {
                out.push_back(element_of({primary, DefaultSecondary, DefaultTertiary}));
                return;
            }
            // and the letters that are not plain — every letter with an
            // accent — through a table that says which row of the index
            // is theirs, where a binary search over all of them used to
            // be: 15.3 ns a letter against 0.7 for one that lands in the
            // ranges above
            if (uint16_t row = value_of(c, collate_tables::RunIndex)) {
                auto& r = collate_tables::Runs[row - 1];
                for (size_t i = 0; i < r.size; ++i) {
                    out.push_back(element_of(collate_tables::Pool[r.at + i]));
                }
                return;
            }
            implicit_weights(out, c);
        }

        namespace {
            // The tailorings the headers of sgcl/txt/collation/ registered:
            // one list a process, the library's, constant-initialised before
            // any header's registration runs
            constinit std::atomic<CollationNode*> collation_head{nullptr};

            // The tailoring of one locale key and collation type: the module's
            // own (all of the standard type), then what the headers registered
            const Tailoring* find_tailoring(uint64_t key, uint8_t type) noexcept {
                if (type == 0) {
                    size_t lo = 0, hi = std::size(collate_tables::Tailorings);
                    while (lo < hi) {
                        size_t mid = (lo + hi) / 2;
                        if (collate_tables::Tailorings[mid].locale < key) {
                            lo = mid + 1;
                        } else {
                            hi = mid;
                        }
                    }
                    if (lo < std::size(collate_tables::Tailorings) && collate_tables::Tailorings[lo].locale == key) {
                        return collate_tables::Tailorings + lo;
                    }
                }
                for (auto* n = collation_head.load(std::memory_order_acquire); n; n = n->next) {
                    if (n->tailoring->locale == key && n->tailoring->type == type) {
                        return n->tailoring;
                    }
                }
                return nullptr;
            }

            // The default type of a language: Chinese sorts by its reading
            // where it is written in simplified characters and by strokes
            // where in traditional ones (CLDR zh and zh_Hant); every other
            // language by its standard collation
            collation_type default_collation(locale where) noexcept {
                using A = cldr::LocaleAccess;
                uint64_t key = A::key(where);
                constexpr uint32_t zh = (uint32_t('z') << 8) | 'h';
                constexpr uint32_t hant = (8u << 15) | (1u << 10) | (14u << 5) | 20u;
                if (A::language(key) != zh) {
                    return collation_type::standard;
                }
                return A::script(cldr::maximize(key)) == hant ? collation_type::stroke : collation_type::pinyin;
            }

            struct SettledCollation {
                const Tailoring* tailoring;
                collation_type type;
            };

            // The type asked for where its table is in the program, else the
            // language's default, else the root order
            SettledCollation settle_collation(locale where, optional<collation_type> asked) noexcept {
                collation_type fallback = default_collation(where);
                collation_type want = asked ? *asked : fallback;
                if (want == collation_type::standard) {
                    want = fallback;            // Chinese has no standard of its own: its default is it
                }
                if (auto* t = tailoring_of(where, uint8_t(want))) {
                    return {t, want};
                }
                if (want != fallback) {
                    if (auto* t = tailoring_of(where, uint8_t(fallback))) {
                        return {t, fallback};
                    }
                }
                return {nullptr, collation_type::standard};
            }
        }

        void register_collation(CollationNode* node) noexcept {
            CollationNode* first = collation_head.load(std::memory_order_relaxed);
            do {
                node->next = first;
            } while (!collation_head.compare_exchange_weak(first, node, std::memory_order_release,
                                                           std::memory_order_relaxed));
        }

        const Tailoring* tailoring_of(locale where, uint8_t type) noexcept {
            using A = cldr::LocaleAccess;
            uint64_t key = A::key(where);
            uint32_t language = A::language(key);
            if (!language) {
                return nullptr;
            }
            uint64_t full = cldr::maximize(key);
            uint32_t script = A::script(full), region = A::region(full);
            bool usual = !script || script == A::script(cldr::likely_language(language));
            const uint64_t tries[] = {
                A::compose(language, script, region),
                usual ? A::compose(language, 0, region) : 0,
                A::compose(language, script, 0),
                usual ? A::compose(language, 0, 0) : 0,
            };
            for (uint64_t k : tries) {
                if (k) {
                    if (auto* t = find_tailoring(k, type)) {
                        return t;
                    }
                }
            }
            return nullptr;
        }

        optional<collation_type> collation_keyword(std::string_view tag) noexcept {
            auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
            auto sep = [](char c) { return c == '-' || c == '_'; };
            // the subtags one at a time; past the singleton u, the key co
            // and its type
            size_t i = 0;
            bool in_u = false;
            bool after_co = false;
            while (i < tag.size()) {
                size_t j = i;
                while (j < tag.size() && !sep(tag[j])) {
                    ++j;
                }
                char sub[12] = {};
                size_t n = j - i;
                for (size_t k = 0; k < n && k < sizeof(sub) - 1; ++k) {
                    sub[k] = lower(tag[i + k]);
                }
                std::string_view v(sub, n < sizeof(sub) - 1 ? n : sizeof(sub) - 1);
                if (n == 1) {
                    in_u = v == "u";
                    after_co = false;
                } else if (in_u && after_co) {
                    struct named {
                        std::string_view name;
                        collation_type type;
                    };
                    constexpr named types[] = {
                        {"standard", collation_type::standard}, {"pinyin", collation_type::pinyin},
                        {"stroke", collation_type::stroke}, {"zhuyin", collation_type::zhuyin},
                        {"unihan", collation_type::unihan},
                    };
                    for (auto& t : types) {
                        if (n < sizeof(sub) - 1 && v == t.name) {
                            return t.type;
                        }
                    }
                    return nullopt;
                } else if (in_u) {
                    after_co = v == "co";
                }
                i = j + 1;
            }
            return nullopt;
        }

        void put_tailored(ElementSink& out, const TailoredMatch& m, const Tailoring& language) noexcept {
            if (m.sequence) {
                out.push_back({m.sequence->primary, m.sequence->secondary, m.sequence->tertiary});
            } else if (m.expansion) {
                for (size_t k = 0; k < m.expansion->size; ++k) {
                    out.push_back(language.elements[m.expansion->at + k]);
                }
            } else {
                out.push_back({m.point->primary, m.point->secondary, m.point->tertiary});
            }
        }

        void hanja_weights(ElementSink& out, const HanOrder& h, uint32_t value) noexcept {
            uint32_t row = h.hanja[value - 1];
            uint32_t s = row >> 16;
            weights_of(out, char32_t(0x1100 + s / 588));
            weights_of(out, char32_t(0x1161 + s % 588 / 28));
            if (s % 28) {
                weights_of(out, char32_t(0x11A7 + s % 28));
            }
            out.at[out.count - 1].secondary = uint16_t(row & 0xFFFF);
            out.at[out.count - 1].tertiary = uint16_t(DefaultTertiary << TertiaryShift);
        }

        bool marks_inside(std::string_view text, size_t at, size_t bytes) noexcept {
            for (size_t i = at; i < at + bytes;) {
                auto [c, n] = utf8::decode(text, i);
                if (ccc_fn(c) != 0 || joins_sequence(c)) {
                    return true;
                }
                i += n;
            }
            return false;
        }
    }

    namespace detail {
        // The state of every collator made without arguments: the root
        // order at the tertiary strength, made once and shared, as a
        // collator's state never changes
        static tracked_ptr<const CollatorState> default_collator_state() noexcept {
            static root_ptr<const CollatorState> made = make_tracked<CollatorState>();
            return made.ptr();
        }
    }

    collator::collator() noexcept
    : _s(detail::default_collator_state()) {
    }

    collator::collator(locale where, const options& how) noexcept {
        auto made = make_tracked<detail::CollatorState>();
        detail::CollatorState& s = *made;
        auto settled = detail::settle_collation(where, how.type);
        s._tailoring = settled.tailoring;
        s._type = settled.type;
        s._locale = s._tailoring ? detail::cldr::LocaleAccess::make(s._tailoring->locale)
                                 : detail::cldr::LocaleAccess::make(uint64_t(where.subtag()) << 32);
        s._strength = how.strength;
        uint8_t asked = s._tailoring ? s._tailoring->settings : 0;
        s._how.numeric = how.numeric;
        s._how.shifted = how.punctuation ? *how.punctuation == punctuation::shifted
                                       : (asked & detail::SettingShifted) != 0;
        s._how.case_level = how.case_level ? *how.case_level
                                         : (asked & detail::SettingCaseLevel) != 0;
        s._how.upper_first = how.case_order ? *how.case_order == case_order::upper_first
                                          : (asked & detail::SettingUpperFirst) != 0;
        s._how.cased = s._how.case_level || s._how.upper_first;
        s._how.backwards = how.backwards ? *how.backwards
                                       : (asked & detail::SettingBackwards) != 0;
        // Nothing was asked for that touches what an element
        // weighs, how a weight is read or which way a level is
        // walked, so the comparison, the key and the stream that
        // feeds them are the ones that were here before any of this
        // was, and every question below is asked where the collator
        // is built rather than at every letter of every text.
        s._how.reorder = s._tailoring ? s._tailoring->reorder : nullptr;
        s._how.quaternary = s._tailoring && (s._tailoring->flags & detail::TailoringQuaternary);
        s._plain = !s._how.shifted && !s._how.case_level && !s._how.upper_first && !s._how.numeric
              && !s._how.backwards && !s._how.reorder && !s._how.quaternary
              && !(s._tailoring && (s._tailoring->contexts || s._tailoring->han));
        // what the walks without Rich leave out: the fourth level's mark
        // (only a tailoring flagged quaternary writes it: the generator
        // sets the flag where one of its elements carries the mark), a
        // script moved, a context, an order of the ideographs
        s._rich = s._how.reorder || s._how.quaternary || (s._tailoring && (s._tailoring->contexts || s._tailoring->han));
        _s = std::move(made);
    }

    namespace detail {
        size_t collator_key_to(const CollatorState* s, span<byte> buffer, std::string_view text) noexcept {
            if (s->_plain) {
                return s->_key<true>(text, buffer);
            }
            return s->_rich ? s->_key<false, true>(text, buffer) : s->_key<false, false>(text, buffer);
        }

        int collator_compare(const CollatorState* s, std::string_view a, std::string_view b) noexcept {
            return s->compare(a, b);
        }
    }
}

namespace sgcl::inline v1::txt {
    auto collator::key(string_view text) const noexcept -> vector<byte> {
        return _s->key(text);
    }

    auto collator::where() const noexcept -> locale {
        return _s->_locale;
    }

    auto collator::level() const noexcept -> strength {
        return _s->_strength;
    }

    bool collator::shifts_punctuation() const noexcept {     // CLDR ka / alternate
        return _s->_how.shifted;
    }

    bool collator::capitals_first() const noexcept {         // CLDR kf / caseFirst
        return _s->_how.upper_first;
    }

    bool collator::case_level() const noexcept {             // CLDR kc / caseLevel
        return _s->_how.case_level;
    }

    bool collator::backwards() const noexcept {              // CLDR kb, the accents from the end
        return _s->_how.backwards;
    }

    bool collator::numeric() const noexcept {                // CLDR kn, file9 before file10
        return _s->_how.numeric;
    }

    bool collator::tailored() const noexcept {
        return _s->_tailoring != nullptr;
    }

    collation_type collator::type() const noexcept {
        return _s->_type;
    }

    // The one-shot questions: the text weighed into memory the thread
    // lends and the pattern into elements on the stack, neither kept. The
    // text over the lent elements is no collated_text of the program's:
    // it keeps no string (its bytes() is never asked), and the empty
    // pattern, the one question that reads the text's size, is answered
    // before anything is weighed
    optional<collator::match> collator::find(string_view text, string_view pattern,
                                                    size_t from) const noexcept {
        if (pattern.empty()) {
            return from <= text.size() ? optional<match>({from, 0}) : nullopt;
        }
        elements wanted;
        _s->_wanted(pattern, wanted);
        detail::Lent<detail::ScratchVector<detail::Placed>> weighed;
        detail::Lent<detail::ScratchVector<detail::LongUnit>> longs;
        _s->_places_into(*weighed, *longs, text);
        return collated_text(*this, string(), *weighed, *longs)._find_in(wanted, false, from);
    }

    bool collator::contains(string_view text, string_view pattern) const noexcept {
        return find(text, pattern).has_value();
    }

    bool collator::starts_with(string_view text, string_view pattern) const noexcept {
        if (pattern.empty()) {
            return true;
        }
        elements wanted;
        _s->_wanted(pattern, wanted);
        detail::Lent<detail::ScratchVector<detail::Placed>> weighed;
        detail::Lent<detail::ScratchVector<detail::LongUnit>> longs;
        _s->_places_into(*weighed, *longs, text);
        return collated_text(*this, string(), *weighed, *longs)._starts_in(wanted, false);
    }

    bool collator::ends_with(string_view text, string_view pattern) const noexcept {
        if (pattern.empty()) {
            return true;
        }
        elements wanted;
        _s->_wanted(pattern, wanted);
        detail::Lent<detail::ScratchVector<detail::Placed>> weighed;
        detail::Lent<detail::ScratchVector<detail::LongUnit>> longs;
        _s->_places_into(*weighed, *longs, text);
        return collated_text(*this, string(), *weighed, *longs)._ends_in(wanted, false);
    }
}

namespace sgcl::inline v1::txt::detail {
    constinit std::atomic<size_t> short_wanted{CollatorState::ShortWanted};

    size_t PlacedText::_long_to(size_t from) const noexcept {
        size_t lo = 0, hi = _long_size;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (_long[mid].from < from) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo < _long_size ? size_t(_long[lo].to) : from;
    }
}

namespace sgcl::inline v1::txt {
    bool collator::operator==(const collator& other) const noexcept {
        return _s == other._s || *_s == *other._s;
    }
}

namespace sgcl::inline v1::txt {
    auto collated_text::find(const searcher_type& pattern, size_t from) const noexcept -> optional<match> {
        if (_weighed_elsewhere(pattern)) {
            return find(pattern.pattern().as_string_view(), from);   // weighed again by this text's collator
        }
        return _find_in(pattern._wanted, pattern.pattern().empty(), from);
    }

    auto collated_text::find(string_view pattern, size_t from) const noexcept -> optional<match> {
        collator::elements wanted;
        _by._s->_wanted(pattern, wanted);
        return _find_in(wanted, pattern.empty(), from);
    }

    auto collated_text::_find_in(const collator::elements& wanted, bool none, size_t from) const noexcept -> optional<match> {
        if (wanted.empty()) {
            // An empty pattern is found where it is looked for, as
            // it is in a string's own find. A pattern that is not
            // empty but that the collator does not look at — an
            // accent on its own where the accents are not compared
            // — is not the same thing and is not found: it would
            // otherwise be found everywhere, which is no answer.
            return none && from <= _text.size() ? optional<match>({from, 0}) : nullopt;
        }
        size_t ended = 0;
        size_t i = _by._s->_find(_places, _from(from), wanted, ended);
        return i == npos ? nullopt : _by._s->_match(_places, i, wanted);
    }

    bool collated_text::starts_with(const searcher_type& pattern) const noexcept {
        if (_weighed_elsewhere(pattern)) {
            return starts_with(pattern.pattern().as_string_view());   // weighed again by this text's collator
        }
        return _starts_in(pattern._wanted, pattern.pattern().empty());
    }

    bool collated_text::starts_with(string_view pattern) const noexcept {
        collator::elements wanted;
        _by._s->_wanted(pattern, wanted);
        return _starts_in(wanted, pattern.empty());
    }

    bool collated_text::_starts_in(const collator::elements& wanted, bool none) const noexcept {
        if (wanted.empty()) {
            return none;
        }
        for (size_t i = 0; i < _places.size(); ++i) {
            if (_by._s->_match(_places, i, wanted)) {
                return true;
            }
            if (_by._s->_counts(_places[i].element)) {
                break;         // the first letter of the text is not the pattern's
            }
        }
        return false;
    }

    bool collated_text::ends_with(const searcher_type& pattern) const noexcept {
        if (_weighed_elsewhere(pattern)) {
            return ends_with(pattern.pattern().as_string_view());   // weighed again by this text's collator
        }
        return _ends_in(pattern._wanted, pattern.pattern().empty());
    }

    bool collated_text::ends_with(string_view pattern) const noexcept {
        collator::elements wanted;
        _by._s->_wanted(pattern, wanted);
        return _ends_in(wanted, pattern.empty());
    }

    bool collated_text::_ends_in(const collator::elements& wanted, bool none) const noexcept {
        if (wanted.empty()) {
            return none;
        }
        size_t counted = 0, i = _places.size();
        while (i--) {
            if (_by._s->_counts(_places[i].element) && ++counted == wanted.size()) {
                break;
            }
        }
        if (counted < wanted.size()) {
            return false;                  // the text has too few to end with it
        }
        size_t ended = i + 1;
        return _by._s->_match(_places, i, wanted, &ended) && _nothing_after(ended);
    }

    size_t collated_text::count(const searcher_type& pattern) const noexcept {
        if (_weighed_elsewhere(pattern)) {
            return count(pattern.pattern().as_string_view());   // weighed again by this text's collator
        }
        return _count_in(pattern._wanted);
    }

    size_t collated_text::count(string_view pattern) const noexcept {
        collator::elements wanted;
        _by._s->_wanted(pattern, wanted);
        return _count_in(wanted);
    }

    size_t collated_text::_count_in(const collator::elements& wanted) const noexcept {
        if (wanted.empty()) {
            return 0;
        }
        size_t n = 0, ended = 0;
        for (size_t i = 0; (i = _by._s->_find(_places, i, wanted, ended)) != npos; i = ended) {
            ++n;
        }
        return n;
    }

    bool collated_text::_nothing_after(size_t k) const noexcept {
        for (; k < _places.size(); ++k) {
            if (_by._s->_counts(_places[k].element)) {
                return false;
            }
        }
        return true;
    }

    size_t collated_text::_from(size_t from) const noexcept {
        if (!from) {
            return 0;
        }
        size_t lo = 0, hi = _places.size();
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (_places[mid].from() < from) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo;
    }

    size_t collated_matches::state::next(size_t i, size_t& ended) const noexcept {
        if (pattern.empty()) {
            return npos;
        }
        return text._by._s->_find(text._places, i, pattern._wanted, ended);
    }
}

namespace sgcl::inline v1::txt {
    collated_searcher::collated_searcher(const collator& by, const string& pattern) noexcept
    : _by(by)
    , _pattern(pattern) {
        by._s->_wanted(pattern, _wanted);
    }

    collated_text::collated_text(const collator& by, const string& text) noexcept
    : _by(by)
    , _text(text)
    , _places(by._s->_places(text.as_string_view())) {
    }

    collated_text::collated_text(const collator& by, string_view text, WeighedOnly) noexcept
    : _by(by)
    , _places(by._s->_places(text)) {
    }
}
