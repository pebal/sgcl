//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::xml_schema at its boundaries (DESIGN 408): the empty set, the
// literal form, documents found through a file tree (include, import,
// redefine; against xmllint on the same files), the options' limits, the
// model for tools, where violations are reported, and the costs: counters
// for repetitions, the work budgets, an explicit stack on a small one.
#include <tests/encoding/xml_schema_common.h>
#include <sgcl/async.h>
#include <src/encoding/detail/xsd_compile.h>
#include <tests/common/small_stack.h>

#include <atomic>

using namespace xsd_test;

namespace {
    const char* const Xs = "xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"";

    std::string xs(const std::string& body, const std::string& attrs = "") {
        return std::string("<xs:schema ") + Xs + attrs + ">" + body + "</xs:schema>";
    }

    io::fs tree(const std::vector<std::pair<std::string, std::string>>& files) {
        io::fs t = io::memory_fs();
        for (auto& [name, text] : files) {
            size_t slash = name.rfind('/');
            if (slash != std::string::npos) (void)t.mkdir_all(string(name.substr(0, slash)));
            EXPECT_TRUE(t.write_file(string(name), string(text)));
        }
        return t;
    }

    std::string message(const expected<xml_schema, xml_schema::error>& s) {
        return s ? std::string() : std::string(s.error().message().as_string_view());
    }
}

// ---- the empty set and the literal form

TEST(XmlSchema, EmptySetDeclaresNothing) {
    xml_schema none;
    auto r = none.validate(string("<a/>"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().size(), 1u);
    EXPECT_TRUE(none.elements().empty());
    EXPECT_FALSE(none.type(string("http://www.w3.org/2001/XMLSchema"), string("int")));
    EXPECT_EQ(none.target_namespace(), "");

    auto empty = xml_schema::parse(string(xs("")));
    ASSERT_TRUE(empty) << message(empty);
    auto v = empty->validate(string("<a/>"));
    ASSERT_FALSE(v);
    EXPECT_NE(std::string(v.error()[0].message.as_string_view()).find("not declared"), std::string::npos);
    // the built-in types are there for the model
    auto i = empty->type(string("http://www.w3.org/2001/XMLSchema"), string("int"));
    ASSERT_TRUE(i);
    EXPECT_EQ(i->base, "xs:long");
    EXPECT_EQ(i->min_inclusive, optional<string>(string("-2147483648")));
}

// bad_expected_access<encoding::error> with parse's error, as every literal
// constructor of the module throws (RULES 4 "Literals construct"); on
// 7348e34ea std::invalid_argument (the module review's D1)
TEST(XmlSchema, LiteralFormThrowsOnARefusedSchema) {
    EXPECT_THROW(xml_schema(string("<schema/>")), sgcl::bad_expected_access<error>);
    try {
        xml_schema refused(string(xs("<xs:element name=\"a\" type=\"nope\"/>")));
        ADD_FAILURE() << "constructed";
    } catch (const sgcl::bad_expected_access<error>& e) {
        auto parsed = xml_schema::parse(string(xs("<xs:element name=\"a\" type=\"nope\"/>")));
        ASSERT_FALSE(parsed);
        EXPECT_EQ(e.error().code(), parsed.error().code());
        EXPECT_EQ(e.error().message(), parsed.error().message());
    }
    xml_schema s(string(xs("<xs:element name=\"a\" type=\"xs:int\"/>")));
    EXPECT_TRUE(s.validate(string("<a>1</a>")));
    EXPECT_FALSE(s.validate(string("<a>x</a>")));
    // a refusal names the component, with no place in a text
    auto bad = xml_schema::parse(string(xs("<xs:element name=\"a\" type=\"nope\"/>")));
    ASSERT_FALSE(bad);
    EXPECT_EQ(std::string(bad.error().message().as_string_view()).find("offset"), std::string::npos) << message(bad);
    EXPECT_NE(std::string(bad.error().message().as_string_view()).find("nope"), std::string::npos) << message(bad);
}

TEST(XmlSchema, ImportsAloneDeclareNothing) {
    auto s = xml_schema::parse(string(xs("<xs:import namespace=\"urn:a\"/><xs:import namespace=\"urn:b\" schemaLocation=\"http://example.com/b.xsd\"/>")));
    ASSERT_TRUE(s) << message(s);
    EXPECT_TRUE(s->elements().empty());
    EXPECT_FALSE(s->validate(string("<a xmlns=\"urn:a\"/>")));
}

TEST(XmlSchema, MaxOccursZeroAndUnbounded) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" minOccurs=\"0\" maxOccurs=\"0\"/>"
                                         "<xs:element name=\"b\" minOccurs=\"0\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>")));
    ASSERT_TRUE(s) << message(s);
    EXPECT_TRUE(s->validate(string("<r/>")));
    EXPECT_FALSE(s->validate(string("<r><a/></r>")));
    std::string many = "<r>";
    for (int i = 0; i < 10000; ++i) many += "<b/>";
    many += "</r>";
    EXPECT_TRUE(s->validate(string(many)));
}

// A repetition is a counter: maxOccurs of four billion is one particle and
// one count, the schema as small as with maxOccurs 2
TEST(XmlSchema, RepetitionsAreCounters) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:sequence maxOccurs=\"4294967295\"><xs:element name=\"a\" minOccurs=\"3\" maxOccurs=\"4294967295\"/>"
                                         "<xs:element name=\"b\"/></xs:sequence></xs:complexType></xs:element>")));
    ASSERT_TRUE(s) << message(s);
    EXPECT_TRUE(s->validate(string("<r><a/><a/><a/><b/><a/><a/><a/><a/><b/></r>")));
    EXPECT_FALSE(s->validate(string("<r><a/><a/><b/></r>")));
    auto t = s->type(string(), string());
    EXPECT_FALSE(t);   // anonymous: not in the model by name
    auto e = s->elements();
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].type, "(anonymous)");
}

// ---- documents through a file tree, against xmllint on the same files

