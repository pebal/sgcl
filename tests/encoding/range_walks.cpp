//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A sgcl::range over an iterator of the program's, a field of a record, in
// the writers and the graph tools under a view (DESIGN 1653, #82). Its
// iteration is the program's code, so core answers own_iteration false for
// it, and it is walked as a range of the program's own. On 5423c4ce3 it
// answered true with no element held, the marks of a node container of
// std's, and was taken for one: its elements were copied first, by a copier
// for what std's containers hold (numbers, texts, optionals, pairs, arrays,
// vectors) that looked into the first element after the iteration had ended
// (a temporary, where the iterator gives values: a destroyed object read),
// copied records under no view (a record read through the call's view alone
// was refused) and pointers with their objects (an object reached twice was
// two). The expected results are those of a sgcl::vector of the same
// elements, whose walks are its own.
#include <tests/encoding/common.h>
#include <tests/types.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/range.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/detail/typed_walks.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace range_walks {
    using sgcl::mapper_view;
    using sgcl::vector;

    // A forward iterator of the program's: Ref const E& or, by value, E
    template<class E, class Ref>
    struct iter {
        using iterator_category = std::forward_iterator_tag;
        using value_type = E;
        using difference_type = std::ptrdiff_t;
        using pointer = const E*;
        using reference = Ref;

        const E* p = nullptr;

        iter() = default;
        explicit iter(const E* q) : p(q) {
        }
        // what core's reading forms ask of a range's iterator (never run here)
        template<class M>
        iter(std::move_iterator<M> m) : p(std::addressof(*m.base())) {
        }

        Ref operator*() const {
            return *p;
        }
        iter& operator++() {
            ++p;
            return *this;
        }
        iter operator++(int) {
            iter t = *this;
            ++p;
            return t;
        }
        friend bool operator==(const iter& a, const iter& b) {
            return a.p == b.p;
        }
    };

    template<class E>
    using by_ref = sgcl::range<iter<E, const E&>>;
    template<class E>
    using by_value = sgcl::range<iter<E, const E>>;

    template<class R, class E>
    R over(const vector<E>& v) {
        if constexpr (std::is_same_v<R, vector<E>>) {
            return v;
        } else {
            using It = decltype(std::declval<const R&>().begin());
            return R(It(v.data()), It(v.data() + v.size()));
        }
    }

    struct sub {
        int32_t s = 3;

        void describe(field_list& f) {
            f.add("s", s);
        }
    };

    template<class R>
    struct bag {
        R r;
        tracked_ptr<sub> also;

        void describe(field_list& f) {
            f.add("r", r);
            f.add("also", also);
        }
    };

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // What each writer and tool gives of a, one text a line; b an equal value
    template<class R, class V>
    std::string all_of(const bag<R>& a, const bag<R>& b, const V& view) {
        auto guarded = [](const char* name, auto f) {
            std::string s;
            try {
                s = f();
            } catch (const std::exception& e) {
                s = std::string("threw ") + e.what();
            }
            return std::string(name) + ": " + s + "\n";
        };
        std::string s;
        s += guarded("json", [&] { return text(json::stringify(a, view).value()); });
        s += guarded("cbor", [&] {
            const auto bytes = cbor::encode(a, view).value();
            return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        });
        s += guarded("debug_string", [&] {
            const std::string t = text(debug_string(a, view));
            return t.substr(t.find('{'));   // after the record's type
        });
        s += guarded("deep_equal", [&] { return std::to_string(deep_equal(a, b, view)); });
        s += guarded("deep_hash", [&] { return std::to_string(deep_hash(a, view) == deep_hash(b, view)); });
        s += guarded("diff_fields", [&] { return std::to_string(diff_fields(a, b, view).size()); });
        s += guarded("validate", [&] { return std::to_string(validate(a, view).size()); });
        return s;
    }

    // The walks by frames and by kept places while one lives
    struct by_frames {
        explicit by_frames(bool on) {
            sgcl::encoding::detail::typed_walks_by_frames = on;
            sgcl::encoding::detail::graph_walks_by_places = on;
        }
        ~by_frames() {
            sgcl::encoding::detail::typed_walks_by_frames = false;
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
    };

    template<class R, class E, class V>
    void as_a_vector(const char* name, const vector<E>& v, const tracked_ptr<sub>& also, const V& view) {
        for (bool frames : {false, true}) {
            const by_frames hook(frames);
            const bag<R> a{over<R>(v), also}, b{over<R>(v), also};
            const bag<vector<E>> c{v, also}, d{v, also};
            EXPECT_EQ(all_of(a, b, view), all_of(c, d, view)) << name << (frames ? ", by frames" : "");
        }
    }
}

