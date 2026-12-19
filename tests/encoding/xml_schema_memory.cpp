//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of XML Schema as its inputs grow (DESIGN 554, 566;
// tests/common/memory_meter.h): a compiled set costs its components and the
// content models' tables, held to twice the schema's bytes; a validation
// holds the open elements alone, plus the keys and IDs the document
// declares. The compile and the matcher are unmanaged memory (checked in
// every build); a validation's violations and the reader's tokens are
// managed (Debug only).
#include <tests/encoding/xml_schema_common.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>

using namespace xsd_test;

namespace {
    const char* const Head = "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">";

    // A sequence of n optional elements: a particle, a declaration and their
    // tables' entries each (the sequence's index and its first set)
    std::string flat_schema(size_t n) {
        std::string s = std::string(Head) + "<xs:element name=\"r\"><xs:complexType><xs:sequence>";
        for (size_t i = 0; i < n; ++i) s += "<xs:element name=\"e" + std::to_string(i) + "\" type=\"xs:int\" minOccurs=\"0\"/>";
        return s + "</xs:sequence></xs:complexType></xs:element></xs:schema>";
    }

    const std::string KeySchema = std::string(Head) +
                                  "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"p\" minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:complexType>"
                                  "<xs:attribute name=\"k\" type=\"xs:string\"/></xs:complexType></xs:element></xs:sequence></xs:complexType>"
                                  "<xs:key name=\"key\"><xs:selector xpath=\"p\"/><xs:field xpath=\"@k\"/></xs:key></xs:element></xs:schema>";

    std::string keyed(size_t n) {
        std::string d = "<r>";
        for (size_t i = 0; i < n; ++i) {
            char k[40];
            std::snprintf(k, sizeof k, "%032zu", i);
            d += std::string("<p k=\"") + k + "\"/>";
        }
        return d + "</r>";
    }

    // n elements of no key: the validation holds one at a time
    std::string plain(size_t n) {
        std::string d = "<r>";
        for (size_t i = 0; i < n; ++i) d += "<p k=\"x\"/>";
        return d + "</r>";
    }

    // A stream of 16 KB reads (a file's, a socket's) of the text generated
    // (a view: the copy would be the test's memory, not the validation's)
    struct Source {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string_view data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> out) {
            size_t n = std::min({out.size(), data.size() - at, size_t(16384)});
            std::memcpy(out.data(), data.data() + at, n);
            at += n;
            return n;
        }
    };
}

// The compile: per optional element of about 45 bytes, measured in Debug
// (managed and unmanaged, the managed peak counted as all the call
// allocated): 1868 B peak and 2440 B allocated (the flattened node and its
// attributes, the declaration, the particle, the name, the sequence's index
// and its first and tail entries; the flattened documents are freed when the
// compile ends; of it unmanaged, in Release, 539 B and 1110 B, which were
// 978 B and 1942 B while the components were plain, DESIGN 919, and 1368 B
// and 2692 B before the declarations' values went into tables of their own);
// bounds 2300 and 3000
TEST(XmlSchemaMemory, CompileCostsItsParticles) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return flat_schema(n); },
                         [](const std::string& s) { return xml_schema::parse(string(s)).has_value(); },
                         memory_linearity::Options{.n = 500, .peak_per_unit = 2300, .allocated_per_unit = 3000});
}

// The compile per simple type of about 110 bytes (a restriction with a
// facet of its own, its base the one before it), measured in Debug (managed
// and unmanaged): 2415 B peak and 3235 B allocated, most of it the flattened
// document's three nodes and their attributes (freed when the compile ends;
// unmanaged, in Release, 1184 B and 2004 B, which were 1321 B and 2550 B
// while the components were plain); the type itself 144 B and its facets'
// entry 88 B (the type was 1520 B with its facets inline: 4035 B peak,
// 6448 B allocated). A type without facets of its own shares its base's
// entry, as a type shares its base's enumeration, bounds and pattern steps;
// bounds 2900 and 3900
TEST(XmlSchemaMemory, SimpleTypesCostTheirBytes) {
    auto schema = [](size_t n) {
        std::string s = std::string(Head);
        for (size_t i = 0; i < n; ++i) {
            s += "<xs:simpleType name=\"t" + std::to_string(i) + "\"><xs:restriction base=\"" + (i ? "t" + std::to_string(i - 1) : std::string("xs:string")) + "\">" +
                 "<xs:maxLength value=\"" + std::to_string(100000 - i) + "\"/></xs:restriction></xs:simpleType>";
        }
        return s + "</xs:schema>";
    };
    EXPECT_MEMORY_LINEAR(schema, [](const std::string& s) { return xml_schema::parse(string(s)).has_value(); },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 2900, .allocated_per_unit = 3900});
}