TEST(XmlSchema, IncludeImportRedefineAgreeWithXmllint) {
    SKIP_WITHOUT_XMLLINT();
    std::vector<std::pair<std::string, std::string>> files = {
        {"main.xsd", xs("<xs:include schemaLocation=\"parts/types.xsd\"/><xs:include schemaLocation=\"parts/chameleon.xsd\"/>"
                        "<xs:import namespace=\"urn:o\" schemaLocation=\"other.xsd\"/>"
                        "<xs:redefine schemaLocation=\"parts/base.xsd\"><xs:complexType name=\"B\"><xs:complexContent><xs:extension base=\"t:B\"><xs:sequence><xs:element name=\"extra\" form=\"qualified\"/></xs:sequence></xs:extension></xs:complexContent></xs:complexType>"
                        "<xs:group name=\"G\"><xs:sequence><xs:group ref=\"t:G\"/><xs:element name=\"g2\" form=\"qualified\"/></xs:sequence></xs:group></xs:redefine>"
                        "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"n\" type=\"t:Num\" form=\"qualified\"/><xs:element name=\"c\" type=\"t:Cham\" form=\"qualified\"/>"
                        "<xs:element ref=\"o:x\"/><xs:element name=\"b\" type=\"t:B\" form=\"qualified\"/><xs:group ref=\"t:G\"/></xs:sequence></xs:complexType></xs:element>",
                        " targetNamespace=\"urn:t\" xmlns:t=\"urn:t\" xmlns:o=\"urn:o\" elementFormDefault=\"unqualified\"")},
        {"parts/types.xsd", xs("<xs:include schemaLocation=\"../main.xsd\"/><xs:simpleType name=\"Num\"><xs:restriction base=\"xs:int\"><xs:maxInclusive value=\"9\"/></xs:restriction></xs:simpleType>",
                               " targetNamespace=\"urn:t\"")},
        {"parts/chameleon.xsd", xs("<xs:simpleType name=\"Cham\"><xs:restriction base=\"Num\"><xs:minInclusive value=\"5\"/></xs:restriction></xs:simpleType>")},
        {"parts/base.xsd", xs("<xs:complexType name=\"B\"><xs:sequence><xs:element name=\"base\" form=\"qualified\"/></xs:sequence></xs:complexType>"
                              "<xs:group name=\"G\"><xs:sequence><xs:element name=\"g1\" form=\"qualified\"/></xs:sequence></xs:group>",
                              " targetNamespace=\"urn:t\"")},
        {"other.xsd", xs("<xs:element name=\"x\" type=\"xs:boolean\"/>", " targetNamespace=\"urn:o\"")},
    };
    std::string head = "<t:r xmlns:t=\"urn:t\" xmlns:o=\"urn:o\">";
    std::vector<std::string> docs = {
        head + "<t:n>3</t:n><t:c>7</t:c><o:x>true</o:x><t:b><t:base/><t:extra/></t:b><t:g1/><t:g2/></t:r>",
        head + "<t:n>10</t:n><t:c>7</t:c><o:x>true</o:x><t:b><t:base/><t:extra/></t:b><t:g1/><t:g2/></t:r>",
        head + "<t:n>3</t:n><t:c>4</t:c><o:x>true</o:x><t:b><t:base/><t:extra/></t:b><t:g1/><t:g2/></t:r>",
        head + "<t:n>3</t:n><t:c>7</t:c><o:x>maybe</o:x><t:b><t:base/><t:extra/></t:b><t:g1/><t:g2/></t:r>",
        head + "<t:n>3</t:n><t:c>7</t:c><o:x>true</o:x><t:b><t:base/></t:b><t:g1/><t:g2/></t:r>",
        head + "<t:n>3</t:n><t:c>7</t:c><o:x>true</o:x><t:b><t:base/><t:extra/></t:b><t:g1/></t:r>",
    };
    Oracle o = xmllint(files, docs);
    ASSERT_TRUE(o.compiled) << o.output;
    auto s = xml_schema::load(tree(files), string("main.xsd"));
    ASSERT_TRUE(s) << message(s);
    EXPECT_EQ(s->target_namespace(), "urn:t");
    for (size_t i = 0; i < docs.size(); ++i) {
        SCOPED_TRACE(docs[i]);
        Ours r = ours(*s, docs[i]);
        EXPECT_TRUE(r.agree) << r.disagreement;
        EXPECT_EQ(r.valid, o.valid[i]) << r.first << "\n" << o.output;
    }
    EXPECT_TRUE(o.valid[0]);
}

TEST(XmlSchema, LocationsStayInTheTree) {
    // above the tree's root: refused, as is an absolute path
    auto up = xml_schema::load(tree({{"a/s.xsd", xs("<xs:include schemaLocation=\"../../x.xsd\"/>")}}), string("a/s.xsd"));
    ASSERT_FALSE(up);
    EXPECT_NE(message(up).find("outside"), std::string::npos) << message(up);
    auto abs = xml_schema::load(tree({{"s.xsd", xs("<xs:include schemaLocation=\"/etc/x.xsd\"/>")}}), string("s.xsd"));
    EXPECT_FALSE(abs);
    // a network location: an import of the namespace alone, never fetched
    auto net = xml_schema::load(tree({{"s.xsd", xs("<xs:import namespace=\"urn:n\" schemaLocation=\"https://example.com/n.xsd\"/><xs:element name=\"a\"/>")}}), string("s.xsd"));
    EXPECT_TRUE(net) << message(net);
    // an include that is not there: refused; without a tree: refused
    EXPECT_FALSE(xml_schema::load(tree({{"s.xsd", xs("<xs:include schemaLocation=\"none.xsd\"/>")}}), string("s.xsd")));
    EXPECT_FALSE(xml_schema::parse(string(xs("<xs:include schemaLocation=\"none.xsd\"/>"))));
    // an import's location by the options' catalog
    schema_options o;
    o.locations[string("urn:o")] = string("o.xsd");
    auto cat = xml_schema::load(tree({{"s.xsd", xs("<xs:import namespace=\"urn:o\"/><xs:element name=\"a\"><xs:complexType><xs:sequence><xs:element ref=\"o:x\"/></xs:sequence></xs:complexType></xs:element>",
                                                   " xmlns:o=\"urn:o\"")},
                                       {"o.xsd", xs("<xs:element name=\"x\" type=\"xs:int\"/>", " targetNamespace=\"urn:o\"")}}),
                                 string("s.xsd"), o);
    ASSERT_TRUE(cat) << message(cat);
    EXPECT_TRUE(cat->validate(string("<a><x xmlns=\"urn:o\">1</x></a>")));
}

TEST(XmlSchema, MaxDocuments) {
    // a chain of includes longer than the limit
    std::vector<std::pair<std::string, std::string>> files;
    for (int i = 0; i < 20; ++i) files.emplace_back("s" + std::to_string(i) + ".xsd", xs("<xs:include schemaLocation=\"s" + std::to_string(i + 1) + ".xsd\"/>"));
    files.emplace_back("s20.xsd", xs(""));
    schema_options o;
    o.max_documents = 10;
    auto s = xml_schema::load(tree(files), string("s0.xsd"), o);
    ASSERT_FALSE(s);
    EXPECT_NE(message(s).find("max_documents"), std::string::npos);
    o.max_documents = 21;
    EXPECT_TRUE(xml_schema::load(tree(files), string("s0.xsd"), o));
}

TEST(XmlSchema, ParseAllSharesNamespaces) {
    vector<string> texts;
    texts.push_back(string(xs("<xs:import namespace=\"urn:o\"/><xs:element name=\"a\"><xs:complexType><xs:sequence><xs:element ref=\"o:x\"/></xs:sequence></xs:complexType></xs:element>", " xmlns:o=\"urn:o\"")));
    texts.push_back(string(xs("<xs:element name=\"x\" type=\"xs:date\"/>", " targetNamespace=\"urn:o\"")));
    auto s = xml_schema::parse_all(texts);
    ASSERT_TRUE(s) << message(s);
    EXPECT_TRUE(s->validate(string("<a><x xmlns=\"urn:o\">2026-10-18</x></a>")));
    EXPECT_FALSE(s->validate(string("<a><x xmlns=\"urn:o\">18.10.2026</x></a>")));
    EXPECT_EQ(s->elements().size(), 2u);
}

// ---- the validation's options and its report

