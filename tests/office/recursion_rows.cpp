//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The recursions of office the rules lint's G2 listed (package 1214, DESIGN
// 545, 546). A record batch's walks over the program's type (record_batch::of
// and rows_as) call themselves a level of the type, 32 levels at most
// (arrow_typed.cpp's MaxDepth, past it type_mismatch), whatever the batch:
// each at 32 levels on a thread of exactly 128 KB (tests/common/small_stack.h),
// through lists, fixed arrays and maps of records, and through records; a
// batch nested deeper than the type takes, made by pyarrow, refused there. A
// record's optional of an optional, set from a cell and written to one, is
// unwrapped by a loop now.
#include <tests/office/common.h>
#include <tests/common/small_stack.h>

#include <array>
#include <string>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    constexpr size_t Small = 128 * 1024;

    // A list of records a level: deep_list<N> as a row is a list at level 1,
    // its records at 2, ..., deep_list<0>'s list of int64 at 2N + 1 and its
    // numbers at 2N + 2: N = 15 is 32 levels, the most a batch's type takes
    template<int N>
    struct deep_list {
        sgcl::vector<deep_list<N - 1>> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }
    };

    template<>
    struct deep_list<0> {
        sgcl::vector<int64_t> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }
    };

    // The same through fixed arrays of one element (fixed_size_list)
    template<int N>
    struct deep_fixed {
        std::array<deep_fixed<N - 1>, 1> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }
    };

    template<>
    struct deep_fixed<0> {
        std::array<int64_t, 1> items{};

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }
    };

    // The same through maps of text to records (map)
    template<int N>
    struct deep_map {
        sgcl::map<sgcl::string, deep_map<N - 1>> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }
    };

    template<>
    struct deep_map<0> {
        sgcl::map<sgcl::string, int64_t> items;

        void describe(sgcl::field_list& f) {
            f.add("items", items);
        }
    };

    // Records in records (struct_): deep_record<N> as an entry at level 1 is
    // a record there, deep_record<0> at N + 1 and its number at N + 2
    template<int N>
    struct deep_record {
        deep_record<N - 1> inner;

        void describe(sgcl::field_list& f) {
            f.add("inner", inner);
        }
    };

    template<>
    struct deep_record<0> {
        int64_t v = 0;

        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    // an optional chain of records: a row whose chain is null appends a
    // null to every column of it, a call a level of the column
    template<int N>
    struct records_row {
        sgcl::optional<deep_record<N>> r;

        void describe(sgcl::field_list& f) {
            f.add("r", r);
        }
    };

    template<template<int> class D, int N>
    D<N> chain(int64_t bottom) {
        D<N> d;
        if constexpr (N == 0) {
            if constexpr (std::is_same_v<D<0>, deep_map<0>>) {
                d.items.insert_or_assign(sgcl::string("k"), bottom);
            } else if constexpr (std::is_same_v<D<0>, deep_fixed<0>>) {
                d.items[0] = bottom;
            } else {
                d.items.push_back(bottom);
            }
        } else {
            if constexpr (std::is_same_v<D<N>, deep_map<N>>) {
                d.items.insert_or_assign(sgcl::string("k"), chain<D, N - 1>(bottom));
            } else if constexpr (std::is_same_v<D<N>, deep_fixed<N>>) {
                d.items[0] = chain<D, N - 1>(bottom);
            } else {
                d.items.push_back(chain<D, N - 1>(bottom));
            }
        }
        return d;
    }

    // The number at the bottom of a chain of one element a level, or -1
    template<template<int> class D, int N>
    int64_t bottom_of(const D<N>& d) {
        if (d.items.size() != 1) {
            return -1;
        }
        const auto& one = *d.items.begin();
        if constexpr (std::is_same_v<D<N>, deep_map<N>>) {
            if (one.first != "k") {
                return -1;
            }
            if constexpr (N == 0) {
                return one.second;
            } else {
                return bottom_of<D, N - 1>(one.second);
            }
        } else if constexpr (N == 0) {
            return one;
        } else {
            return bottom_of<D, N - 1>(one);
        }
    }

    template<int N>
    int64_t& bottom_ref(deep_record<N>& d) {
        if constexpr (N == 0) {
            return d.v;
        } else {
            return bottom_ref<N - 1>(d.inner);
        }
    }

    template<int N>
    int64_t bottom_of_record(const deep_record<N>& d) {
        if constexpr (N == 0) {
            return d.v;
        } else {
            return bottom_of_record<N - 1>(d.inner);
        }
    }

    // A batch of one row of the chain made and read back as the type, on
    // 128 KB: the number at the bottom, or the error's text
    template<template<int> class D, int N>
    std::string round_trip() {
        std::string out;
        small_stack::on_stack([&] {
            sgcl::vector<D<N>> rows;
            rows.push_back(chain<D, N>(42));
            auto b = office::record_batch::of(rows);
            if (!b) {
                out = "of: " + std::string(b.error().message().as_string_view());
                return;
            }
            for (auto& r : b->template rows_as<D<N>>()) {
                out = r ? std::to_string(bottom_of<D, N>(*r)) : "rows_as: " + std::string(r.error().message().as_string_view());
            }
        }, Small);
        return out;
    }

    bool refused_past_32(const std::string& s) {
        return s.rfind("of: ", 0) == 0 && s.find("nested past 32 levels") != std::string::npos;
    }
}