// The compile per complex type of about 190 bytes (a sequence of one
// element and an attribute with a fixed value), measured in Debug (managed
// and unmanaged): 5265 B peak and 7146 B allocated: the flattened nodes, the
// type, two particles and their tables, the element's and the attribute's
// declarations, the fixed value (unmanaged, in Release, 1607 B and 3489 B,
// which were 3039 B and 6547 B while the components were plain, and 5740 B
// and 11351 B before); bounds 6400 and 8600
TEST(XmlSchemaMemory, ComplexTypesCostTheirBytes) {
    auto schema = [](size_t n) {
        std::string s = std::string(Head);
        for (size_t i = 0; i < n; ++i) {
            s += "<xs:complexType name=\"c" + std::to_string(i) + "\"><xs:sequence><xs:element name=\"e\" type=\"xs:int\"/></xs:sequence>"
                 "<xs:attribute name=\"a\" type=\"xs:string\" fixed=\"x\"/></xs:complexType>";
        }
        return s + "</xs:schema>";
    };
    EXPECT_MEMORY_LINEAR(schema, [](const std::string& s) { return xml_schema::parse(string(s)).has_value(); },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 6400, .allocated_per_unit = 8600});
}

// The patterns' programs are held to a multiple of the schema's bytes (2
// units of 16 bytes a byte, at least 4 MB): a pattern of 30 Unicode
// categories (each a class of hundreds of ranges) in a type of about 270
// bytes, measured in Debug (managed and unmanaged) at 100 and 400 types:
// 2931 B peak, 4393 B allocated a type (the schema refused at the same type
// both times, once the floor is spent; 5.1 MB peak at 100 types; unmanaged,
// in Release, 1361 B and 2822 B, which were 1536 B and 3179 B while the
// components were plain); before the budget: 344 130 B peak and 2.2 MB
// allocated a type, all of them compiled; bounds 8000 and 40000
TEST(XmlSchemaMemory, PatternsCostTheirSchemaBytes) {
    auto schema = [](size_t n) {
        std::string s = std::string(Head);
        for (size_t i = 0; i < n; ++i) {
            std::string p = "q" + std::to_string(i);
            for (int k = 0; k < 30; ++k) p += "\\p{L}";
            s += "<xs:simpleType name=\"p" + std::to_string(i) + "\"><xs:restriction base=\"xs:string\"><xs:pattern value=\"" + p + "\"/></xs:restriction></xs:simpleType>";
        }
        return s + "</xs:schema>";
    };
    EXPECT_MEMORY_LINEAR(schema, [](const std::string& s) { return xml_schema::parse(string(s)).has_value(); },
                         memory_linearity::Options{.n = 100, .peak_per_unit = 8000, .allocated_per_unit = 40000});
}

// One head with n members in its substitution group, referred to in n
// places: every reference's table names every member, n x n entries from a
// schema of about 100 n bytes. The tables are held to twice the schema's
// bytes (and 64 Ki entries): such a schema is refused once it would pass
// them, its peak a few bytes a byte of the schema, where without the bound
// 2000 x 2000 entries would take some 100 MB
TEST(XmlSchemaMemory, SubstitutionTablesAreBounded) {
    auto schema = [](size_t n) {
        std::string s = std::string(Head) + "<xs:element name=\"h\"/>";
        for (size_t i = 0; i < n; ++i) s += "<xs:element name=\"m" + std::to_string(i) + "\" substitutionGroup=\"h\"/>";
        s += "<xs:element name=\"r\"><xs:complexType><xs:sequence>";
        for (size_t i = 0; i < n; ++i) s += "<xs:element name=\"x" + std::to_string(i) + "\"><xs:complexType><xs:sequence><xs:element ref=\"h\"/></xs:sequence></xs:complexType></xs:element>";
        return s + "</xs:sequence></xs:complexType></xs:element></xs:schema>";
    };
    std::string small = schema(100);
    EXPECT_TRUE(xml_schema::parse(string(small)));
    std::string large = schema(2000);
    memory_meter m;
    auto s = xml_schema::parse(string(large));
    m.stop();
    ASSERT_FALSE(s);
    EXPECT_NE(std::string(s.error().message().as_string_view()).find("memory"), std::string::npos) << std::string(s.error().message().as_string_view());
    if (memory_meter::unmanaged_counted()) {
        // measured for 0.35 MB of schema (the tables up to their bound
        // before the refusal, and the flattened documents): 9.4 MB peak
        // unmanaged, in Release (18.5 MB while the components were plain,
        // DESIGN 919), 20.2 MB with the managed in Debug (the managed peak
        // counted as all the call allocated); bound 32 MB
        EXPECT_LT(m.total().peak_bytes, size_t(32) << 20) << m.total().peak_bytes;
    }
}