TEST(XmlSchema, MaxViolationsAndPositions) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" maxOccurs=\"unbounded\"><xs:complexType><xs:sequence>"
                                         "<xs:element name=\"b\" type=\"xs:int\"/></xs:sequence></xs:complexType></xs:element></xs:sequence></xs:complexType></xs:element>")));
    ASSERT_TRUE(s) << message(s);
    std::string doc = "<r>\n  <a><b>1</b></a>\n  <a><b>x</b></a>\n  <a><b>y</b></a>\n</r>";
    auto all = s->validate(string(doc));
    ASSERT_FALSE(all);
    ASSERT_EQ(all.error().size(), 2u);
    EXPECT_EQ(all.error()[0].path, "/r/a[2]/b");
    EXPECT_EQ(all.error()[0].line, 3u);
    EXPECT_EQ(all.error()[0].column, 6u);
    EXPECT_EQ(all.error()[1].path, "/r/a[3]/b");
    EXPECT_EQ(all.error()[1].line, 4u);
    validate_options one;
    one.max_violations = 1;
    auto first = s->validate(string(doc), one);
    ASSERT_FALSE(first);
    ASSERT_EQ(first.error().size(), 2u);   // the first, and the stop at the second's place
    EXPECT_EQ(first.error()[0].path, "/r/a[2]/b");
    EXPECT_EQ(first.error()[1].message, "the validation stopped: 2 violations against max_violations 1");
    EXPECT_EQ(first.error()[1].path, "/r/a[3]/b");
    // the stream's places are the text's; a tree has none
    sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{doc});
    auto streamed = s->validate(io::reader(p));
    ASSERT_FALSE(streamed);
    ASSERT_EQ(streamed.error().size(), 2u);
    EXPECT_EQ(streamed.error()[1].line, 4u);
    EXPECT_EQ(streamed.error()[1].column, 6u);
    auto t = s->validate(*xml::parse(string(doc)));
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error()[0].line, 0u);
    EXPECT_EQ(t.error()[0].path, "/r/a[2]/b");
}

// The violation past max_violations stops the validation in its place, a
// last violation of its own naming the count, as json_schema's does (DESIGN
// 955 point 8, 969; RULES 5 "Nothing silent"): max_violations kept and the
// stop, the same by the text, a stream and a tree; 0 acts as 1; a document
// of exactly max_violations gives them all without a stop. On 13467c2cb the
// validation returned exactly max_violations, nothing marking the cut
TEST(XmlSchema, ValidateMarksTheStopPastMaxViolations) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:sequence>"
                                         "<xs:element name=\"b\" type=\"xs:int\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>")));
    ASSERT_TRUE(s) << message(s);
    const auto doc = [](size_t bad) {
        std::string d = "<r>";
        for (size_t i = 0; i < bad; ++i) d += "<b>x</b>";
        return d + "<b>1</b></r>";
    };
    const auto stop = [](size_t n, size_t m) {
        return "the validation stopped: " + std::to_string(n) + " violations against max_violations " + std::to_string(m);
    };
    const auto check = [&](const vector<schema_violation>& v, size_t cap, size_t bad, bool places) {
        ASSERT_EQ(v.size(), cap + 1) << cap;
        // the kept ones are b's own (its content not an xs:int), in order
        for (size_t i = 0; i < cap; ++i) {
            EXPECT_TRUE(std::string(v[i].message.as_string_view()).starts_with("the content of b: 'x'")) << i << ": " << v[i].message.as_string_view();
            EXPECT_EQ(v[i].path, i ? "/r/b[" + std::to_string(i + 1) + "]" : std::string("/r/b")) << i;
        }
        EXPECT_EQ(v[cap].message, stop(cap + 1, cap));
        // the place of the violation it stood for: the (cap + 1)-th b
        EXPECT_EQ(v[cap].path, "/r/b[" + std::to_string(cap + 1) + "]");
        if (places) {
            EXPECT_EQ(v[cap].line, 1u);
            EXPECT_EQ(v[cap].column, uint32_t(4 + 8 * cap));
        }
        (void)bad;
    };
    // the default, 100: 150 bad values give 100 and the stop
    {
        auto r = s->validate(string(doc(150)));
        ASSERT_FALSE(r);
        check(r.error(), 100, 150, true);
    }
    for (size_t m : {size_t(0), size_t(1), size_t(2), size_t(99)}) {
        const size_t cap = m ? m : 1;
        validate_options o;
        o.max_violations = m;
        const std::string d = doc(cap + 5);
        auto by_text = s->validate(string(d), o);
        ASSERT_FALSE(by_text);
        check(by_text.error(), cap, cap + 5, true);
        sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{d});
        auto by_stream = s->validate(io::reader(p), o);
        ASSERT_FALSE(by_stream);
        check(by_stream.error(), cap, cap + 5, true);
        auto by_tree = s->validate(*xml::parse(string(d)), o);
        ASSERT_FALSE(by_tree);
        check(by_tree.error(), cap, cap + 5, false);
    }
    // exactly max_violations, and one fewer: every one, no stop
    for (size_t bad : {size_t(3), size_t(2)}) {
        validate_options o;
        o.max_violations = 3;
        auto r = s->validate(string(doc(bad)), o);
        ASSERT_FALSE(r);
        ASSERT_EQ(r.error().size(), bad);
        EXPECT_TRUE(std::string(r.error().back().message.as_string_view()).starts_with("the content of b: 'x'"));
    }
    // a valid document under a cap of 1: nothing
    validate_options one;
    one.max_violations = 1;
    EXPECT_TRUE(s->validate(string(doc(0)), one));
    // SIZE_MAX: every one
    validate_options all;
    all.max_violations = SIZE_MAX;
    auto r = s->validate(string(doc(300)), all);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().size(), 300u);
}

TEST(XmlSchema, MessagesAndValuesAreCut) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\" type=\"xs:int\"/>")));
    ASSERT_TRUE(s);
    auto r = s->validate(string("<r>" + std::string(100000, 'x') + "</r>"));
    ASSERT_FALSE(r);
    EXPECT_LE(r.error()[0].message.size(), 512u);
}

TEST(XmlSchema, DepthLimitAndLaxRoot) {
    auto s = xml_schema::parse(string(xs("<xs:complexType name=\"T\"><xs:sequence><xs:element name=\"n\" type=\"T\" minOccurs=\"0\"/></xs:sequence></xs:complexType><xs:element name=\"n\" type=\"T\"/>")));
    ASSERT_TRUE(s) << message(s);
    auto nested = [](int depth) {
        std::string d;
        for (int i = 0; i < depth; ++i) d += "<n>";
        for (int i = 0; i < depth; ++i) d += "</n>";
        return d;
    };
    EXPECT_TRUE(s->validate(string(nested(64))));
    validate_options o;
    o.max_depth = 32;
    auto deep = s->validate(string(nested(64)), o);
    ASSERT_FALSE(deep);
    EXPECT_NE(std::string(deep.error()[0].message.as_string_view()).find("max_depth"), std::string::npos);
    validate_options lax;
    lax.lax_unknown_root = true;
    EXPECT_TRUE(s->validate(string("<other><n/></other>"), lax));
    EXPECT_FALSE(s->validate(string("<other/>")));
}