// A map whose values hold a container: of probes the value inside the
// map's read and shapes it there. It kept a pointer to the value past that
// call before (package 1214), to a value moved into the map and a stack
// frame gone, and a map of records holding maps crashed in its probe
TEST(OfficeRecursionRows, MapOfRecordsHoldingContainers) {
    sgcl::vector<deep_map<2>> rows(2);
    rows[1] = chain<deep_map, 2>(42);
    auto b = office::record_batch::of(rows);
    ASSERT_TRUE(b) << b.error().message();
    ASSERT_EQ(b->schema().size(), 1u);
    EXPECT_EQ(b->schema()[0].type, office::arrow_type::map);
    std::vector<int64_t> got;
    for (auto& r : b->rows_as<deep_map<2>>()) {
        ASSERT_TRUE(r) << r.error().message();
        got.push_back(r->items.empty() ? 0 : bottom_of<deep_map, 2>(*r));
    }
    EXPECT_EQ(got, (std::vector<int64_t>{0, 42}));
    sgcl::vector<deep_list<2>> lists(1);
    lists[0] = chain<deep_list, 2>(7);
    auto l = office::record_batch::of(lists);
    ASSERT_TRUE(l) << l.error().message();
    for (auto& r : l->rows_as<deep_list<2>>()) {
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ((bottom_of<deep_list, 2>(*r)), 7);
    }
}

// 32 levels of lists, fixed arrays and maps of records: made and read back
// on 128 KB; 34 (the next the chain has): refused by of, type_mismatch
TEST(OfficeRecursionRows, BatchOfAndRowsAsOnASmallStack) {
    EXPECT_EQ((round_trip<deep_list, 15>()), "42");
    EXPECT_EQ((round_trip<deep_fixed, 15>()), "42");
    EXPECT_EQ((round_trip<deep_map, 15>()), "42");
    EXPECT_PRED1(refused_past_32, (round_trip<deep_list, 16>()));
    EXPECT_PRED1(refused_past_32, (round_trip<deep_fixed, 16>()));
    EXPECT_PRED1(refused_past_32, (round_trip<deep_map, 16>()));
    sgcl::vector<deep_list<16>> rows;
    rows.push_back(chain<deep_list, 16>(42));
    auto b = office::record_batch::of(rows);
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().why(), office::error::reason::type_mismatch);
}

// Records in records 32 levels deep, behind an optional: a null row appends
// a null to each of the chain's 32 columns, a call a level; the null and a
// value read back as they were, on 128 KB. One record more is refused
TEST(OfficeRecursionRows, NullRecordChainOnASmallStack) {
    std::string got, past;
    small_stack::on_stack([&] {
        sgcl::vector<records_row<30>> rows(2);
        rows[1].r.emplace();
        bottom_ref<30>(*rows[1].r) = 7;
        auto b = office::record_batch::of(rows);
        if (!b) {
            got = "of: " + std::string(b.error().message().as_string_view());
            return;
        }
        for (auto& r : b->rows_as<records_row<30>>()) {
            if (!r) {
                got += "rows_as: " + std::string(r.error().message().as_string_view());
            } else {
                got += r->r ? std::to_string(bottom_of_record<30>(*r->r)) : std::string("null");
                got += ";";
            }
        }
        sgcl::vector<records_row<31>> deeper(1);
        auto d = office::record_batch::of(deeper);
        past = d ? std::string("made") : "of: " + std::string(d.error().message().as_string_view());
    }, Small);
    EXPECT_EQ(got, "null;7;");
    EXPECT_PRED1(refused_past_32, past);
}

namespace {
    // Types with a virtual function are described object by object (no
    // table made once): each level's scratch list made again for every
    // record of it, the parent's kept while its values are walked
    struct described_leaf {
        int64_t n = 0;
        sgcl::string tag;

        virtual ~described_leaf() = default;

        void describe(sgcl::field_list& f) {
            f.add("n", n);
            f.add("tag", tag);
        }
    };

    struct described_row {
        int64_t id = 0;
        sgcl::vector<described_leaf> leaves;
        described_leaf last;

        virtual ~described_row() = default;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("leaves", leaves);
            f.add("last", last);
        }
    };

    std::string text_of(const described_row& r) {
        std::string s = std::to_string(r.id) + ":";
        for (const auto& l : r.leaves) s += std::to_string(l.n) + std::string(l.tag.as_string_view()) + ",";
        return s + std::to_string(r.last.n) + std::string(r.last.tag.as_string_view());
    }
}