// A validation holds the open elements: none more for more of them (the
// stream's bytes not yet passed, at most two reads; the matcher's frames
// and the attributes' buffers reused); measured unmanaged at 20 000 and
// 80 000 elements: 37.6 KB peak both, 0 B allocated an element (16 B before
// the buffers were reused); bounds 16 and 64
TEST(XmlSchemaMemory, ValidationHoldsOpenElements) {
    auto s = xml_schema::parse(string(KeySchema.substr(0, KeySchema.find("<xs:key")) + "</xs:element></xs:schema>"));
    ASSERT_TRUE(s);
    EXPECT_MEMORY_LINEAR([](size_t n) { return plain(n); },
                         [&](const std::string& d) { return s->validate(io::reader(Source{d})).has_value(); },
                         memory_linearity::Options{.n = 20000, .peak_per_unit = 16, .allocated_per_unit = 64, .which = memory_linearity::memory::unmanaged});
}

// Keys cost their bytes: a key's tuple (its value's key, 37 bytes for a
// 32-character string) in a hash set; measured per key 110 B peak (the
// tuple's string and the set's node and bucket) and 302 B allocated (the
// value's key made and copied into its tuple); bounds 160 and 512
TEST(XmlSchemaMemory, KeysCostTheirBytes) {
    auto s = xml_schema::parse(string(KeySchema));
    ASSERT_TRUE(s);
    EXPECT_MEMORY_LINEAR([](size_t n) { return keyed(n); },
                         [&](const std::string& d) { return s->validate(io::reader(Source{d})).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 160, .allocated_per_unit = 512, .which = memory_linearity::memory::unmanaged});
}

// Managed memory (Debug): the reader's tokens and strings a validation
// makes, freed only when the collector runs (its peak is its total):
// measured in Debug 92 B an element (a token's name strings and its
// attribute's), bound 128
TEST(XmlSchemaMemory, ValidationManagedPerElement) {
    auto s = xml_schema::parse(string(KeySchema));
    ASSERT_TRUE(s);
    EXPECT_MEMORY_LINEAR([](size_t n) { return keyed(n); },
                         [&](const std::string& d) { return s->validate(io::reader(Source{d})).has_value(); },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 128, .allocated_per_unit = 128, .which = memory_linearity::memory::managed});
}

// A violation costs its message and its path, each cut to 512 bytes: n
// violations under 40 open elements of 2000-byte names (a path of 80 KB)
// take a little over 1 KB each, managed (Debug): the path made from the
// innermost element out, never whole (each violation held the whole 80 KB
// path before; the review's 20 MB document peaked at 2.64 GB); bounds 1600
// and 2400 a violation (the document's ten bytes a violation and the
// reader's tokens included)
TEST(XmlSchemaMemory, ViolationsCostTheirCutPaths) {
    auto s = xml_schema::parse(string(std::string(Head) +
                                      "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:any processContents=\"lax\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>"
                                      "<xs:element name=\"v\" type=\"xs:int\"/></xs:schema>"));
    ASSERT_TRUE(s);
    auto doc = [](size_t n) {
        std::string d = "<r>", close;
        for (int i = 0; i < 40; ++i) {
            std::string name = "n" + std::to_string(i) + std::string(2000, 'x');
            d += "<" + name + ">";
            close = "</" + name + ">" + close;
        }
        for (size_t i = 0; i < n; ++i) d += "<v>bad</v>";
        return d + close + "</r>";
    };
    validate_options o;
    o.max_violations = 100000;
    EXPECT_MEMORY_LINEAR(doc, [&](const std::string& d) { return s->validate(io::reader(Source{d}), o).has_value(); },
                         memory_linearity::Options{.n = 200, .peak_per_unit = 1600, .allocated_per_unit = 2400, .which = memory_linearity::memory::managed});
}