TEST(RangeWalks, ARangeIsWalkedByTheProgramsIteration) {
    using namespace range_walks;
    using sgcl::detail::value_ops;
    EXPECT_FALSE(value_ops<by_ref<std::string>>()->own_iteration);
    EXPECT_FALSE(value_ops<by_value<std::string>>()->own_iteration);
    EXPECT_TRUE(value_ops<vector<std::string>>()->own_iteration);
}

// A record with no describe, read through the call's view alone
namespace range_walks {
    struct item {
        int64_t id = 0;

        bool operator==(const item&) const = default;
    };
}

TEST(RangeWalks, RecordsThroughTheCallsView) {
    using namespace range_walks;
    const vector<item> v{item{0}, item{1}, item{2}};
    const mapper_view<item> view({{"id", &item::id}});
    as_a_vector<by_ref<item>>("by reference", v, nullptr, view);
    const bag<by_ref<item>> a{over<by_ref<item>>(v), nullptr};
    const std::string t = text(debug_string(a, view));
    EXPECT_EQ(t.substr(t.find('{')), "{r: [{id: 0}, {id: 1}, {id: 2}], also: null}");
}

// Pointers under a view of a text: one object reached twice, and beside
TEST(RangeWalks, PointersKeepTheirObjects) {
    using namespace range_walks;
    const tracked_ptr<sub> shared = make_tracked<sub>();
    const vector<tracked_ptr<sub>> v{shared, make_tracked<sub>(), shared};
    const mapper_view<std::string> view([](const std::string& s) { return int64_t(s.size()); });
    as_a_vector<by_ref<tracked_ptr<sub>>>("by reference", v, shared, view);
    const bag<by_ref<tracked_ptr<sub>>> a{over<by_ref<tracked_ptr<sub>>>(v), shared};
    const std::string t = text(debug_string(a, view));
    EXPECT_EQ(t.substr(t.find('{')), "{r: [#1={s: 3}, {s: 3}, #1#], also: #1#}");
}

// An iterator that gives each element by value, the element a sequence that
// marks itself when it is destroyed: none of its calls after that
namespace range_walks {
    int destroyed_read = 0;

    struct marked {
        using value_type = std::string;

        static constexpr uint64_t Alive = 0xA11CE;

        uint64_t mark = Alive;
        std::vector<std::string> v;

        marked() = default;
        explicit marked(std::vector<std::string> x) : v(std::move(x)) {
        }
        marked(const marked& o) : v(o.read()) {
        }
        marked& operator=(const marked& o) {
            v = o.read();
            return *this;
        }
        ~marked() {
            *static_cast<volatile uint64_t*>(&mark) = 0;
        }

        // the elements, none of a destroyed one, which is counted
        const std::vector<std::string>& read() const {
            static const std::vector<std::string> none;
            if (*static_cast<const volatile uint64_t*>(&mark) != Alive) {
                ++destroyed_read;
                return none;
            }
            return v;
        }
        size_t size() const {
            return read().size();
        }
        const std::string* begin() const {
            return read().data();
        }
        const std::string* end() const {
            return read().data() + read().size();
        }
        void push_back(std::string&& s) {
            v.push_back(std::move(s));
        }
        void clear() {
            v.clear();
        }
    };
}

TEST(RangeWalks, NoElementReadAfterItsStep) {
    using namespace range_walks;
    vector<marked> v;
    v.push_back(marked({"a text past the small buffer of a string", "b"}));
    v.push_back(marked(std::vector<std::string>{"c"}));
    const mapper_view<std::string> view([](const std::string& s) { return int64_t(s.size()); });
    destroyed_read = 0;
    as_a_vector<by_value<marked>>("by value", v, nullptr, view);
    EXPECT_EQ(destroyed_read, 0);
    as_a_vector<by_ref<marked>>("by reference", v, nullptr, view);
    EXPECT_EQ(destroyed_read, 0);
}

// Texts and what holds them under a value form of the text
TEST(RangeWalks, TextsUnderAForm) {
    using namespace range_walks;
    const mapper_view<std::string> view([](const std::string& s) { return int64_t(s.size()); });
    as_a_vector<by_ref<std::string>>("texts", vector<std::string>{"1", "22", "333"}, nullptr, view);
    using O = std::optional<std::string>;
    as_a_vector<by_ref<O>>("optionals", vector<O>{O("1"), O(), O("22")}, nullptr, view);
    as_a_vector<by_value<O>>("optionals by value", vector<O>{O(), O("1"), O("22")}, nullptr, view);
    using P = std::pair<std::string, int32_t>;
    as_a_vector<by_ref<P>>("pairs", vector<P>{P("1", 1), P("22", 2)}, nullptr, view);
    using W = std::vector<std::string>;
    as_a_vector<by_value<W>>("vectors by value", vector<W>{W{"1", "22"}, W{}}, nullptr, view);
}
