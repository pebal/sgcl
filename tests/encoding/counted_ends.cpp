//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The end of a holder's work at an error, and what goes with it (DESIGN 1418,
// round 1; the review of package 1418, D1 to D4 and O1): a holder let go of
// after its error, its stream's failure or a failed read<T> keeps no block
// for the sweep (counted_let_go.h: the loop of tests/common/let_go_plain.h
// against a control, within the engine's slack); a json reader gives its keys
// back when any top-level value closes; a writer whose stream failed, or that a
// mistake stopped (round 2), ends the closes a program makes after it; a
// json writer a mistake stopped gives its levels back at its next call (round
// 3); the typed reader's stack a level of a map.
// These tests read nothing of the library's detail and build over the code
// before round 1 too, where each fails (the seat's --old-code with
// --old-revision of round 0's commit).
#include <tests/encoding/counted_let_go.h>
#include <tests/common/small_stack.h>
#include <tests/types.h>
#include <sgcl/core/map.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/stream.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <system_error>

using namespace sgcl;
using namespace sgcl::encoding;
using namespace encoding_counted;

// --- the end of the work at an error (DESIGN 1418, round 1) ---

// A csv::reader whose read<T> fails on a record of 64 KiB (a field that is no
// number): the reader's work ended at the error, and its page says the
// record's room is given back there (the review of package 1418, D1)
TEST(EncodingCountedHolders, ACsvReaderWhoseTypedReadFailsGivesItsRecordBack) {
    std::string big = "a,b\nx,";
    big.append(size_t(64) << 10, 'y');
    big += "\n";
    const string text(big);
    const string control("a,b\nx,y\n");
    auto f = let_go("csv-typed-error", [&](bool input, Held& h) {
        csv::reader rd(input ? text : control);
        EXPECT_FALSE(rd.read<ColumnA>());
        EXPECT_TRUE(rd.last_error());
        h();
    });
    expect_ended(f);
}

// The same record read by next() and failing (a field too many): the row path
TEST(EncodingCountedHolders, ACsvReaderWhoseNextFailsGivesItsRecordBack) {
    std::string big = "a,b\n1,";
    big.append(size_t(64) << 10, 'y');
    big += ",extra\n";
    const string text(big);
    const string control("a,b\n1,y,extra\n");
    auto f = let_go("csv-next-error", [&](bool input, Held& h) {
        csv::reader rd(input ? text : control);
        (void)rd.read_header();
        EXPECT_FALSE(rd.next());
        EXPECT_TRUE(rd.last_error());
        h();
    });
    expect_ended(f);
}

namespace {
    // 10 000 arrays open and a byte no value begins with (one array: the
    // control), read to the error: depth() answers the levels open where it
    // stopped, the levels' block given back
    void json_deep_error(bool input, Held& h) {
        json::options o;
        o.max_depth = 20000;
        const size_t levels = input ? 10000 : 1;
        const string text(std::string(levels, '[') + "x");
        json::reader rd(text, o);
        while (rd.next()) {
        }
        EXPECT_TRUE(rd.last_error());
        EXPECT_EQ(rd.depth(), levels);
        h();
    }
}

// The review's D2: the levels at an error, 10 000 B a reader otherwise
TEST(EncodingCountedHolders, AJsonReaderGivesItsLevelsBackAtAnError) {
    auto f = let_go("json-reader-deep-error", json_deep_error);
    expect_ended(f);
}

// The review's D3: a top-level array of an object of 8 000 keys, read to its
// last token: the keys' blocks past 64 KiB (the entries, 192 000 B) given
// back when the array closes, as when an object at the top level does; at
// most the two that stay within the keep (the bytes, 64 000 B, the table,
// 65 536 B) and the levels'
TEST(EncodingCountedHolders, AJsonReaderGivesItsKeysBackWhenATopLevelArrayCloses) {
    const string text("[" + std::string(object_of_keys(8000).as_string_view()) + "]");
    auto one = [&](bool input, Held& h) {
        json::reader rd(input ? text : string("[]"));
        const size_t tokens = input ? 2 + 2 * 8000 + 2 : 2;
        for (size_t k = 0; k < tokens; ++k) {
            ASSERT_TRUE(rd.next());
        }
        EXPECT_EQ(rd.depth(), 0u);
        h();
    };
    EXPECT_LE(held_counted("json-reader-array-closed", one), size_t(4) * (size_t(64) << 10));
}