// validate_options::max_depth above the reader's 512: a document 600 deep
// is valid under max_depth 1000 by its text, its stream and its tree, and one
// deeper than max_depth is refused by the validator's own violation in all
// three. On 7348e34ea the text and the stream were read with xml::options'
// default max_depth (512): "the document is not well-formed" at 600 (the
// module review's C2)
TEST(XmlSchema, MaxDepthAboveTheReadersDefault) {
    auto s = xml_schema::parse(string(xs("<xs:complexType name=\"T\"><xs:sequence><xs:element name=\"n\" type=\"T\" minOccurs=\"0\"/></xs:sequence></xs:complexType><xs:element name=\"n\" type=\"T\"/>")));
    ASSERT_TRUE(s) << message(s);
    auto nested = [](int depth) {
        std::string d;
        for (int i = 0; i < depth; ++i) d += "<n>";
        for (int i = 0; i < depth; ++i) d += "</n>";
        return d;
    };
    xml::options deep_tree;
    deep_tree.max_depth = 2000;
    validate_options o;
    o.max_depth = 1000;
    for (int depth : {600, 1000}) {
        const std::string d = nested(depth);
        auto by_text = s->validate(string(d), o);
        EXPECT_TRUE(by_text) << depth << ": " << by_text.error()[0].message;
        sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{d});
        auto by_stream = s->validate(io::reader(p), o);
        EXPECT_TRUE(by_stream) << depth << ": " << by_stream.error()[0].message;
        auto tree = xml::parse(string(d), deep_tree);
        ASSERT_TRUE(tree);
        EXPECT_TRUE(s->validate(*tree, o)) << depth;
    }
    // one past max_depth: the validator's violation, not the reader's error
    const std::string d = nested(1001);
    auto by_text = s->validate(string(d), o);
    ASSERT_FALSE(by_text);
    EXPECT_NE(std::string(by_text.error()[0].message.as_string_view()).find("validate_options::max_depth"), std::string::npos) << by_text.error()[0].message;
    sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{d});
    auto by_stream = s->validate(io::reader(p), o);
    ASSERT_FALSE(by_stream);
    EXPECT_EQ(by_stream.error()[0].message, by_text.error()[0].message);
    auto tree = xml::parse(string(d), deep_tree);
    ASSERT_TRUE(tree);
    auto by_tree = s->validate(*tree, o);
    ASSERT_FALSE(by_tree);
    EXPECT_NE(std::string(by_tree.error()[0].message.as_string_view()).find("validate_options::max_depth"), std::string::npos) << by_tree.error()[0].message;
    // the largest max_depth: no reader past it
    validate_options most;
    most.max_depth = UINT32_MAX;
    EXPECT_TRUE(s->validate(string(nested(600)), most));
}

TEST(XmlSchema, NotWellFormedIsAViolation) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"/>")));
    ASSERT_TRUE(s);
    auto r = s->validate(string("<r><a></r>"));
    ASSERT_FALSE(r);
    EXPECT_NE(std::string(r.error().back().message.as_string_view()).find("well-formed"), std::string::npos);
    EXPECT_GT(r.error().back().line, 0u);
}

// ---- the model

TEST(XmlSchema, ModelForTools) {
    auto s = xml_schema::parse(string(xs("<xs:group name=\"G\"><xs:sequence><xs:element name=\"g\"/></xs:sequence></xs:group>"
                                         "<xs:complexType name=\"T\"><xs:sequence><xs:group ref=\"t:G\"/><xs:choice minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:group ref=\"t:G\"/><xs:any namespace=\"##other\"/></xs:choice></xs:sequence>"
                                         "<xs:attribute name=\"id\" type=\"xs:ID\" use=\"required\"/><xs:attribute name=\"v\" default=\"1\"/></xs:complexType>"
                                         "<xs:simpleType name=\"S\"><xs:restriction base=\"xs:decimal\"><xs:totalDigits value=\"5\"/><xs:minExclusive value=\"0\"/><xs:enumeration value=\"1\"/><xs:enumeration value=\"2.5\"/></xs:restriction></xs:simpleType>"
                                         "<xs:simpleType name=\"L\"><xs:list itemType=\"t:S\"/></xs:simpleType>"
                                         "<xs:element name=\"e\" type=\"t:T\" nillable=\"true\"/><xs:element name=\"f\" substitutionGroup=\"t:e\"/>",
                                         " targetNamespace=\"urn:t\" xmlns:t=\"urn:t\"")));
    ASSERT_TRUE(s) << message(s);
    auto els = s->elements();
    ASSERT_EQ(els.size(), 2u);
    EXPECT_EQ(els[0].name, "e");
    EXPECT_EQ(els[0].namespace_uri, "urn:t");
    EXPECT_EQ(els[0].type, "{urn:t}T");
    EXPECT_TRUE(els[0].nillable);
    EXPECT_EQ(els[1].substitution_group, "{urn:t}e");
    EXPECT_EQ(els[1].type, "{urn:t}T");   // the head's type
    auto t = s->type(string("urn:t"), string("T"));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->kind, schema_type::variety::complex_element_only);
    EXPECT_EQ(t->base, "xs:anyType");
    ASSERT_TRUE(t->content);
    ASSERT_EQ(t->content->children.size(), 2u);
    // the named group written once, by its name the second time
    const schema_particle& first = t->content->children[0].children[0];
    EXPECT_EQ(first.element, "{urn:t}G");
    EXPECT_EQ(first.children.size(), 1u);
    const schema_particle& choice = t->content->children[1];
    EXPECT_EQ(choice.kind, schema_particle::term::choice);
    EXPECT_EQ(choice.min, 0u);
    EXPECT_EQ(choice.max, UINT64_MAX);
    EXPECT_EQ(choice.children[0].children[0].element, "{urn:t}G");
    EXPECT_TRUE(choice.children[0].children[0].children.empty());
    EXPECT_EQ(choice.children[1].kind, schema_particle::term::any);
    ASSERT_EQ(t->attributes.size(), 2u);
    bool id = false;
    for (auto& a : t->attributes) {
        if (a.name == "id") {
            id = true;
            EXPECT_TRUE(a.required);
            EXPECT_EQ(a.type, "xs:ID");
        } else {
            EXPECT_EQ(a.default_value, optional<string>(string("1")));
        }
    }
    EXPECT_TRUE(id);
    auto st = s->type(string("urn:t"), string("S"));
    ASSERT_TRUE(st);
    EXPECT_EQ(st->kind, schema_type::variety::simple);
    EXPECT_EQ(st->total_digits, optional<uint32_t>(5u));
    EXPECT_EQ(st->min_exclusive, optional<string>(string("0")));
    ASSERT_EQ(st->enumeration.size(), 2u);
    EXPECT_EQ(st->enumeration[1], "2.5");
    auto l = s->type(string("urn:t"), string("L"));
    ASSERT_TRUE(l);
    EXPECT_EQ(l->item_type, "{urn:t}S");
}

// ---- what the specification asks the schema to be