// Records described object by object, a list of them inside one and a
// record entry after it: made and read back as they were
TEST(OfficeRecursionRows, RecordsDescribedObjectByObject) {
    static_assert(!sgcl::detail::RecordOps<described_row>::Once && !sgcl::detail::RecordOps<described_leaf>::Once);
    sgcl::vector<described_row> rows(3);
    for (size_t i = 0; i < rows.size(); ++i) {
        rows[i].id = int64_t(i) + 1;
        for (size_t k = 0; k < i; ++k) {
            described_leaf l;
            l.n = int64_t(10 * i + k);
            l.tag = sgcl::string(std::string(1, char('a' + k)));
            rows[i].leaves.push_back(l);
        }
        rows[i].last.n = -int64_t(i);
        rows[i].last.tag = sgcl::string("z");
    }
    auto b = office::record_batch::of(rows);
    ASSERT_TRUE(b) << b.error().message();
    std::vector<std::string> got, want;
    for (const auto& r : rows) want.push_back(text_of(r));
    for (auto& r : b->rows_as<described_row>()) {
        ASSERT_TRUE(r) << r.error().message();
        got.push_back(text_of(*r));
    }
    EXPECT_EQ(got, want);
}

// A batch from a file nested deeper than the type it is read as: pyarrow's
// 16 lists through structs are 32 levels, read as deep_list<15>; its 17 are
// 34, read as deep_list<16> (the type's own levels past 32 too) refused at
// the 33rd by rows_as, type_mismatch, on 128 KB
TEST(OfficeRecursionRows, RowsAsOfAFileDeeperThanTheTypeTakes) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-deep");
    auto file = [&](int lists) {
        const std::string path = (dir.path() / ("deep" + std::to_string(lists) + ".arrow")).string();
        auto w = py("arrow_oracle.py", "deep " + q(path) + " " + std::to_string(lists));
        EXPECT_EQ(w.code, 0) << w.out;
        return bytes(slurp(path));
    };
    const auto at_limit = file(16);
    const auto past = file(17);
    std::string a, b;
    sgcl::optional<office::error::reason> why;
    small_stack::on_stack([&] {
        auto r = office::arrow_reader::from_bytes(at_limit);
        if (!r) {
            a = "read: " + std::string(r.error().message().as_string_view());
        } else {
            for (auto& batch : r->batches()) {
                for (auto& row : batch->rows_as<deep_list<15>>()) {
                    a = row ? std::to_string(bottom_of<deep_list, 15>(*row)) : "rows_as: " + std::string(row.error().message().as_string_view());
                }
            }
        }
        auto s = office::arrow_reader::from_bytes(past);
        if (!s) {
            b = "read: " + std::string(s.error().message().as_string_view());
        } else {
            for (auto& batch : s->batches()) {
                for (auto& row : batch->rows_as<deep_list<16>>()) {
                    if (!row) {
                        why = row.error().why();
                        b = std::string(row.error().message().as_string_view());
                    } else {
                        b = "read";
                    }
                }
            }
        }
    }, Small);
    EXPECT_EQ(a, "42");
    ASSERT_TRUE(why) << b;
    EXPECT_EQ(*why, office::error::reason::type_mismatch);
    EXPECT_NE(b.find("values nested past 32 levels"), std::string::npos) << b;
}

namespace {
    // an optional of an optional: a cell sets the inner value, an empty
    // inner or outer writes an empty cell
    struct nested_optionals {
        sgcl::string name;
        sgcl::optional<sgcl::optional<int64_t>> count;
        sgcl::optional<sgcl::optional<sgcl::string>> note;

        void describe(sgcl::field_list& f) {
            f.add("name", name);
            f.add("count", count);
            f.add("note", note);
        }
    };
}

// A record's optionals unwrapped by a loop, both ways: written as rows and
// read back as the type (an empty cell leaves the outer optional empty)
TEST(OfficeRecursionRows, NestedOptionalsThroughASheet) {
    sgcl::vector<nested_optionals> rows(3);
    rows[0].name = sgcl::string("a");
    rows[0].count = sgcl::optional<int64_t>(5);
    rows[0].note = sgcl::optional<sgcl::string>(sgcl::string("x"));
    rows[1].name = sgcl::string("b");
    rows[1].count = sgcl::optional<int64_t>();   // the outer set, the inner empty: an empty cell
    rows[2].name = sgcl::string("c");
    sgcl::io::buffer out;
    {
        auto w = office::workbook_writer::create(out);
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->add_sheet("S"));
        ASSERT_TRUE(w->write_rows(rows));
        ASSERT_TRUE(w->close());
    }
    auto book = office::workbook::from_bytes(out.data());
    ASSERT_TRUE(book);
    std::vector<std::string> got;
    small_stack::on_stack([&] {
        for (auto& r : book->sheet_at(0)->rows_as<nested_optionals>()) {
            if (!r) {
                got.push_back("error: " + std::string(r.error().message().as_string_view()));
                continue;
            }
            std::string line = std::string(r->name.as_string_view()) + " ";
            line += r->count ? (*r->count ? std::to_string(**r->count) : std::string("inner-empty")) : std::string("empty");
            line += " ";
            line += r->note ? (*r->note ? std::string((*r->note)->as_string_view()) : std::string("inner-empty")) : std::string("empty");
            got.push_back(line);
        }
    }, Small);
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0], "a 5 x");
    EXPECT_EQ(got[1], "b empty empty");
    EXPECT_EQ(got[2], "c empty empty");
}