namespace {
    // A stream every write of which fails
    struct FailingSink {
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte>) {
            return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "write"));
        }
    };

    io::writer failing() {
        return io::writer(tracked_ptr<FailingSink>(make_tracked<FailingSink>()));
    }

    // 30 000 arrays open (one: the control), then a flush the stream fails
    void json_write_error(bool input, Held& h) {
        json::writer w{failing()};
        for (size_t k = 0; k < (input ? 30000u : 1u); ++k) {
            w.begin_array();
        }
        EXPECT_FALSE(w.flush());
        h();
    }

    // 1 000 elements of a name of 20 characters open (one: the control),
    // then a flush the stream fails: the writer stopped, depth() 0
    void xml_write_error(const string& name, bool input, Held& h) {
        xml::writer w{failing()};
        for (size_t k = 0; k < (input ? 1000u : 1u); ++k) {
            w.start(name);
        }
        EXPECT_FALSE(w.flush());
        EXPECT_EQ(w.depth(), 0u);
        h();
    }

    struct AttributeN {
        int n = 0;

        void describe(field_list& f) {
            f.add("n", n).attribute();
        }
    };

    // A comment of 60 KiB in the scratch (within the scanner's keep, 64
    // KiB), then read<T> of an element whose attribute is no number (none:
    // the control's comment of one character)
    void xml_typed_error(const string& text, Held& h) {
        xml::reader rd(text);
        (void)rd.next();   // the start of r
        (void)rd.next();   // the comment
        EXPECT_FALSE(rd.read<AttributeN>());
        EXPECT_TRUE(rd.last_error());
        h();
    }
}

// The review's D4: a json::writer whose stream failed gives its levels back
// (90 000 B otherwise), an xml::writer its open elements and their names
// (52 000 B), an xml::reader whose read<T> failed its scratch (61 440 B)
TEST(EncodingCountedHolders, AJsonWriterWhoseStreamFailedGivesItsLevelsBack) {
    auto f = let_go("json-writer-error", json_write_error);
    expect_ended(f);
}

TEST(EncodingCountedHolders, AnXmlWriterWhoseStreamFailedGivesItsElementsBack) {
    const string name(std::string(20, 'e'));
    auto f = let_go("xml-writer-error", [&](bool input, Held& h) { xml_write_error(name, input, h); });
    expect_ended(f);
}

// The loop of xml::writer::depth's page, end() until the depth is 0, on a
// writer whose stream failed: it ends (the writer stopped has no element
// open), end() records no mistake of its own (last_error() stays empty: an
// end with no element open is a mistake only of a writer that writes), and
// a flush answers the stream's first error again. The loop is capped here,
// so that a writer that kept its depth fails the test instead of hanging it
// (on the code before DESIGN 1418's round 1 the depth stayed 1 000 and end()
// did nothing: the page's loop never ended)
TEST(EncodingCountedHolders, AnXmlWriterWhoseStreamFailedEndsThePagesLoop) {
    const string name(std::string(20, 'e'));
    xml::writer w{failing()};
    for (size_t k = 0; k < 1000; ++k) {
        w.start(name);
    }
    auto first = w.flush();
    ASSERT_FALSE(first);
    size_t ends = 0;
    for (; w.depth() && ends < 2000; ++ends) {
        w.end();
    }
    EXPECT_EQ(w.depth(), 0u);
    EXPECT_EQ(ends, 0u);
    EXPECT_FALSE(w.last_error());
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), first.error().code());
    EXPECT_EQ(again.error().message(), first.error().message());
}