TEST(XmlSchema, SchemaConstraints) {
    auto refused = [](const std::string& body) {
        auto s = xml_schema::parse(string(xs(body)));
        return s ? std::string() : std::string(s.error().message().as_string_view());
    };
    // Unique Particle Attribution (Part 1, 3.8.6): a choice of one name
    // twice, an optional particle before the same name, a repetition that
    // continues where the next particle starts, a wildcard and a name
    EXPECT_NE(refused("<xs:element name=\"r\"><xs:complexType><xs:choice><xs:element name=\"a\"/><xs:element name=\"a\"/></xs:choice></xs:complexType></xs:element>"), "");
    EXPECT_NE(refused("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" minOccurs=\"0\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), "");
    EXPECT_NE(refused("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:sequence maxOccurs=\"2\"><xs:element name=\"a\"/><xs:element name=\"b\" minOccurs=\"0\"/></xs:sequence><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), "");
    EXPECT_NE(refused("<xs:element name=\"r\"><xs:complexType><xs:choice><xs:any/><xs:element name=\"a\"/></xs:choice></xs:complexType></xs:element>"), "");
    // not competing: one name in sequence, a name after a repetition of another
    EXPECT_EQ(refused("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), "");
    EXPECT_EQ(refused("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" maxOccurs=\"9\"/><xs:element name=\"b\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), "");
    // Element Declarations Consistent (Part 1, 3.8.6)
    EXPECT_NE(refused("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" type=\"xs:int\"/><xs:element name=\"b\"/><xs:element name=\"a\" type=\"xs:string\"/></xs:sequence></xs:complexType></xs:element>"), "");
    // xs:all only at the top
    EXPECT_NE(refused("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:all><xs:element name=\"a\"/></xs:all></xs:sequence></xs:complexType></xs:element>"), "");
    // derivations: final, circles, a list of lists
    EXPECT_NE(refused("<xs:simpleType name=\"a\" final=\"restriction\"><xs:restriction base=\"xs:int\"/></xs:simpleType><xs:simpleType name=\"b\"><xs:restriction base=\"a\"/></xs:simpleType>"), "");
    EXPECT_NE(refused("<xs:complexType name=\"a\"><xs:complexContent><xs:extension base=\"b\"/></xs:complexContent></xs:complexType><xs:complexType name=\"b\"><xs:complexContent><xs:extension base=\"a\"/></xs:complexContent></xs:complexType>"), "");
    EXPECT_NE(refused("<xs:simpleType name=\"l\"><xs:list itemType=\"xs:NMTOKENS\"/></xs:simpleType>"), "");
    EXPECT_NE(refused("<xs:element name=\"a\" substitutionGroup=\"b\"/><xs:element name=\"b\" substitutionGroup=\"a\"/>"), "");
    EXPECT_NE(refused("<xs:element name=\"a\" type=\"xs:int\"/><xs:element name=\"b\" type=\"xs:string\" substitutionGroup=\"a\"/>"), "");
    // facets that do not narrow their base
    EXPECT_NE(refused("<xs:simpleType name=\"a\"><xs:restriction base=\"xs:byte\"><xs:maxInclusive value=\"200\"/></xs:restriction></xs:simpleType>"), "");
    EXPECT_NE(refused("<xs:simpleType name=\"a\"><xs:restriction base=\"xs:token\"><xs:whiteSpace value=\"preserve\"/></xs:restriction></xs:simpleType>"), "");
    EXPECT_EQ(refused("<xs:simpleType name=\"a\"><xs:restriction base=\"xs:decimal\"><xs:maxExclusive value=\"10\"/></xs:restriction></xs:simpleType>"
                      "<xs:simpleType name=\"b\"><xs:restriction base=\"a\"><xs:maxExclusive value=\"10\"/></xs:restriction></xs:simpleType>"), "");
}

// ---- costs and limits

// A content model's tables grow faster than the schema where optional
// groups nest: they are charged to a budget of the schema's size, and a
// schema past it is refused at once, never compiled for minutes
TEST(XmlSchema, NestedOptionalGroupsAreBounded) {
    // 200 named groups, each an optional element then the next group: the
    // first sets are 200 + 199 + ... entries; within the budget
    auto chain = [](int n) {
        std::string b;
        for (int i = 0; i < n; ++i) {
            b += "<xs:group name=\"g" + std::to_string(i) + "\"><xs:sequence><xs:element name=\"e" + std::to_string(i) + "\" minOccurs=\"0\"/>";
            if (i + 1 < n) b += "<xs:group ref=\"g" + std::to_string(i + 1) + "\"/>";
            b += "</xs:sequence></xs:group>";
        }
        b += "<xs:element name=\"r\"><xs:complexType><xs:group ref=\"g0\"/></xs:complexType></xs:element>";
        return b;
    };
    auto ok = xml_schema::parse(string(xs(chain(100))));
    ASSERT_TRUE(ok) << message(ok);
    EXPECT_TRUE(ok->validate(string("<r><e3/><e70/></r>")));
    EXPECT_FALSE(ok->validate(string("<r><e70/><e3/></r>")));
    // deeper than the matcher's frames allow: refused by name
    auto deep = xml_schema::parse(string(xs(chain(400))));
    ASSERT_FALSE(deep);
    EXPECT_NE(message(deep).find("deeper"), std::string::npos) << message(deep);
}

// Identity constraints at every level of a deep document: each element
// matched against every scope open is charged to the validation's budget
TEST(XmlSchema, IdentityWorkIsBounded) {
    auto s = xml_schema::parse(string(xs("<xs:complexType name=\"T\"><xs:sequence><xs:element ref=\"n\" minOccurs=\"0\"/></xs:sequence><xs:attribute name=\"k\"/></xs:complexType>"
                                         "<xs:element name=\"n\" type=\"T\"><xs:unique name=\"u\"><xs:selector xpath=\".//n\"/><xs:field xpath=\"@k\"/></xs:unique></xs:element>")));
    ASSERT_TRUE(s) << message(s);
    std::string d;
    for (int i = 0; i < 500; ++i) d += "<n k=\"" + std::to_string(i) + "\">";
    for (int i = 0; i < 500; ++i) d += "</n>";
    // 500 levels: 125 000 selector matches, under the budget; a duplicate is found
    EXPECT_TRUE(s->validate(string(d)));
    // the outer scope selects both inner elements (.//n: descendants)
    std::string dup = "<n k=\"0\"><n k=\"1\"><n k=\"1\"/></n></n>";
    EXPECT_FALSE(s->validate(string(dup)));
}

// A violation's path is cut to its last 512 bytes ("..." in front): a
// document of long names nested deep, with a violation at each of many
// leaves, never copies the whole path into each violation
TEST(XmlSchema, ViolationPathsAreCut) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:any processContents=\"lax\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>"
                                         "<xs:element name=\"v\" type=\"xs:int\"/>")));
    ASSERT_TRUE(s) << message(s);
    std::string doc = "<r>", close;
    for (int i = 0; i < 40; ++i) {
        std::string name = "n" + std::to_string(i) + std::string(2000, 'x');
        doc += "<" + name + ">";
        close = "</" + name + ">" + close;
    }
    for (int i = 0; i < 10; ++i) doc += "<v>bad</v>";
    doc += close + "</r>";
    validate_options o;
    o.max_violations = 1000;
    for (int pass = 0; pass < 3; ++pass) {
        expected<void, vector<schema_violation>> r;
        if (pass == 0) r = s->validate(string(doc), o);
        sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{doc});
        if (pass == 1) r = s->validate(io::reader(p), o);
        if (pass == 2) r = s->validate(*xml::parse(string(doc)), o);
        ASSERT_FALSE(r);
        ASSERT_EQ(r.error().size(), 10u);
        for (auto& v : r.error()) {
            std::string path(v.path.as_string_view());
            EXPECT_LE(path.size(), 512u);
            EXPECT_TRUE(path.starts_with("...")) << path.substr(0, 80);
            EXPECT_TRUE(path.ends_with("/v") || path.ends_with("]")) << path.substr(path.size() > 40 ? path.size() - 40 : 0);
        }
        EXPECT_TRUE(std::string(r.error()[1].path.as_string_view()).ends_with("/v[2]"));
    }
    // a short path stays whole
    auto short_one = s->validate(string("<r><a><v>x</v></a></r>"));
    ASSERT_FALSE(short_one);
    EXPECT_EQ(short_one.error()[0].path, "/r/a/v");
}

// A union of unions is one list of members, each tried once: a union that
// names its member union twice, 30 levels deep, costs a value two tries,
// never 2^30 (the compile flattens the members; a value refused by every
// member is refused at once)
TEST(XmlSchema, UnionsOfUnionsAreFlat) {
    std::string b = "<xs:simpleType name=\"u0\"><xs:union memberTypes=\"xs:int xs:boolean\"/></xs:simpleType>";
    for (int k = 1; k <= 30; ++k) {
        b += "<xs:simpleType name=\"u" + std::to_string(k) + "\"><xs:union memberTypes=\"u" + std::to_string(k - 1) + " u" + std::to_string(k - 1) + "\"/></xs:simpleType>";
    }
    b += "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"v\" type=\"u30\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>";
    auto s = xml_schema::parse(string(xs(b)));
    ASSERT_TRUE(s) << message(s);
    EXPECT_TRUE(s->validate(string("<r><v>1</v><v>true</v></r>")));
    auto bad = s->validate(string("<r><v>x</v><v>y</v></r>"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().size(), 2u);
    // the model keeps the members as written
    auto t = s->type(string(), string("u30"));
    ASSERT_TRUE(t);
    EXPECT_EQ(t->member_types.size(), 2u);
}

namespace {
    // A schema compiled by the library's own compiler (src/), for the work
    // counters of a value's check (XsdContext::work)
    struct Compiled {
        sgcl::encoding::detail::XsdSet set;
        std::string error;

        explicit Compiled(const std::string& text) {
            error = sgcl::encoding::detail::xsd_compile({{text, ""}}, schema_options{}, set);
        }

        // The work one value of the named type took, and whether it is valid
        std::pair<uint64_t, bool> check(const std::string& type, const std::string& text) const {
            using namespace sgcl::encoding::detail;
            auto it = set.s.global_types.find(type);
            if (it == set.s.global_types.end()) return {0, false};
            XsdContext c = xsd_context(set);
            uint64_t work = 0;
            c.work = &work;
            XsdValue v;
            bool ok = xsd_validate(set.s, it->second, text, c, v).empty();
            return {work, ok};
        }
    };
}

// The work counted: a union of unions 30 deep (each naming the one below
// twice) tries its two members once each, whatever the depth (2^30 tries
// before the members were flattened); a union of restricted unions, which
// stay members of their own, is held to MaxUnionCost (65 536) checks a value
// at compile
TEST(XmlSchema, UnionWorkIsCounted) {
    std::string b = "<xs:simpleType name=\"u0\"><xs:union memberTypes=\"xs:int xs:boolean\"/></xs:simpleType>";
    for (int k = 1; k <= 30; ++k) {
        b += "<xs:simpleType name=\"u" + std::to_string(k) + "\"><xs:union memberTypes=\"u" + std::to_string(k - 1) + " u" + std::to_string(k - 1) + "\"/></xs:simpleType>";
    }
    Compiled flat(xs(b));
    ASSERT_EQ(flat.error, "");
    auto [bad, bad_ok] = flat.check("u30", "x");
    EXPECT_FALSE(bad_ok);
    EXPECT_EQ(bad, 2u);   // xs:int, xs:boolean: a try each
    auto [good, good_ok] = flat.check("u30", "true");
    EXPECT_TRUE(good_ok);
    EXPECT_EQ(good, 2u);
    // restricted unions: two of each level, each a member of the next
    std::string r = "<xs:simpleType name=\"v0\"><xs:union memberTypes=\"xs:int xs:boolean\"/></xs:simpleType>";
    for (int k = 1; k <= 20; ++k) {
        std::string below = "v" + std::to_string(k - 1);
        r += "<xs:simpleType name=\"p" + std::to_string(k) + "\"><xs:restriction base=\"" + below + "\"><xs:pattern value=\".*\"/></xs:restriction></xs:simpleType>";
        r += "<xs:simpleType name=\"q" + std::to_string(k) + "\"><xs:restriction base=\"" + below + "\"><xs:pattern value=\".+\"/></xs:restriction></xs:simpleType>";
        r += "<xs:simpleType name=\"v" + std::to_string(k) + "\"><xs:union memberTypes=\"p" + std::to_string(k) + " q" + std::to_string(k) + "\"/></xs:simpleType>";
    }
    Compiled doubling(xs(r));
    EXPECT_NE(doubling.error.find("65536 checks"), std::string::npos) << doubling.error;
    // 12 levels: 2^13 checks a value at most, compiled; a refused value takes them
    std::string twelve = r.substr(0, r.find("<xs:simpleType name=\"p13\""));
    Compiled some(xs(twelve));
    ASSERT_EQ(some.error, "");
    auto [w, ok] = some.check("v12", "x");
    EXPECT_FALSE(ok);
    EXPECT_LE(w, uint64_t(1) << 14);
    EXPECT_GE(w, uint64_t(1) << 12);
}

// An enumeration is found by a binary search among its values' keys: a
// value of 50 000 costs ~17 steps (it was a comparison with every value);
// equal values of other spellings are found (1.0 and 1 of a decimal, a
// date in another time zone, -P0D and P0D)
TEST(XmlSchema, EnumerationWorkIsCounted) {
    std::string b = "<xs:simpleType name=\"e\"><xs:restriction base=\"xs:decimal\">";
    for (int i = 0; i < 50000; ++i) b += "<xs:enumeration value=\"" + std::to_string(i) + ".5\"/>";
    b += "</xs:restriction></xs:simpleType>";
    b += "<xs:simpleType name=\"d\"><xs:restriction base=\"xs:dateTime\"><xs:enumeration value=\"2026-01-01T12:00:00Z\"/></xs:restriction></xs:simpleType>";
    b += "<xs:simpleType name=\"u\"><xs:restriction base=\"xs:duration\"><xs:enumeration value=\"-P0D\"/></xs:restriction></xs:simpleType>";
    b += "<xs:simpleType name=\"s\"><xs:restriction base=\"xs:anyURI\"><xs:enumeration value=\"urn:a\"/></xs:restriction></xs:simpleType>";
    Compiled c(xs(b));
    ASSERT_EQ(c.error, "");
    auto [w1, in] = c.check("e", "49999.50");
    EXPECT_TRUE(in);
    EXPECT_LE(w1, 18u);
    auto [w2, out] = c.check("e", "7");
    EXPECT_FALSE(out);
    EXPECT_LE(w2, 18u);
    EXPECT_TRUE(c.check("d", "2026-01-01T14:00:00+02:00").second);
    EXPECT_FALSE(c.check("d", "2026-01-01T12:00:00").second);
    EXPECT_TRUE(c.check("u", "PT0S").second);
    EXPECT_TRUE(c.check("s", "urn:a").second);
}

// Many patterns in one step cost a value their count times its length:
// charged to the validation's budget, which stops a document whose values
// would take more than its size allows
TEST(XmlSchema, PatternWorkIsBounded) {
    std::string b = "<xs:simpleType name=\"p\"><xs:restriction base=\"xs:string\">";
    for (int i = 0; i < 2000; ++i) b += "<xs:pattern value=\"q" + std::to_string(i) + "[a-z]+\"/>";
    b += "</xs:restriction></xs:simpleType><xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"v\" type=\"p\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>";
    auto s = xml_schema::parse(string(xs(b)));
    ASSERT_TRUE(s) << message(s);
    EXPECT_TRUE(s->validate(string("<r><v>q1999abc</v><v>q0x</v></r>")));
    std::string doc = "<r>";
    for (int i = 0; i < 20000; ++i) doc += "<v>q1999abc</v>";
    doc += "</r>";
    auto r = s->validate(string(doc));
    ASSERT_FALSE(r);
    EXPECT_NE(std::string(r.error().back().message.as_string_view()).find("more work than its size allows"), std::string::npos) << std::string(r.error().back().message.as_string_view());
}

// A pattern written again is found by its text before any work: 1000 types
// of one pattern of 150 \p{L} (a schema of 0.86 MB; the translation is some
// 1.6 MB of ranges) translate it once, as 500 do (5ced9763c translated every
// copy again before it looked the translation up, uncharged: 500 copies took
// 7.6 s to compile, 2000 30 s)
TEST(XmlSchema, RepeatedPatternsTranslateOnce) {
    auto schema = [](int n) {
        std::string p;
        for (int k = 0; k < 150; ++k) p += "\\p{L}";
        std::string b;
        for (int i = 0; i < n; ++i) {
            b += "<xs:simpleType name=\"t" + std::to_string(i) + "\"><xs:restriction base=\"xs:string\"><xs:pattern value=\"" + p + "\"/></xs:restriction></xs:simpleType>";
        }
        return xs(b);
    };
    Compiled some(schema(500)), more(schema(1000));
    ASSERT_EQ(some.error, "");
    ASSERT_EQ(more.error, "");
    EXPECT_GT(some.set.translated, 150u * 1000u);
    EXPECT_EQ(more.set.translated, some.set.translated);
    EXPECT_EQ(more.set.patterns.size(), 1u);
}

namespace {
    // The steps a validation of the text took (its budget's), and its verdict
    std::pair<uint64_t, bool> steps(const Compiled& c, const std::string& doc) {
        vector<schema_violation> out;
        uint64_t work = 0;
        sgcl::encoding::detail::xsd_validate_text(c.set, string(doc), validate_options{}, out, &work);
        return {work, out.empty()};
    }

    std::string repeated(const std::string& element, size_t n, const std::string& tail = "") {
        std::string d = "<r>";
        for (size_t i = 0; i < n; ++i) d += element;
        return d + tail + "</r>";
    }
}

// Where the counts split, the counts a repetition may have are ranges,
// merged, and a range held to its smallest count that meets the minimum
// (a smaller count allows all a larger one does): W3C particlesZ034/Z036's
// models, (a+){1,100} and (a+){1,1000} and the choices around such a
// sequence, keep one set of counts whatever the number of a. 100 000 a are
// valid in each (Part 1, 3.9.4: the inner repetition takes them all in one
// iteration, at most 10^8 in the last model), on all three paths, and the
// steps an element are the same for {1,100} and {1,1000} (d19e763a8:
// every one stopped by the budget, at a[454] for {1,100}, a[255] for
// {1,1000}); an invalid document is refused for its fault, not stopped
TEST(XmlSchema, SplitCountsAreRanges) {
    const std::string a = "<xs:element name=\"a\" maxOccurs=\"unbounded\"/>";
    auto schema = [](const std::string& model) {
        return xs("<xs:element name=\"r\"><xs:complexType>" + model + "</xs:complexType></xs:element>");
    };
    const std::string models[] = {
        "<xs:sequence maxOccurs=\"100\">" + a + "</xs:sequence>",
        "<xs:sequence maxOccurs=\"1000\">" + a + "</xs:sequence>",
        "<xs:choice maxOccurs=\"100000\"><xs:sequence maxOccurs=\"100000000\">" + a + "</xs:sequence><xs:element name=\"b\"/></xs:choice>",
        "<xs:choice maxOccurs=\"unbounded\"><xs:sequence maxOccurs=\"100000000\"><xs:element name=\"a\" maxOccurs=\"100000000\"/></xs:sequence><xs:element name=\"b\"/></xs:choice>",
    };
    const size_t n = 100000;
    const std::string doc = repeated("<a/>", n);
    uint64_t first = 0;
    for (size_t m = 0; m < std::size(models); ++m) {
        SCOPED_TRACE(models[m]);
        Compiled c(schema(models[m]));
        ASSERT_EQ(c.error, "");
        auto [work, valid] = steps(c, doc);
        EXPECT_TRUE(valid);
        EXPECT_LE(work / n, 64u);
        if (m == 0) first = work;
        if (m == 1) EXPECT_EQ(work, first);
        auto s = xml_schema::parse(string(schema(models[m])));
        ASSERT_TRUE(s) << message(s);
        Ours r = ours(*s, doc);
        EXPECT_TRUE(r.agree) << r.disagreement;
        EXPECT_TRUE(r.valid) << r.first;
        Ours bad = ours(*s, repeated("<a/>", n, "<c/>"));
        EXPECT_TRUE(bad.agree) << bad.disagreement;
        EXPECT_FALSE(bad.valid);
        EXPECT_EQ(bad.first.find("the validation stopped"), std::string::npos) << bad.first;
    }
}

// Where the counts split, the boxes of ranges of counts are held to
// MaxSplitRanges (2^14 ranges) whatever the budget; the validation stops
// with a violation at the cap, at the element that would pass it, in every
// path. Seven levels of {1,9} around one element keep at most 8 boxes (3000
// a, valid: at most 9^7; 1 MB of an attribute ahead gives the budget their
// work takes), while 200 nested repetitions of up to 2 around an a{1,2}
// make, at the second a, 200 boxes of 201 ranges (each repetition's restart
// is one, none allows for another): past the cap
TEST(XmlSchema, SplitCountsStopAtTheirCap) {
    auto nested = [](int levels, const char* occurs) {
        std::string m = std::string("<xs:element name=\"a\" minOccurs=\"1\" ") + occurs + "/>";
        for (int k = 0; k < levels; ++k) m = std::string("<xs:sequence minOccurs=\"1\" ") + occurs + ">" + m + "</xs:sequence>";
        return xs("<xs:element name=\"r\"><xs:complexType><xs:sequence>" + m + "</xs:sequence><xs:attribute name=\"pad\" type=\"xs:string\"/></xs:complexType></xs:element>");
    };
    std::string pad = "<r pad=\"" + std::string(size_t(1) << 20, 'x') + "\">";
    auto seven = xml_schema::parse(string(nested(6, "maxOccurs=\"9\"")));
    ASSERT_TRUE(seven) << message(seven);
    EXPECT_TRUE(seven->validate(string("<r><a/><a/><a/></r>")));
    Ours r = ours(*seven, repeated("<a/>", 3000).replace(0, 3, pad));
    EXPECT_TRUE(r.agree) << r.disagreement;
    EXPECT_TRUE(r.valid) << r.first;
    auto deep = xml_schema::parse(string(nested(200, "maxOccurs=\"2\"")));
    ASSERT_TRUE(deep) << message(deep);
    EXPECT_TRUE(deep->validate(string("<r><a/></r>")));
    Ours d = ours(*deep, pad + "<a/><a/><a/></r>");
    EXPECT_TRUE(d.agree) << d.disagreement;
    EXPECT_FALSE(d.valid);
    EXPECT_NE(d.first.find("the content model's counts split into more than 16384 ranges"), std::string::npos) << d.first;
}

// validate(const xml&) checks the tree's characters as read: a tree read
// with the default options has dropped white space beside a processing
// instruction, which changes plain text values too (a length=1 string):
// read with keep_whitespace for the verdict of the text (the header's
// line; xmllint takes the text's)
TEST(XmlSchema, DefaultTreeDropsWhiteSpaceBesideAnInstruction) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"v\"><xs:simpleType><xs:restriction base=\"xs:string\"><xs:length value=\"1\"/></xs:restriction></xs:simpleType></xs:element>")));
    ASSERT_TRUE(s) << message(s);
    for (const char* text : {"<v> <?p?>5</v>", "<v>5<?p?> </v>"}) {
        SCOPED_TRACE(text);
        EXPECT_FALSE(s->validate(string(text)));
        xml::options keep;
        keep.keep_whitespace = true;
        auto kept = xml::parse(string(text), keep);
        ASSERT_TRUE(kept);
        EXPECT_FALSE(s->validate(*kept));
        auto dropped = xml::parse(string(text));
        ASSERT_TRUE(dropped);
        EXPECT_TRUE(s->validate(*dropped));
    }
}

