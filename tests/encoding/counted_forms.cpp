//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The form of every working block of encoding's holders (DESIGN 1418; the
// review of package 1418, D5): each block of a state the collector destroys
// is in the counted form, whatever the size an input would give it, and each
// block of one call's work keeps the ordinary allocator (RULES 3.6 d, e). The
// live checks of counted_holders.cpp see a member the input fills above the
// noise; a member left uncounted below it, or one no input there fills, is
// seen here.
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/stream.h>

#include <gtest/gtest.h>

#include <cstdint>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    using sgcl::encoding::detail::BlockReport;

    template<class F>
    uint32_t counted_of(F report) {
        BlockReport r;
        report(r);
        return r.counted;
    }
}

// Every working block of a state made through a handle or a writer's state
// is counted: the json reader's levels and the keys' four blocks, the csv
// reader's record and its fields' ends, the xml reader's scratch and
// attribute places, the json writer's text and levels, the xml writer's text,
// open elements, names, attributes and their index. A block whose holder
// forgot its make_counted is seen here whatever the size the input gives it
TEST(EncodingCountedForms, EveryBlockOfAHoldersStateIsCounted) {
    using sgcl::detail::HandleWord;
    using namespace sgcl::encoding::detail;
    json::reader jr(string("[]"));
    EXPECT_EQ(counted_of([&](BlockReport& r) { JsonReaderAccess::report(*HandleWord::word(jr).get(), r); }), 5u);
    csv::reader cr(string("a\n1\n"));
    EXPECT_EQ(counted_of([&](BlockReport& r) { CsvReaderAccess::report(*HandleWord::word(cr).get(), r); }), 2u);
    xml::reader xr(string("<r/>"));
    EXPECT_EQ(counted_of([&](BlockReport& r) { XmlReaderAccess::report(*HandleWord::word(xr).get(), r); }), 2u);
    json::writer jw{io::writer(io::discard)};
    EXPECT_EQ(counted_of([&](BlockReport& r) { HandleWord::word(jw)->out.report(r); }), 2u);
    xml::writer xw{io::writer(io::discard)};
    EXPECT_EQ(counted_of([&](BlockReport& r) { HandleWord::word(xw)->out.report(r); }), 5u);
}

// The negation: the blocks of one call's work keep the ordinary allocator
// (RULES 3.6 d): a typed parse's and skip_value's keys, the writing of
// json::to_string and stringify, of xml::to_string. The readers' states of
// json::parse, xml::parse and csv::parse lie on those calls' stacks, out of
// a test's reach: the count they leave where it was is the three
// ...LeavesTheCountWhereItWas tests'
TEST(EncodingCountedForms, OneCallsBlocksArePlain) {
    sgcl::encoding::detail::KeySeen keys;
    EXPECT_EQ(counted_of([&](BlockReport& r) { keys.report(r); }), 0u);
    sgcl::encoding::detail::JsonOut json_out(0, false);
    EXPECT_EQ(counted_of([&](BlockReport& r) { json_out.report(r); }), 0u);
    sgcl::encoding::detail::XmlOut xml_out(0);
    EXPECT_EQ(counted_of([&](BlockReport& r) { xml_out.report(r); }), 0u);
}