// The same loop on a writer a mistake of the program stopped: an element open,
// then a name that is no qualified name (Namespaces in XML 1.0 section 4: a
// QName begins with a NameStartChar, never a digit). The writer stops, keeps
// the mistake and lets its open elements go, so that depth() is 0 and the
// loop ends; flush answers the mistake, and again. The loop is capped, so that
// a writer that kept its depth fails the test instead of hanging it (before
// round 2 of DESIGN 1418 a mistake kept the open elements and end() of a
// stopped writer did nothing: the loop never ended, from the writer's first
// version on)
TEST(EncodingCountedHolders, AnXmlWriterStoppedByAMistakeEndsThePagesLoop) {
    const string a("a");
    const string bad("1x");
    xml::writer w{io::writer(io::discard)};
    w.start(a);
    w.start(bad);
    ASSERT_TRUE(w.last_error().has_value());
    EXPECT_EQ(w.last_error()->code(), errc::syntax);
    size_t ends = 0;
    for (; w.depth() && ends < 2000; ++ends) {
        w.end();
    }
    EXPECT_EQ(w.depth(), 0u);
    EXPECT_EQ(ends, 0u);
    EXPECT_EQ(w.last_error()->code(), errc::syntax);
    auto first = w.flush();
    ASSERT_FALSE(first);
    EXPECT_EQ(first.error().code(), make_error_code(errc::syntax));
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().message(), first.error().message());
}

namespace {
    // 1 000 elements of a name of 20 characters open (one: the control),
    // flushed at each, then a name that is no qualified name
    void xml_mistake(const string& name, bool input, Held& h) {
        const string bad("1x");
        xml::writer w{io::writer(io::discard)};
        for (size_t k = 0; k < (input ? 1000u : 1u); ++k) {
            w.start(name);
            EXPECT_TRUE(w.flush());
        }
        w.start(bad);
        EXPECT_TRUE(w.last_error());
        EXPECT_EQ(w.depth(), 0u);
        h();
    }
}

// A writer stopped by a mistake gives its open elements and their names back
// at once, as one whose stream failed does (52 000 B a writer otherwise)
TEST(EncodingCountedHolders, AnXmlWriterStoppedByAMistakeGivesItsElementsBack) {
    const string name(std::string(20, 'e'));
    auto f = let_go("xml-writer-mistake", [&](bool input, Held& h) { xml_mistake(name, input, h); });
    expect_ended(f);
}

namespace {
    // 30 000 arrays open (one: the control), flushed (the text's room
    // given back), then a key outside an object: the writer stops on the
    // mistake; then its next call, a flush that reports the mistake or an
    // end_array that writes nothing
    void json_mistake(bool then_flush, bool input, Held& h) {
        const string k("k");
        json::writer w{io::writer(io::discard)};
        for (size_t i = 0; i < (input ? 30000u : 1u); ++i) {
            w.begin_array();
        }
        EXPECT_TRUE(w.flush());
        w.key(k);
        if (then_flush) {
            auto r = w.flush();
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), make_error_code(errc::syntax));
        } else {
            w.end_array();
        }
        h();
    }
}

// A json::writer a mistake stopped gives its levels back (90 000 B a writer
// otherwise) at its next call: the first operation that finds it stopped, or
// the flush that reports the mistake (DESIGN 1418, round 3). A writer let go
// of right after its mistake, with no call after it, leaves its levels to the
// sweep, counted, as one let go of unflushed mid-work leaves its text
TEST(EncodingCountedHolders, AJsonWriterStoppedByAMistakeGivesItsLevelsBackAtItsFlush) {
    auto f = let_go("json-writer-mistake-flush", [](bool input, Held& h) { json_mistake(true, input, h); });
    expect_ended(f);
}

TEST(EncodingCountedHolders, AJsonWriterStoppedByAMistakeGivesItsLevelsBackAtItsNextCall) {
    auto f = let_go("json-writer-mistake-call", [](bool input, Held& h) { json_mistake(false, input, h); });
    expect_ended(f);
}