// A copy of the XML namespace's schema in the set (xml.xsd, as XHTML,
// SOAP 1.2 and SAML import it): its declarations take the place of the
// built-in xml: attributes; against xmllint on the same files
TEST(XmlSchema, XmlNamespaceSchemaInTheSet) {
    // the attributes of the XML namespace as its schema declares them (the
    // shapes of http://www.w3.org/2001/xml.xsd, written here)
    std::string xml_xsd = std::string("<xs:schema ") + Xs + " targetNamespace=\"http://www.w3.org/XML/1998/namespace\" xml:lang=\"en\">"
                          "<xs:attribute name=\"lang\"><xs:simpleType><xs:union memberTypes=\"xs:language\"><xs:simpleType><xs:restriction base=\"xs:string\"><xs:enumeration value=\"\"/>"
                          "</xs:restriction></xs:simpleType></xs:union></xs:simpleType></xs:attribute>"
                          "<xs:attribute name=\"space\"><xs:simpleType><xs:restriction base=\"xs:NCName\"><xs:enumeration value=\"default\"/><xs:enumeration value=\"preserve\"/></xs:restriction></xs:simpleType></xs:attribute>"
                          "<xs:attribute name=\"base\" type=\"xs:anyURI\"/><xs:attribute name=\"id\" type=\"xs:ID\"/>"
                          "<xs:attributeGroup name=\"specialAttrs\"><xs:attribute ref=\"xml:base\"/><xs:attribute ref=\"xml:lang\"/><xs:attribute ref=\"xml:space\"/><xs:attribute ref=\"xml:id\"/></xs:attributeGroup>"
                          "</xs:schema>";
    std::string main = xs("<xs:import namespace=\"http://www.w3.org/XML/1998/namespace\" schemaLocation=\"xml.xsd\"/>"
                          "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"p\" minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:complexType><xs:attributeGroup ref=\"xml:specialAttrs\"/></xs:complexType></xs:element></xs:sequence>"
                          "<xs:attribute ref=\"xml:lang\"/></xs:complexType></xs:element>");
    std::vector<std::string> docs = {"<r xml:lang=\"en\"/>", "<r xml:lang=\"\"/>", "<r xml:lang=\"not a language\"/>", "<r><p xml:space=\"preserve\" xml:id=\"a\"/><p xml:space=\"keep\"/></r>",
                                     "<r><p xml:id=\"a\"/><p xml:id=\"a\"/></r>", "<r><p xml:base=\"x\"/></r>"};
    auto s = xml_schema::load(tree({{"main.xsd", main}, {"xml.xsd", xml_xsd}}), string("main.xsd"));
    ASSERT_TRUE(s) << message(s);
    auto both = xml_schema::parse_all(vector<string>{string(main), string(xml_xsd)});
    ASSERT_TRUE(both) << message(both);
    if (have_xmllint()) {
        Oracle o = xmllint({{"main.xsd", main}, {"xml.xsd", xml_xsd}}, docs);
        ASSERT_TRUE(o.compiled) << o.output;
        for (size_t i = 0; i < docs.size(); ++i) {
            SCOPED_TRACE(docs[i]);
            Ours r = ours(*s, docs[i]);
            EXPECT_TRUE(r.agree) << r.disagreement;
            EXPECT_EQ(r.valid, o.valid[i]) << r.first << "\n" << o.output;
            EXPECT_EQ(ours(*both, docs[i]).valid, o.valid[i]);
        }
    }
    // without the document the built-in attributes stand in for it
    auto alone = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:attribute ref=\"xml:lang\"/></xs:complexType></xs:element>")));
    ASSERT_TRUE(alone) << message(alone);
    EXPECT_TRUE(alone->validate(string("<r xml:lang=\"en\"/>")));
}