namespace {
    // 200 nested repetitions of up to 2 around one element a{1,2} (each a
    // may end any number of the repetitions below it: the counts split
    // into boxes none of which allows for another, 200 at the second a,
    // past MaxSplitRanges) and an attribute pad declared on the root
    std::string split_schema() {
        std::string m = "<xs:element name=\"a\" minOccurs=\"1\" maxOccurs=\"2\"/>";
        for (int k = 0; k < 200; ++k) m = "<xs:sequence minOccurs=\"1\" maxOccurs=\"2\">" + m + "</xs:sequence>";
        return std::string(Head) + "<xs:element name=\"r\"><xs:complexType><xs:sequence>" + m + "</xs:sequence><xs:attribute name=\"pad\" type=\"xs:string\"/></xs:complexType></xs:element></xs:schema>";
    }

    // n bytes of pad ahead of 3000 a: the pad raises the work budget, which
    // the a's sets of counts would spend
    std::string padded(size_t n) {
        std::string d = "<r pad=\"" + std::string(n, 'x') + "\">";
        for (int i = 0; i < 3000; ++i) d += "<a/>";
        return d + "</r>";
    }
}

// The ranges of counts where the counts split are held to a constant
// (MaxSplitRanges, 2^14 ranges; the validation stops with a violation past
// it), whatever budget the bytes ahead of the elements give: per byte of
// pad the attribute's own bytes alone (the reader's and the validator's
// copies), measured unmanaged in Release at 256 KB and 1 MB of pad: 3.2 B
// peak and 4.7 B allocated a byte, 3.5 MB peak at 1 MB (5ced9763c, seven
// levels of {1,9}: 183.7 B and 404.7 B a byte, 271 MB at 1 MB: the sets
// grew with the budget); bounds 8 and 16
TEST(XmlSchemaMemory, SplitCountsAreHeld) {
    auto s = xml_schema::parse(string(split_schema()));
    ASSERT_TRUE(s);
    EXPECT_MEMORY_LINEAR([](size_t n) { return padded(n); },
                         [&](const std::string& d) { return s->validate(io::reader(Source{d})).has_value(); },
                         memory_linearity::Options{.n = 256 << 10, .peak_per_unit = 8, .allocated_per_unit = 16, .which = memory_linearity::memory::unmanaged});
}

namespace {
    // n units of a simple type (a restriction with a length and two
    // enumerations), a complex type of a sequence of two elements and a
    // fixed attribute, and a global element of it
    std::string components(size_t n) {
        std::string s = Head;
        for (size_t i = 0; i < n; ++i) {
            const std::string k = std::to_string(i);
            s += "<xs:simpleType name=\"s" + k + "\"><xs:restriction base=\"xs:string\"><xs:maxLength value=\"40\"/><xs:enumeration value=\"a" + k +
                 "\"/><xs:enumeration value=\"b" + k + "\"/></xs:restriction></xs:simpleType>";
            s += "<xs:complexType name=\"c" + k + "\"><xs:sequence><xs:element name=\"e\" type=\"xs:int\"/><xs:element name=\"f\" type=\"s" + k +
                 "\" minOccurs=\"0\" maxOccurs=\"unbounded\"/></xs:sequence><xs:attribute name=\"a\" type=\"xs:string\" fixed=\"x\"/></xs:complexType>";
            s += "<xs:element name=\"r" + k + "\" type=\"c" + k + "\"/>";
        }
        return s + "</xs:schema>";
    }
}

// A compiled set keeps its components in managed memory, as its state
// (DESIGN 919): the types, declarations, particles and their tables, the
// facets' entries, the names and the indexes of the names, so that a set let
// go of keeps nothing the collector's trigger does not count. What stays
// plain is a value's text past the short form (a bound's or a fixed value's
// of more than 22 characters, xsd_model.h); these units have none: 32 B a
// set of 20 units (8 757 bytes of text), measured in Release; on 89c774d75
// the components were plain, 90 912 B
TEST(XmlSchemaMemory, ACompiledSetKeepsItsComponentsInManagedMemory) {
    const string text(components(20));
    EXPECT_LT(plain_bytes_per_object("xml_schema of 20 units", 50, [&](size_t) { return xml_schema::parse(text).value(); }), 1024.0);
}