// json::writer has no depth(): a program closes what it opened by its own
// count. On a writer whose stream failed those closes write nothing and
// record nothing (end_array of a stopped writer returns at once), and a
// flush answers the stream's first error again, as xml::writer's does
TEST(EncodingCountedHolders, AJsonWriterWhoseStreamFailedEndsItsCloses) {
    json::writer w{failing()};
    for (size_t k = 0; k < 1000; ++k) {
        w.begin_array();
    }
    auto first = w.flush();
    ASSERT_FALSE(first);
    for (size_t k = 0; k < 1000; ++k) {
        w.end_array();
    }
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), first.error().code());
    EXPECT_EQ(again.error().message(), first.error().message());
}

TEST(EncodingCountedHolders, AnXmlReaderWhoseTypedReadFailsGivesItsScratchBack) {
    const string control("<r><!--c--><x n='z'/></r>");
    const string text("<r><!--" + std::string(size_t(60) << 10, 'c') + "--><x n='z'/></r>");
    auto f = let_go("xml-reader-typed-error", [&](bool input, Held& h) { xml_typed_error(input ? text : control, h); });
    expect_ended(f);
}

// --- the typed reader's stack (the review of package 1418, O1) ---

namespace {
    // A field read from a JSON string whose from_text notes the deepest
    // stack address the typed reader reached
    struct StackMark {
        static inline uintptr_t deepest = 0;

        string to_text() const {
            return string();
        }

        static optional<StackMark> from_text(const string&) {
            const uintptr_t here = uintptr_t(__builtin_frame_address(0));
            if (!deepest || here < deepest) {
                deepest = here;
            }
            return StackMark{};
        }
    };

    // recursion through a map: two JSON levels a node
    struct MapNode {
        sgcl::map<string, sgcl::tracked_ptr<MapNode>> kids;
        StackMark tag;

        void describe(field_list& f) {
            f.add("kids", kids);
            f.add("tag", tag);
        }
    };

    std::string nested_maps(size_t d) {
        std::string t;
        for (size_t i = 1; i < d; ++i) {
            t += "{\"kids\":{\"a\":";
        }
        t += "{\"kids\":{},\"tag\":\"x\"}";
        for (size_t i = 1; i < d; ++i) {
            t += "},\"tag\":\"x\"}";
        }
        return t;
    }

    double stack_per_map_node(size_t d) {
        StackMark::deepest = 0;
        const uintptr_t start = uintptr_t(__builtin_frame_address(0));
        auto r = json::parse<MapNode>(string(nested_maps(d)));
        EXPECT_TRUE(r) << (r ? "" : r.error().message().as_string_view());
        return StackMark::deepest && start > StackMark::deepest ? double(start - StackMark::deepest) / double(d) : 0.0;
    }
}

// A map's keys are checked in the typed reader's one KeySeen, a level of it
// a map, so that a nested map's frame holds none of its own: the stack a
// node of a type recursive through a map takes, printed; at most the base's
// before the keys' inline room (678 to 704 B a node in an optimized build of
// clang 23 on arm64, the review's figure) and a margin, in an optimized build
// without a sanitizer, whose frames this figure is no measure of
TEST(EncodingCountedHolders, TheTypedReadersStackPerMapLevel) {
    double most = 0;
    for (size_t d : {50u, 200u, 256u}) {
        const double per = stack_per_map_node(d);
        std::printf("typed map node d=%zu json levels=%zu stack/node=%.0f B\n", d, 2 * d, per);
        most = std::max(most, per);
    }
#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN)
    EXPECT_LE(most, 800.0);
#endif
    // the default max_depth (512 levels, 256 nodes) on a thread of 512 KB
    const std::string text = nested_maps(256);
    bool ok = false;
    small_stack::on_stack([&] {
        auto r = json::parse<MapNode>(string(text));
        ok = r.has_value();
    });
    EXPECT_TRUE(ok);
}