// Nothing recurses on the documents: a schema of nested anonymous types and
// a deep document, compiled and validated on a 128 KB stack
TEST(XmlSchema, SmallStack) {
    std::string body;
    // 150 levels: 450 elements deep, within the XML reader's 512
    for (int i = 0; i < 150; ++i) body += "<xs:element name=\"e\"><xs:complexType><xs:sequence>";
    for (int i = 0; i < 150; ++i) body += "</xs:sequence></xs:complexType></xs:element>";
    std::string schema = xs(body);
    std::string doc;
    for (int i = 0; i < 150; ++i) doc += "<e>";
    for (int i = 0; i < 150; ++i) doc += "</e>";
    std::atomic<int> outcome{0};
    small_stack::on_stack(
        [&] {
            auto s = xml_schema::parse(string(schema));
            if (!s) {
                outcome = 1;
                return;
            }
            outcome = s->validate(string(doc)) ? 2 : 3;
        },
        128 * 1024);
    EXPECT_EQ(outcome.load(), 2);
}

// One set, many tasks on the scheduler's threads (the handle passed by
// value into each coroutine's frame)
TEST(XmlSchema, SharedAcrossThreads) {
    auto s = xml_schema::parse(string(xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" type=\"xs:int\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>")));
    ASSERT_TRUE(s);
    sgcl::vector<sgcl::async::task<int>> tasks;
    for (int t = 0; t < 8; ++t) {
        tasks.push_back(sgcl::async::spawn([](xml_schema mine) -> sgcl::async::task<int> {
            int ok = 0;
            for (int i = 0; i < 50; ++i) {
                ok += mine.validate(string("<r><a>1</a><a>2</a></r>")).has_value() && !mine.validate(string("<r><a>x</a></r>")).has_value();
                co_await sgcl::async::yield();
            }
            co_return ok;
        }(*s)));
    }
    for (auto& t : tasks) {
        EXPECT_EQ(t.wait(), 50);
    }
    sgcl::async::scheduler::stop();
}
