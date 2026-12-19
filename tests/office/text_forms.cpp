//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of office (DESIGN 962, 966): cell_range::parse,
// workbook::sheet_named and record_batch::column only read their text and
// take a string_view, so every text a caller holds passes as it is, and a
// text built per call (a document node, a class with as_string() alone)
// passes through its as_string(), spelled at the call. The paths a reader or
// a writer keeps (open, create, through io::open, io::create, io::map and a
// zip archive), the sheet's name add_sheet keeps, the name a tree's
// read_file is given, a cell's text and the error's fields stay const
// string&: they take every text but a std::string_view, whose copy is spelled
// at the call, string(sv) (DESIGN 985). column(0) is still the first column: a literal 0 is the index's.
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <tests/common/text_kinds.h>
#include <tests/office/common.h>
#include <tests/types.h>

#include <string>
#include <string_view>

namespace {
    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "B2:D9";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("B2:D9"); }
    };

    template<class A>
    concept Reads = requires(const office::workbook& w, const office::record_batch& b, const A& a) {
        office::cell_range::parse(a); w.sheet_named(a); b.column(a);
    };

    template<class A>
    concept Keeps = requires(const io::fs& tree, office::workbook_writer& w, const vector<office::arrow_field>& fields, const encoding::avro_schema& s, const A& a) {
        office::workbook::open(a); office::workbook::open(a, {}); office::workbook::open(tree, a); office::workbook_writer::create(a);
        w.add_sheet(a); office::arrow_reader::open(a); office::arrow_writer::create(a, fields); office::avro_file_reader::open(a);
        office::avro_file_writer::create(a, s);
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, explicit by DESIGN 985
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct RD { static constexpr bool value = Reads<A>; };
    template<class A> struct KP { static constexpr bool value = Keeps<A>; };

    template<class D>
    concept ParsesNode = requires(const D& j) { office::cell_range::parse(j); };

    struct point {
        int32_t x = 0;
        double y = 0;
        void describe(sgcl::field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };
}

TEST(OfficeTextForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RD>);
    static_assert(!Reads<Built> && !Reads<int*> && !Reads<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!ParsesNode<encoding::json>);
    static_assert(requires(const encoding::json& j) { office::cell_range::parse(j.as_string()); });
    encoding::json j = encoding::json::parse(R"({"range": "B2:D9"})").value();
    EXPECT_EQ(value_of(office::cell_range::parse(j["range"].as_string())), value_of(office::cell_range::parse(Viewed())));
    EXPECT_EQ(value_of(office::cell_range::parse(Built().as_string())), value_of(office::cell_range::parse("B2:D9")));
}

// What keeps the text keeps const string&: every text a string converts from
// implicitly (a string of a text built per call too; a std::string_view's copy
// spelled at the call, string(sv), DESIGN 985), no null pointer
TEST(OfficeTextForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KP> && Keeps<Built>);
    static_assert(!Keeps<std::nullptr_t>);
    static_assert(!Keeps<std::string_view> && Keeps<string>);
}

TEST(OfficeTextForms_Tests, EveryKindReadsAlike) {
    using sgcl_test::each_text_and_view;
    using sgcl_test::same_as_string_and_view;
    auto range = [](const auto& t) {
        auto r = office::cell_range::parse(t);
        return r ? std::string(r->to_string().as_string_view()) : std::string("refused: ") + std::string(r.error().message().as_string_view());
    };
    same_as_string_and_view(each_text_and_view("$D$9:B2", range));
    same_as_string_and_view(each_text_and_view("XFD1048576", range));
    same_as_string_and_view(each_text_and_view("B2:", range));
    auto book = office::workbook::from_bytes(office_test::bytes(office_test::xlsx({{"One", "<sheetData/>"}, {"Two sheets", "<sheetData/>"}})));
    ASSERT_TRUE(book);
    auto named = [&](const auto& t) {
        auto s = book->sheet_named(t);
        return s ? std::string(s->name().as_string_view()) : std::string("refused: ") + std::string(s.error().message().as_string_view());
    };
    same_as_string_and_view(each_text_and_view("Two sheets", named));
    same_as_string_and_view(each_text_and_view("two sheets", named));   // names are matched as written
    EXPECT_EQ(named(string_view("Two sheets")), "Two sheets");
    sgcl::vector<point> points(3);
    auto batch = office::record_batch::of(points);
    ASSERT_TRUE(batch);
    auto column = [&](const auto& t) {
        auto c = batch->column(t);
        return c ? std::string(c->field().name.as_string_view()) : std::string("refused: ") + std::string(c.error().message().as_string_view());
    };
    same_as_string_and_view(each_text_and_view("y", column));
    same_as_string_and_view(each_text_and_view("z", column));
    EXPECT_EQ(column("y"), "y");
    EXPECT_EQ(column(string_view()), "refused: no column named \"\"");
}

// A literal 0 picks the index, as before: an integral conversion beats the
// view's construction from a null pointer
TEST(OfficeTextForms_Tests, ALiteralZeroIsTheFirstColumn) {
    sgcl::vector<point> points(2);
    auto batch = office::record_batch::of(points);
    ASSERT_TRUE(batch);
    EXPECT_EQ(value_of(batch->column(0)).field().name, "x");
    EXPECT_EQ(value_of(batch->column(1)).field().name, "y");
    EXPECT_THROW((void)batch->column(2), std::out_of_range);
}
