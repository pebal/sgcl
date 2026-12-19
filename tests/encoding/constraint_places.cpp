//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json's typed readers check a field's constraint (a length, a pattern, a
// list of values, a count) once its value is read, before its setter is
// given the value (package 1543). The check reads the value: a text type's
// to_text, a program's container's size() — the program's code (RULES
// pitfall 35). That code may empty the optional that holds the record being
// read, destroying the record in place, in its parent's storage. A reader
// that then gave the setter the record's old place ran the program's setter
// on a destroyed record; the readers count the check as the program's code
// where it calls it and ask the record's place again before the setter, as
// after every other run of the program's code: a holder emptied ends the
// read with std::logic_error (DESIGN 1514, 1528).
//
// The record lies by value in an optional one level up (the root's member)
// or two (a record of the root's optional holds it), or is an element of a
// vector. The field goes through a setter (red on the base 2c4a424fe in
// every reader and walk: the setter given the destroyed record) or is read
// in place. These shapes are green on the base only by their shape, not
// because the base was safe:
// - in place from a value, the value's own reading (a from_text, a program
//   container's filling) had counted a run, so the record was asked again
//   before its next member; read in place from null (core's clear, which
//   counts nothing) the base gave the next member's setter the destroyed
//   record (AFieldReadInPlaceFromNullThenItsCheckEmptiesTheHolder, red on
//   the base; the review of round 0, its D1);
// - a vector's element is read apart in core's read_elements, so the vector
//   grown under the check moves no record being read; a program's container
//   lying in an optional that the element's check empties was given core's
//   push_back destroyed on the base
//   (AProgramsContainerInAnOptionalEmptiedByItsElementsCheck, red on the
//   base).
// The record marks itself dead in its destructor (a volatile store, kept in
// Release); its setter counts a call on a dead record and writes nothing
// then. The last test holds the compiled patterns' cache to the pattern's
// text, not its address (round 1, the review's D2).
#include <tests/expected_access.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/constraints.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/json.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace constraint_places {
    // the typed walks by frames from their first level (true), or by calls
    // for their first 32 levels (false)
    struct walks_by_frames {
        bool was;
        explicit walks_by_frames(bool on) : was(encoding::detail::typed_walks_by_frames) {
            encoding::detail::typed_walks_by_frames = on;
        }
        ~walks_by_frames() {
            encoding::detail::typed_walks_by_frames = was;
        }
        walks_by_frames(const walks_by_frames&) = delete;
        walks_by_frames& operator=(const walks_by_frames&) = delete;
    };

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADull;
    constexpr size_t Count = 4;   // a vector's elements, a sequence's items

    // The state of one run, plain data of the test's own
    struct state {
        int dead = 0;             // setter calls on a destroyed record
        int fired = 0;            // the holder emptied
        bool armed = false;
        int text_fire_at = 0;     // the to_text call that empties the holder (0: none)
        int size_fire_at = 0;     // the size() call that empties the holder (0: none)
        int text_calls = 0;
        int size_calls = 0;
        void* root = nullptr;     // the value being read, given to its tag's setter
        void (*empty)(void*) = nullptr;
    };

    state hs;

    void empty_now() {
        hs.armed = false;
        ++hs.fired;
        hs.empty(hs.root);
        collector::force_collect(true);
        collector::force_collect(true);
    }

    // A text whose reading back is the program's code (to_text): its call
    // text_fire_at empties the holder; nothing of the object is touched
    // after that
    struct ctext {
        string v;

        string to_text() const {
            string s = v;
            ++hs.text_calls;
            if (hs.armed && hs.text_calls == hs.text_fire_at && hs.root) {
                empty_now();
            }
            return s;
        }

        static optional<ctext> from_text(const string& s) {
            return ctext{s};
        }
    };

    // A sequence of the program's own, filled in place: its count is the
    // program's code (size()); its call size_fire_at empties the holder
    struct cseq {
        using value_type = int64_t;
        sgcl::vector<int64_t> items;

        size_t size() const {
            const size_t n = items.size();
            ++hs.size_calls;
            if (hs.armed && hs.size_calls == hs.size_fire_at && hs.root) {
                empty_now();
            }
            return n;
        }
        const int64_t* begin() const {
            return items.data();
        }
        const int64_t* end() const {
            return items.data() + items.size();
        }
        int64_t* begin() {
            return items.data();
        }
        int64_t* end() {
            return items.data() + items.size();
        }
        void push_back(int64_t&& e) {
            items.push_back(e);
        }
        void clear() {
            items.clear();
        }
    };

    // The record read: dead once destroyed
    struct marked {
        uint64_t magic = Alive;

        marked() = default;
        marked(const marked&) = default;
        marked& operator=(const marked&) = default;
        ~marked() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        bool alive() const noexcept {
            if (magic != Alive) {
                ++hs.dead;
                return false;
            }
            return true;
        }
    };

    struct trec : marked {
        ctext name;
        int64_t tail = 0;
    };

    struct srec : marked {
        cseq items;
        int64_t tail = 0;
    };

    void set_name(trec& r, ctext v) {
        if (r.alive()) {
            r.name = std::move(v);
        }
    }

    void set_items(srec& r, cseq v) {
        if (r.alive()) {
            r.items = std::move(v);
        }
    }

    // ------------------------------------------------------------ the holders

    template<class E>
    struct box {
        E r;
    };

    enum class holder : uint8_t { optional1, optional2, vector };

    const char* holder_name(holder h) {
        return h == holder::optional1 ? "optional one level up" : h == holder::optional2 ? "optional two levels up" : "element of a vector";
    }

    template<class E>
    struct r_opt1 {
        int64_t tag = 0;
        std::optional<E> o;
    };

    template<class E>
    struct r_opt2 {
        int64_t tag = 0;
        std::optional<box<E>> b;
    };

    template<class E>
    struct r_vec {
        int64_t tag = 0;
        sgcl::vector<E> v;
    };

    template<class R>
    void empty_holder(void* p) {
        R& r = *static_cast<R*>(p);
        if constexpr (requires { r.o.reset(); }) {
            r.o.reset();
        } else if constexpr (requires { r.b.reset(); }) {
            r.b.reset();
        } else {
            // the vector grown: its buffer moved, the old elements destroyed
            r.v.resize(r.v.size() + 4096);
        }
    }

    // the tag read first, through a setter that is given the value being
    // read and keeps it (the program's code given its parent earlier)
    template<class R>
    void set_tag(R& r, int64_t v) {
        r.tag = v;
        hs.root = &r;
        hs.empty = &empty_holder<R>;
    }

    // What the record's checked field reads through: a text's to_text (a
    // length, a pattern, a list of values) or a sequence's size() (a count)
    enum class check : uint8_t { length, pattern, one_of, count };

    const char* check_name(check c) {
        return c == check::length ? "length" : c == check::pattern ? "pattern" : c == check::one_of ? "one_of" : "count";
    }

    field_options options_of(check c) {
        field_options o;
        if (c == check::length || c == check::count) {
            o.min_length = 1;
        } else if (c == check::pattern) {
            o.pattern = string("^[a-z]+$");
        } else {
            o.one_of.push_back(string("abc"));
        }
        return o;
    }

    // the checked field through its setter (true) or read in place
    mapper<trec> trec_mapper(check c, bool setter) {
        if (setter) {
            return mapper<trec>({{"name", set_name, [](const trec& r) { return r.name; }, options_of(c)}, {"tail", &trec::tail, &trec::tail}});
        }
        return mapper<trec>({{"name", &trec::name, &trec::name, options_of(c)}, {"tail", &trec::tail, &trec::tail}});
    }

    mapper<srec> srec_mapper(bool setter) {
        if (setter) {
            return mapper<srec>({{"items", set_items, [](const srec& r) { return r.items; }, options_of(check::count)}, {"tail", &srec::tail, &srec::tail}});
        }
        return mapper<srec>({{"items", &srec::items, &srec::items, options_of(check::count)}, {"tail", &srec::tail, &srec::tail}});
    }

    template<class R, class E>
    mapper<R> root_mapper(const mapper<E>& inner) {
        if constexpr (requires(R r) { r.o; }) {
            return mapper<R>({{"tag", set_tag<R>, [](const R& r) { return r.tag; }}, {"o", &R::o, &R::o, inner}});
        } else if constexpr (requires(R r) { r.b; }) {
            const mapper<box<E>> bm({{"r", &box<E>::r, &box<E>::r, inner}});
            return mapper<R>({{"tag", set_tag<R>, [](const R& r) { return r.tag; }}, {"b", &R::b, &R::b, bm}});
        } else {
            return mapper<R>({{"tag", set_tag<R>, [](const R& r) { return r.tag; }}, {"v", &R::v, &R::v, inner}});
        }
    }

    // The text read: the record's value is valid under every check
    std::string record_text(bool sequence, size_t i) {
        const std::string tail = std::to_string(5000 + i);
        return sequence ? R"({"items":[1,2,3],"tail":)" + tail + "}" : R"({"name":"abc","tail":)" + tail + "}";
    }

    std::string root_text(holder h, bool sequence) {
        if (h == holder::optional1) {
            return R"({"tag":3,"o":)" + record_text(sequence, 0) + "}";
        }
        if (h == holder::optional2) {
            return R"({"tag":3,"b":{"r":)" + record_text(sequence, 0) + "}}";
        }
        std::string t = R"({"tag":3,"v":[)";
        for (size_t i = 0; i < Count; ++i) {
            t += (i ? "," : "") + record_text(sequence, i);
        }
        return t + "]}";
    }

    enum class reader : uint8_t { parse, as };

    struct outcome {
        int dead = 0;
        int fired = 0;
        bool ok = false;      // read without an error
        bool logic = false;   // the gone holder's std::logic_error
        bool other = false;   // another exception
        std::string what;
    };

    // One read; the check's call that fires is the n-th of the read (n
    // counted by a read that fires nothing: the last for a count, whose
    // check is the read's last size(); the element's own for a vector)
    template<class R, class E>
    outcome run(reader w, holder h, const mapper<E>& inner, bool sequence, int64_t element) {
        outcome o;
        off_frame([&] {
            const std::string text = root_text(h, sequence);
            const json doc = value_of(json::parse(string_view(text)));
            const mapper<R> m = root_mapper<R, E>(inner);
            auto read = [&] {
                if (w == reader::parse) {
                    auto r = json::parse(string_view(text), m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                } else {
                    auto r = doc.as(m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                }
            };
            // a read that fires nothing counts the calls: each record's
            // check makes the same number of them
            hs = state{};
            read();
            const int calls = sequence ? hs.size_calls : hs.text_calls;
            const int records = h == holder::vector ? int(Count) : 1;
            const int each = calls / records;
            o = outcome{};
            hs = state{};
            const int at = each * int(element + 1);
            if (sequence) {
                hs.size_fire_at = at;
            } else {
                hs.text_fire_at = at;
            }
            hs.armed = calls > 0;
            try {
                read();
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            o.dead = hs.dead;
            o.fired = hs.fired;
            hs = state{};
        });
        collector::force_collect(true);
        return o;
    }

    template<class E>
    outcome run_holder(reader w, holder h, const mapper<E>& inner, bool sequence, int64_t element) {
        switch (h) {
            case holder::optional1:
                return run<r_opt1<E>, E>(w, h, inner, sequence, element);
            case holder::optional2:
                return run<r_opt2<E>, E>(w, h, inner, sequence, element);
            default:
                return run<r_vec<E>, E>(w, h, inner, sequence, element);
        }
    }

    // What a case in an optional asks: the holder emptied by the check's
    // code, no setter given the destroyed record, the read ended by the
    // gone holder's std::logic_error
    bool gone(const outcome& o) {
        return o.fired == 1 && o.dead == 0 && o.logic && !o.other;
    }

    // What a case in a vector asks: the vector grown under the check, the
    // record read apart and added whole, the read whole
    bool apart(const outcome& o) {
        return o.fired == 1 && o.dead == 0 && o.ok && !o.logic && !o.other;
    }

    void report(const std::string& name, const outcome& o) {
        std::fprintf(stderr, "CONSTRAINT %s: fired %d dead %d ok %d logic %d other %d %s\n", name.c_str(), o.fired, o.dead, int(o.ok), int(o.logic), int(o.other), o.what.substr(0, 160).c_str());
    }

    constexpr reader Readers[] = {reader::parse, reader::as};

    // walks × readers × entry forms × elements, for one holder and check
    template<class E>
    size_t cases(holder h, check c) {
        size_t n = 0;
        const bool sequence = c == check::count;
        for (bool frames : {false, true}) {
            walks_by_frames hook(frames);
            for (reader w : Readers) {
                for (bool setter : {true, false}) {
                    const auto inner = [&] {
                        if constexpr (std::is_same_v<E, srec>) {
                            return srec_mapper(setter);
                        } else {
                            return trec_mapper(c, setter);
                        }
                    }();
                    for (int64_t e : {int64_t(0), int64_t(Count) - 1}) {
                        if (h != holder::vector && e != 0) {
                            continue;
                        }
                        const std::string name = std::string(w == reader::parse ? "json::parse" : "json::as") + (frames ? " frames " : " calls ") + holder_name(h) + " " + check_name(c) + (setter ? " through a setter" : " in place") + " element " + std::to_string(e);
                        const outcome o = run_holder<E>(w, h, inner, sequence, e);
                        report(name, o);
                        if (h == holder::vector) {
                            EXPECT_TRUE(apart(o)) << name << ": fired " << o.fired << " dead " << o.dead << " ok " << o.ok << " logic " << o.logic << " " << o.what;
                        } else {
                            EXPECT_TRUE(gone(o)) << name << ": fired " << o.fired << " dead " << o.dead << " ok " << o.ok << " logic " << o.logic << " " << o.what;
                        }
                        ++n;
                    }
                }
            }
        }
        return n;
    }
}

// A text's check (its length, its pattern, its list of values) reads it
// through its to_text, which empties the optional holding the record: the
// setter is never given the destroyed record, the read ends in
// std::logic_error
TEST(ConstraintPlaces, ATextsCheckThatEmptiesTheHolderEndsTheRead) {
    using namespace constraint_places;
    size_t n = 0;
    for (check c : {check::length, check::pattern, check::one_of}) {
        n += cases<trec>(holder::optional1, c);
        n += cases<trec>(holder::optional2, c);
    }
    EXPECT_EQ(n, 3u * 2 * 2 * 2 * 2);
}

// A count of a program's sequence (its size()) that empties the optional
// holding the record: likewise
TEST(ConstraintPlaces, AProgramsCountThatEmptiesTheHolderEndsTheRead) {
    using namespace constraint_places;
    size_t n = cases<srec>(holder::optional1, check::count);
    n += cases<srec>(holder::optional2, check::count);
    EXPECT_EQ(n, 2u * 2 * 2 * 2);
}

// A record that is an element of a vector is read apart (core's
// read_elements) and added whole: the vector grown under its check moves no
// record being read
TEST(ConstraintPlaces, AVectorsElementIsReadApartFromTheVector) {
    using namespace constraint_places;
    size_t n = 0;
    for (check c : {check::length, check::pattern}) {
        n += cases<trec>(holder::vector, c);
    }
    n += cases<srec>(holder::vector, check::count);
    EXPECT_EQ(n, 3u * 2 * 2 * 2 * 2);
}

namespace constraint_places {
    // A scalar read through its representations (a length in points or in
    // inches): entries of a view with constraints, which no walk checks (DESIGN
    // 1493 point 6: a representation's value alone, as parse<T> reads it; the
    // pages say so, package 1543). The guard that the calls and the frames
    // agree and that nothing is refused for the representation's constraint
    struct lrec {
        double len = 0;
    };

    mapper<lrec> lrec_mapper() {
        const mapper<double> length({{"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }, field_options{.min = 0, .max = 1000}},
                                     {"in", [](double& v, double x) { v = x * 72; }, field_options{.min = 0}}});
        return mapper<lrec>({{"len", &lrec::len, &lrec::len, length}});
    }

    std::string representation_outcome(reader w, const std::string& text) {
        const mapper<lrec> m = lrec_mapper();
        auto show = [](const auto& r) {
            if (!r) {
                return "error " + std::to_string(int(r.error().code())) + " " + std::string(r.error().path().as_string_view()) + ": " + std::string(r.error().message().as_string_view());
            }
            return "ok " + std::to_string(r->len);
        };
        if (w == reader::parse) {
            return show(json::parse(string_view(text), m));
        }
        const json doc = value_of(json::parse(string_view(text)));
        return show(doc.as(m));
    }
}

// A representation's constraint: both walks, both readers, give one answer,
// and none refuses a value outside the representation's constraint
TEST(ConstraintPlaces, ARepresentationsConstraintIsCheckedByNeitherWalk) {
    using namespace constraint_places;
    const char* const rows[] = {
        R"({"len":{"pt":-5}})",    // below pt's min
        R"({"len":{"pt":5000}})",  // above pt's max
        R"({"len":{"in":-1}})",    // below in's min
        R"({"len":{"pt":5}})",
        R"({"len":{"in":2}})",
        R"({"len":7})",
    };
    for (const char* text : rows) {
        for (reader w : Readers) {
            std::string calls;
            std::string frames;
            {
                walks_by_frames hook(false);
                calls = representation_outcome(w, text);
            }
            {
                walks_by_frames hook(true);
                frames = representation_outcome(w, text);
            }
            const std::string name = std::string(w == reader::parse ? "json::parse " : "json::as ") + text;
            std::fprintf(stderr, "REPRESENTATION %s: calls %s | frames %s\n", name.c_str(), calls.c_str(), frames.c_str());
            EXPECT_EQ(calls, frames) << name;
            EXPECT_EQ(calls.rfind("ok ", 0), 0u) << name << ": " << calls;
        }
    }
}

namespace constraint_places {
    // A field whose check holds for an empty value (at most 8 code points or
    // elements, none at least)
    field_options at_most8() {
        field_options o;
        o.max_length = 8;
        return o;
    }

    // A field read in place from JSON null: core's clear, which the readers
    // do not count (entry 1528's stated limit), then its check calling the
    // program's code; the next member through a setter that counts a
    // destroyed record (the review of round 0, its D1 a)
    struct nrec : marked {
        ctext name;
        int64_t tail = 0;
    };

    void set_ntail(nrec& r, int64_t v) {
        if (r.alive()) {
            r.tail = v;
        }
    }

    struct nsrec : marked {
        cseq items;
        int64_t tail = 0;
    };

    void set_nstail(nsrec& r, int64_t v) {
        if (r.alive()) {
            r.tail = v;
        }
    }

    // A record read in place, an element of a program's own container that
    // lies in an optional: the record's check empties the optional, and the
    // container's push_back counts a call on itself destroyed (the review's
    // D1 b)
    struct nrec2 {
        ctext name;
        int64_t tail = 0;
    };

    struct ocont {
        using value_type = nrec2;
        uint64_t magic = Alive;
        sgcl::vector<nrec2> items;

        ocont() = default;
        ocont(const ocont&) = default;
        ocont& operator=(const ocont&) = default;
        ~ocont() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        size_t size() const {
            return items.size();
        }
        const nrec2* begin() const {
            return items.data();
        }
        const nrec2* end() const {
            return items.data() + items.size();
        }
        nrec2* begin() {
            return items.data();
        }
        nrec2* end() {
            return items.data() + items.size();
        }
        void push_back(nrec2&& e) {
            if (magic != Alive) {
                ++hs.dead;
                return;
            }
            items.push_back(std::move(e));
        }
        void clear() {
            if (magic != Alive) {
                ++hs.dead;
                return;
            }
            items.clear();
        }
    };

    struct r_ocont {
        int64_t tag = 0;
        std::optional<ocont> ov;
    };

    void set_ocont_tag(r_ocont& r, int64_t v) {
        r.tag = v;
        hs.root = &r;
        hs.empty = [](void* p) { static_cast<r_ocont*>(p)->ov.reset(); };
    }

    // One read of text through m, the check's first call of the program's
    // code firing
    template<class R>
    outcome run_text(reader w, const mapper<R>& m, const std::string& text, bool sequence) {
        outcome o;
        off_frame([&] {
            const json doc = value_of(json::parse(string_view(text)));
            hs = state{};
            if (sequence) {
                hs.size_fire_at = 1;
            } else {
                hs.text_fire_at = 1;
            }
            hs.armed = true;
            try {
                if (w == reader::parse) {
                    auto r = json::parse(string_view(text), m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                } else {
                    auto r = doc.as(m);
                    o.ok = r.has_value();
                    o.what = r ? std::string() : std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& x) {
                o.logic = true;
                o.what = x.what();
            } catch (const std::exception& x) {
                o.other = true;
                o.what = x.what();
            }
            o.dead = hs.dead;
            o.fired = hs.fired;
            hs = state{};
        });
        collector::force_collect(true);
        return o;
    }

    struct prec {
        string s;
    };
}

// A field read in place from null, its check (a text's to_text, a program
// sequence's size()) emptying the optional holding the record, the next
// member through a setter: the setter is never given the destroyed record.
// On 2c4a424fe every case gave the setter the destroyed record (the null's
// clear counted no run, so the record was not asked again)
TEST(ConstraintPlaces, AFieldReadInPlaceFromNullThenItsCheckEmptiesTheHolder) {
    using namespace constraint_places;
    size_t n = 0;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (reader w : Readers) {
            const std::string how = std::string(frames ? "frames " : "calls ") + (w == reader::parse ? "json::parse" : "json::as");
            {
                const mapper<nrec> inner({{"name", &nrec::name, &nrec::name, at_most8()}, {"tail", set_ntail, [](const nrec& r) { return r.tail; }}});
                const mapper<r_opt1<nrec>> m = root_mapper<r_opt1<nrec>, nrec>(inner);
                const outcome o = run_text(w, m, R"({"tag":3,"o":{"name":null,"tail":5}})", false);
                report("text null in place " + how, o);
                EXPECT_TRUE(gone(o)) << how << ": fired " << o.fired << " dead " << o.dead << " " << o.what;
                ++n;
            }
            {
                const mapper<nsrec> inner({{"items", &nsrec::items, &nsrec::items, at_most8()}, {"tail", set_nstail, [](const nsrec& r) { return r.tail; }}});
                const mapper<r_opt1<nsrec>> m = root_mapper<r_opt1<nsrec>, nsrec>(inner);
                const outcome o = run_text(w, m, R"({"tag":3,"o":{"items":null,"tail":5}})", true);
                report("count null in place " + how, o);
                EXPECT_TRUE(gone(o)) << how << ": fired " << o.fired << " dead " << o.dead << " " << o.what;
                ++n;
            }
        }
    }
    EXPECT_EQ(n, 8u);
}

// A record, an element of a program's container lying in an optional, whose
// check empties that optional: the container is never asked again (its
// push_back on itself destroyed). On 2c4a424fe the null case gave core's
// push_back the destroyed container; a text value's from_text had counted a
// run already
TEST(ConstraintPlaces, AProgramsContainerInAnOptionalEmptiedByItsElementsCheck) {
    using namespace constraint_places;
    size_t n = 0;
    for (bool frames : {false, true}) {
        walks_by_frames hook(frames);
        for (reader w : Readers) {
            const mapper<nrec2> inner({{"name", &nrec2::name, &nrec2::name, at_most8()}, {"tail", &nrec2::tail, &nrec2::tail}});
            const mapper<r_ocont> m({{"tag", set_ocont_tag, [](const r_ocont& r) { return r.tag; }}, {"ov", &r_ocont::ov, &r_ocont::ov, inner}});
            for (const char* text : {R"({"tag":3,"ov":[{"name":null,"tail":5}]})", R"({"tag":3,"ov":[{"name":"ab","tail":5}]})"}) {
                const std::string how = std::string(frames ? "frames " : "calls ") + (w == reader::parse ? "json::parse " : "json::as ") + text;
                const outcome o = run_text(w, m, text, false);
                report("program container in an optional " + how, o);
                EXPECT_TRUE(gone(o)) << how << ": fired " << o.fired << " dead " << o.dead << " " << o.what;
                ++n;
            }
        }
    }
    EXPECT_EQ(n, 8u);
}

// The compiled pattern is found by the pattern's text. One address holding
// two patterns one after the other (a buffer of the test's own, so the
// address comes back for certain): each finds its own regex. On 2c4a424fe
// the cache was keyed by the address and gave the first pattern's regex to
// the second
TEST(ConstraintPlaces, APatternIsFoundByItsTextNotByItsAddress) {
    using namespace constraint_places;
    off_frame([] {
        char buf[16];
        std::strcpy(buf, "^a+$");
        const auto& a = sgcl::encoding::detail::constraint_pattern(buf);
        ASSERT_TRUE(a.has_value());
        EXPECT_TRUE(a->contains(string("aaa")));
        EXPECT_FALSE(a->contains(string("bbb")));
        std::strcpy(buf, "^b+$");
        const auto& b = sgcl::encoding::detail::constraint_pattern(buf);
        ASSERT_TRUE(b.has_value());
        EXPECT_TRUE(b->contains(string("bbb")));
        EXPECT_FALSE(b->contains(string("aaa")));
    });
    // and through mappers made and dropped one after another, whose patterns
    // are copies freed with them (the review's probe): over 400 rounds the
    // allocator gave a freed pattern's address to the next one often enough
    // that about half the 1200 reads were wrong on the old code (597 in the
    // run of DESIGN 1543's second round); none may read a stale regex. The
    // buffer above makes the reuse certain; these rounds depend on the
    // allocator and only add the mapper's own path
    int wrong = 0;
    int reads = 0;
    for (int k = 0; k < 400; ++k) {
        off_frame([&] {
            const bool a = k % 2 == 0;
            field_options o;
            o.pattern = string(a ? "^a+$" : "^b+$");
            const mapper<prec> m({{"s", &prec::s, &prec::s, o}});
            const std::string own = a ? R"({"s":"aaa"})" : R"({"s":"bbb"})";
            const std::string other = a ? R"({"s":"bbb"})" : R"({"s":"aaa"})";
            auto r1 = json::parse(string_view(own), m);
            auto r2 = json::parse(string_view(other), m);
            const json e1 = value_of(json::parse(string_view(own)));
            auto r3 = e1.as(m);
            wrong += !r1.has_value();
            wrong += r2.has_value();
            wrong += !r3.has_value();
            reads += 3;
        });
        collector::force_collect(true);
    }
    std::fprintf(stderr, "PATTERN mappers one after another: wrong %d of %d\n", wrong, reads);
    EXPECT_EQ(wrong, 0);
}
