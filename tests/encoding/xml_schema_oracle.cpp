//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML Schema 1.0 against xmllint (libxml2 2.9, /usr/bin/xmllint): each case
// a schema and documents; whether the schema compiles and whether each
// document validates are xmllint's, and the library's three paths (tree,
// text, a stream in pieces) agree with each other. Where libxml2 departs
// from the specification the case says so, with the clause that settles it,
// and the expected verdict is the specification's (pitfall 2).
#include <tests/encoding/xml_schema_common.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>

using namespace xsd_test;

namespace {
    struct Case {
        const char* name;
        std::string schema;
        std::vector<std::string> docs;
    };

    std::string xs(const std::string& body, const std::string& attrs = "") {
        return "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\"" + attrs + ">" + body + "</xs:schema>";
    }

    // An element v of a simple type, and documents of each value
    Case values(const char* name, const std::string& type, const std::vector<std::string>& vs) {
        Case c{name, xs("<xs:element name=\"v\">" + type + "</xs:element>"), {}};
        for (auto& v : vs) c.docs.push_back("<v>" + v + "</v>");
        return c;
    }

    std::string simple(const std::string& base, const std::string& facets) {
        return "<xs:simpleType><xs:restriction base=\"" + base + "\">" + facets + "</xs:restriction></xs:simpleType>";
    }

    // Where libxml2 2.9 departs from XML Schema 1.0 Second Edition: the
    // case, the document, the specification's verdict and the clause
    struct Deviation {
        const char* name;
        const char* doc;
        bool valid;
        const char* clause;
    };

    const Deviation Deviations[] = {
        {"int", "<v> 7 </v>", true, "Part 2, 4.3.6 and 3.3.17: int's whiteSpace is collapse (fixed), ' 7 ' is '7'"},
        {"decimal", "<v>123456789012345678901234567890.123456789</v>", true, "Part 2, 3.2.3: decimal has no digit limit (libxml2 keeps 24)"},
        {"integer", "<v>99999999999999999999999999</v>", true, "Part 2, 3.3.13: integer is unbounded (libxml2 keeps 24 digits)"},
        {"unsignedByte", "<v>+0</v>", true, "Part 2, 3.3.20.1: a sign may precede a zero of nonNegativeInteger and its subtypes"},
        {"unsignedByte", "<v>-0</v>", true, "Part 2, 3.3.20.1: a sign may precede a zero of nonNegativeInteger and its subtypes"},
        {"float", "<v>1.0e</v>", false, "Part 2, 3.2.4.1: an exponent marker is followed by an integer"},
        {"anyURI", "<v>%</v>", true, "Part 2, 3.2.17: anyURI's lexical space is a string that is a URI after escaping ('%' becomes '%25')"},
        {"NMTOKENS", "<v></v>", false, "Part 2, 3.3.5: NMTOKENS has minLength 1"},
        {"attributes", "<r a=\" 2 \"/>", true, "Part 2, 4.3.6: an xs:int attribute's value is collapsed before it is read"},
        // the schema itself (doc null): the attributes of the XML namespace
        // are built in (xml:lang, xml:space, xml:base, xml:id), since an import
        // of its schema by a network location is never fetched; libxml2 has
        // none without the document
        {"xml-lang", nullptr, true, "Part 1, 4.2.3: an import's location is a hint; the xml: attributes the library knows"},
        {"xml-lang", "<r xml:lang=\"en\"/>", true, "xml:lang is a string here (Namespaces: the XML namespace's attributes)"},
        {"xml-lang", "<r/>", true, "an optional attribute absent"},
        {"id-idref", "<r><e ref=\"z\"/></r>", false, "Part 1, 3.15.5 (Validation Root Valid, ID/IDREF): every IDREF names an ID of the document"},
        {"bad-min-over-max", nullptr, false, "Part 2, 4.3.3.4: minLength over maxLength is an error of the schema"},
        {"bad-edc", nullptr, false, "Part 1, 3.8.6 (Element Declarations Consistent): one name, one type in a content model"},
        {"bad-upa-repeat", nullptr, false, "Part 1, 3.8.6 (Unique Particle Attribution): after one a, the repetition and the second particle both take a"},
        {"element-default-fixed", "<r><a>1</a><b>1.50</b></r>", true,
         "Part 1, 3.3.4 clause 5.2.2.2.2: the actual value 1.50 is the fixed value 1.5, whose canonical form it matches (an attribute's alike, 3.2.4 clause 4); "
         "the W3C suite compares values (msData stE050, stE055: a union's fixed '1' and content 'true')"},
        {"substitution-blocked-by-an-anytype-head", "<r><m>1</m></r>", false,
         "Part 1, 3.3.6 and 3.14.6 clause 2.1: xs:int comes from anyType by restriction, which the head blocks (W3C elemT026-029 by xsi:type)"},
    };

    std::vector<Case> cases() {
        std::vector<Case> c;
        // ---- the built-in types (Part 2, 3.2 and 3.3)
        c.push_back(values("int", "", {}));
        c.back().schema = xs("<xs:element name=\"v\" type=\"xs:int\"/>");
        for (auto v : {"0", "-2147483648", "2147483647", "2147483648", "+5", " 7 ", "1.0", "", "0x10", "00012"}) c.back().docs.push_back(std::string("<v>") + v + "</v>");
        auto typed = [&](const char* name, const char* type, std::vector<std::string> vs) {
            Case k{name, xs(std::string("<xs:element name=\"v\" type=\"xs:") + type + "\"/>"), {}};
            for (auto& v : vs) k.docs.push_back("<v>" + v + "</v>");
            c.push_back(std::move(k));
        };
        typed("boolean", "boolean", {"true", "false", "1", "0", "TRUE", "yes", " true "});
        typed("decimal", "decimal", {"1", "-1.5", "+.5", "5.", ".", "1e3", "0000.0000", "-0", "123456789012345678901234567890.123456789"});
        typed("integer", "integer", {"1", "-0", "99999999999999999999999999", "1.", "1.0"});
        typed("long", "long", {"9223372036854775807", "9223372036854775808", "-9223372036854775808", "-9223372036854775809"});
        typed("unsignedByte", "unsignedByte", {"0", "255", "256", "-1", "+0", "-0"});
        typed("short", "short", {"32767", "32768", "-32768"});
        typed("byte", "byte", {"127", "128", "-128", "-129"});
        typed("positiveInteger", "positiveInteger", {"1", "0", "-1", "+1"});
        typed("nonPositiveInteger", "nonPositiveInteger", {"0", "-5", "1"});
        typed("negativeInteger", "negativeInteger", {"-1", "0"});
        typed("unsignedLong", "unsignedLong", {"18446744073709551615", "18446744073709551616"});
        typed("float", "float", {"1.5", "INF", "-INF", "NaN", "1e38", "3.5e38", "1E-50", "inf", "+INF", "1.0e", ".5e1", "-0"});
        typed("double", "double", {"1.7976931348623157E308", "1e309", "-1e-400", "NaN", "12", "1d"});
        typed("dateTime", "dateTime",
              {"2002-10-10T12:00:00-05:00", "2002-10-10T12:00:00Z", "2002-10-10T24:00:00", "2002-10-10T24:00:01", "2002-02-29T00:00:00", "2000-02-29T00:00:00",
               "-0001-01-01T00:00:00", "0000-01-01T00:00:00", "2002-10-10T12:00:00.5+14:00", "2002-10-10T12:00:00+14:01", "2002-10-10T12:00", "12002-10-10T12:00:00"});
        typed("date", "date", {"2002-10-10", "2002-10-10Z", "2002-13-01", "2002-4-01", "2002-04-31", "-2002-04-30+01:00"});
        typed("time", "time", {"13:20:00", "13:20:00.000-05:00", "24:00:00", "13:60:00", "13:20"});
        typed("gYearMonth", "gYearMonth", {"1999-05", "1999-13", "1999-05Z"});
        typed("gYear", "gYear", {"1999", "-0045", "99", "0000"});
        typed("gMonthDay", "gMonthDay", {"--05-01", "--02-30", "--02-29", "--13-01"});
        typed("gDay", "gDay", {"---01", "---32", "---1"});
        typed("gMonth", "gMonth", {"--05", "--13", "--05--"});
        typed("duration", "duration", {"P1Y2M3DT10H30M", "-P120D", "P1347M", "PT1.5S", "P", "PT", "P1Y2MT", "P-1Y", "P1.5Y", "PT36H"});
        typed("hexBinary", "hexBinary", {"0FB7", "0fb7", "0FB", "0G", ""});
        typed("base64Binary", "base64Binary", {"AQID", "AQI=", "AQ==", "AQ=", "A Q I D", "AQID====", ""});
        typed("anyURI", "anyURI", {"http://example.com/a b", "urn:x", "", "%"});
        typed("QName", "QName", {"a", "xs:string", "p:x", ":a", "1a"});
        typed("language", "language", {"en", "en-US", "x-klingon", "english-long", "e1", "123", ""});
        typed("NCName", "NCName", {"a", "a:b", "_x", "-a", "a.b-c"});
        typed("Name", "Name", {"a:b", ":a", "1a"});
        typed("NMTOKEN", "NMTOKEN", {"1a", "a b", " ab "});
        typed("NMTOKENS", "NMTOKENS", {"a b c", "", "  a  "});
        typed("token", "token", {"a  b", " a ", "a\tb"});
        typed("normalizedString", "normalizedString", {"a\nb", "a b"});
        typed("string", "string", {"", "anything & more"});

        // ---- facets (Part 2, 4.3)
        c.push_back(values("length", simple("xs:string", "<xs:length value=\"3\"/>"), {"abc", "ab", "abcd", "ąbc"}));
        c.push_back(values("min-max-length", simple("xs:string", "<xs:minLength value=\"2\"/><xs:maxLength value=\"3\"/>"), {"a", "ab", "abc", "abcd"}));
        c.push_back(values("hex-length", simple("xs:hexBinary", "<xs:length value=\"2\"/>"), {"0102", "01", "010203"}));
        c.push_back(values("pattern", simple("xs:string", "<xs:pattern value=\"[A-Z]{2}[0-9]{3}\"/>"), {"AB123", "ab123", "AB1234", "AB12"}));
        c.push_back(values("pattern-or", simple("xs:string", "<xs:pattern value=\"a+\"/><xs:pattern value=\"b+\"/>"), {"aaa", "bb", "ab", ""}));
        c.push_back(values("pattern-subtraction", simple("xs:string", "<xs:pattern value=\"[a-z-[aeiou]]+\"/>"), {"bcd", "bad", "xyz"}));
        c.push_back(values("pattern-name-escapes", simple("xs:string", "<xs:pattern value=\"\\i\\c*\"/>"), {"abc", "_a.b", "1ab", "a b"}));
        c.push_back(values("pattern-block", simple("xs:string", "<xs:pattern value=\"\\p{IsBasicLatin}+\"/>"), {"abc", "ąbc"}));
        c.push_back(values("pattern-category", simple("xs:string", "<xs:pattern value=\"\\p{Lu}\\P{Lu}*\"/>"), {"Ąbc", "abc", "AB"}));
        c.push_back(values("pattern-anchors-literal", simple("xs:string", "<xs:pattern value=\"^a$\"/>"), {"^a$", "a"}));
        c.push_back(values("pattern-two-steps", "<xs:simpleType><xs:restriction><xs:simpleType><xs:restriction base=\"xs:string\"><xs:pattern value=\"[a-z]+\"/></xs:restriction></xs:simpleType><xs:pattern value=\"...\"/></xs:restriction></xs:simpleType>",
                               {"abc", "ab", "AB1"}));
        c.push_back(values("enumeration", simple("xs:string", "<xs:enumeration value=\"red\"/><xs:enumeration value=\"green\"/>"), {"red", "green", "blue", " red"}));
        c.push_back(values("enumeration-token", simple("xs:token", "<xs:enumeration value=\"red\"/>"), {"red", " red ", "re d"}));
        c.push_back(values("enumeration-decimal", simple("xs:decimal", "<xs:enumeration value=\"1.0\"/>"), {"1", "1.00", "01", "2"}));
        c.push_back(values("enumeration-qname", simple("xs:QName", "<xs:enumeration value=\"xs:int\"/>"),
                           {"<v xmlns:p=\"http://www.w3.org/2001/XMLSchema\">p:int</v>", "xs:int"}));
        c.back().docs = {"<v xmlns:p=\"http://www.w3.org/2001/XMLSchema\">p:int</v>", "<v xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">xs:int</v>", "<v>xs:int</v>"};
        c.push_back(values("bounds", simple("xs:int", "<xs:minInclusive value=\"10\"/><xs:maxExclusive value=\"20\"/>"), {"10", "19", "20", "9"}));
        c.push_back(values("bounds-exclusive", simple("xs:decimal", "<xs:minExclusive value=\"0\"/><xs:maxInclusive value=\"1\"/>"), {"0", "0.0001", "1", "1.0001"}));
        c.push_back(values("digits", simple("xs:decimal", "<xs:totalDigits value=\"5\"/><xs:fractionDigits value=\"2\"/>"), {"123.45", "1234.5", "12.345", "123456", "0.10", "00123.40"}));
        c.push_back(values("date-bounds", simple("xs:date", "<xs:minInclusive value=\"2000-01-01\"/>"), {"2000-01-01", "1999-12-31", "2000-01-01Z"}));
        c.push_back(values("duration-bounds", simple("xs:duration", "<xs:maxInclusive value=\"P1M\"/>"), {"P30D", "P27D", "P32D"}));
        c.push_back(values("whitespace-replace", simple("xs:string", "<xs:whiteSpace value=\"collapse\"/><xs:length value=\"3\"/>"), {"a b", "  a   b  ", "a  b c"}));
        c.push_back(values("list", "<xs:simpleType><xs:list itemType=\"xs:int\"/></xs:simpleType>", {"1 2 3", "", "1 x", "  4  "}));
        c.push_back(values("list-length", "<xs:simpleType><xs:restriction><xs:simpleType><xs:list itemType=\"xs:int\"/></xs:simpleType><xs:length value=\"2\"/></xs:restriction></xs:simpleType>",
                           {"1 2", "1", "1 2 3"}));
        c.push_back(values("union", "<xs:simpleType><xs:union memberTypes=\"xs:int xs:boolean\"/></xs:simpleType>", {"5", "true", "x", "1.5"}));
        c.push_back(values("union-of-anonymous", "<xs:simpleType><xs:union><xs:simpleType><xs:restriction base=\"xs:string\"><xs:enumeration value=\"a\"/></xs:restriction></xs:simpleType>"
                                                 "<xs:simpleType><xs:restriction base=\"xs:int\"><xs:maxInclusive value=\"5\"/></xs:restriction></xs:simpleType></xs:union></xs:simpleType>",
                           {"a", "5", "6", "b"}));

        // ---- complex types (Part 1, 3.4 and 3.8)
        c.push_back(Case{"sequence", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\"/><xs:element name=\"b\" minOccurs=\"0\"/><xs:element name=\"c\" maxOccurs=\"2\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><c/></r>", "<r><a/><b/><c/><c/></r>", "<r><a/><c/><c/><c/></r>", "<r><c/></r>", "<r><a/><b/></r>", "<r><a/><c/><b/></r>", "<r/>", "<r><a/>text<c/></r>", "<r>  <a/>\n<c/> </r>"}});
        c.push_back(Case{"choice", xs("<xs:element name=\"r\"><xs:complexType><xs:choice maxOccurs=\"unbounded\"><xs:element name=\"a\"/><xs:element name=\"b\"/></xs:choice></xs:complexType></xs:element>"),
                         {"<r><a/></r>", "<r><b/><a/><a/></r>", "<r/>", "<r><c/></r>"}});
        c.push_back(Case{"nested", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence maxOccurs=\"3\"><xs:element name=\"a\"/><xs:choice minOccurs=\"0\"><xs:element name=\"b\"/><xs:sequence><xs:element name=\"c\"/><xs:element name=\"d\"/></xs:sequence></xs:choice></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/></r>", "<r><a/><b/><a/><c/><d/></r>", "<r><a/><c/></r>", "<r><a/><a/><a/><a/></r>", "<r><a/><b/><b/></r>"}});
        c.push_back(Case{"counts", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" minOccurs=\"2\" maxOccurs=\"1000000\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/></r>", "<r><a/><a/></r>", "<r>" + [] {
                             std::string s;
                             for (int i = 0; i < 3000; ++i) s += "<a/>";
                             return s;
                         }() + "</r>"}});
        c.push_back(Case{"all", xs("<xs:element name=\"r\"><xs:complexType><xs:all><xs:element name=\"a\"/><xs:element name=\"b\" minOccurs=\"0\"/><xs:element name=\"c\"/></xs:all></xs:complexType></xs:element>"),
                         {"<r><a/><c/></r>", "<r><c/><b/><a/></r>", "<r><a/></r>", "<r><a/><a/><c/></r>", "<r/>"}});
        c.push_back(Case{"all-optional", xs("<xs:element name=\"r\"><xs:complexType><xs:all minOccurs=\"0\"><xs:element name=\"a\"/></xs:all></xs:complexType></xs:element>"),
                         {"<r/>", "<r><a/></r>"}});
        c.push_back(Case{"mixed", xs("<xs:element name=\"r\"><xs:complexType mixed=\"true\"><xs:sequence><xs:element name=\"b\" minOccurs=\"0\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r>text <b/> more</r>", "<r/>", "<r>only text</r>", "<r><c/></r>"}});
        c.push_back(Case{"empty", xs("<xs:element name=\"r\"><xs:complexType><xs:attribute name=\"x\"/></xs:complexType></xs:element>"),
                         {"<r/>", "<r x=\"1\"/>", "<r>t</r>", "<r><a/></r>", "<r></r>"}});
        c.push_back(Case{"anyType", xs("<xs:element name=\"r\"/><xs:element name=\"k\" type=\"xs:int\"/>"),
                         {"<r>t<x a=\"1\"><y/></x></r>", "<r><k>1</k></r>", "<r><k>x</k></r>"}});
        c.push_back(Case{"simple-content", xs("<xs:element name=\"p\"><xs:complexType><xs:simpleContent><xs:extension base=\"xs:decimal\"><xs:attribute name=\"cur\" use=\"required\"/></xs:extension></xs:simpleContent></xs:complexType></xs:element>"),
                         {"<p cur=\"PLN\">1.5</p>", "<p>1.5</p>", "<p cur=\"x\">a</p>", "<p cur=\"x\"><a/></p>"}});
        c.push_back(Case{"simple-content-restriction",
                         xs("<xs:complexType name=\"P\"><xs:simpleContent><xs:extension base=\"xs:decimal\"><xs:attribute name=\"c\"/></xs:extension></xs:simpleContent></xs:complexType>"
                            "<xs:complexType name=\"Q\"><xs:simpleContent><xs:restriction base=\"P\"><xs:maxInclusive value=\"10\"/></xs:restriction></xs:simpleContent></xs:complexType>"
                            "<xs:element name=\"q\" type=\"Q\"/>"),
                         {"<q>5</q>", "<q c=\"1\">10</q>", "<q>11</q>"}});
        c.push_back(Case{"extension", xs("<xs:complexType name=\"A\"><xs:sequence><xs:element name=\"a\"/></xs:sequence><xs:attribute name=\"x\"/></xs:complexType>"
                                         "<xs:complexType name=\"B\"><xs:complexContent><xs:extension base=\"A\"><xs:sequence><xs:element name=\"b\"/></xs:sequence><xs:attribute name=\"y\"/></xs:extension></xs:complexContent></xs:complexType>"
                                         "<xs:element name=\"r\" type=\"B\"/>"),
                         {"<r x=\"1\" y=\"2\"><a/><b/></r>", "<r><b/><a/></r>", "<r><a/></r>", "<r z=\"1\"><a/><b/></r>"}});
        c.push_back(Case{"restriction", xs("<xs:complexType name=\"A\"><xs:sequence><xs:element name=\"a\" minOccurs=\"0\"/><xs:element name=\"b\" maxOccurs=\"5\"/></xs:sequence></xs:complexType>"
                                           "<xs:complexType name=\"B\"><xs:complexContent><xs:restriction base=\"A\"><xs:sequence><xs:element name=\"b\" maxOccurs=\"2\"/></xs:sequence></xs:restriction></xs:complexContent></xs:complexType>"
                                           "<xs:element name=\"r\" type=\"B\"/>"),
                         {"<r><b/><b/></r>", "<r><a/><b/></r>", "<r><b/><b/><b/></r>"}});

        // ---- attributes (Part 1, 3.2 and 3.5)
        c.push_back(Case{"attributes", xs("<xs:element name=\"r\"><xs:complexType><xs:attribute name=\"a\" type=\"xs:int\" use=\"required\"/><xs:attribute name=\"b\" default=\"x\"/>"
                                          "<xs:attribute name=\"c\" type=\"xs:int\" fixed=\"5\"/></xs:complexType></xs:element>"),
                         {"<r a=\"1\"/>", "<r/>", "<r a=\"x\"/>", "<r a=\"1\" c=\"5\"/>", "<r a=\"1\" c=\"05\"/>", "<r a=\"1\" c=\"6\"/>", "<r a=\"1\" d=\"1\"/>", "<r a=\" 2 \"/>"}});
        c.push_back(Case{"attribute-group", xs("<xs:attributeGroup name=\"g\"><xs:attribute name=\"a\" use=\"required\"/><xs:anyAttribute namespace=\"##other\" processContents=\"skip\"/></xs:attributeGroup>"
                                               "<xs:element name=\"r\"><xs:complexType><xs:attributeGroup ref=\"g\"/></xs:complexType></xs:element>", " targetNamespace=\"urn:t\" xmlns=\"urn:t\""),
                         {"<r xmlns=\"urn:t\" a=\"1\"/>", "<r xmlns=\"urn:t\" a=\"1\" xmlns:o=\"urn:o\" o:x=\"1\"/>", "<r xmlns=\"urn:t\" a=\"1\" b=\"1\"/>", "<r xmlns=\"urn:t\"/>"}});
        c.push_back(Case{"attribute-wildcard-strict", xs("<xs:attribute name=\"g\" type=\"xs:int\"/><xs:element name=\"r\"><xs:complexType><xs:anyAttribute namespace=\"##targetNamespace\"/></xs:complexType></xs:element>",
                                                         " targetNamespace=\"urn:t\" xmlns:t=\"urn:t\""),
                         {"<t:r xmlns:t=\"urn:t\" t:g=\"1\"/>", "<t:r xmlns:t=\"urn:t\" t:g=\"x\"/>", "<t:r xmlns:t=\"urn:t\" t:h=\"1\"/>", "<t:r xmlns:t=\"urn:t\" h=\"1\"/>"}});
        c.push_back(Case{"xml-lang", xs("<xs:import namespace=\"http://www.w3.org/XML/1998/namespace\"/><xs:element name=\"r\"><xs:complexType><xs:attribute ref=\"xml:lang\"/></xs:complexType></xs:element>"),
                         {"<r xml:lang=\"en\"/>", "<r/>"}});

        // ---- namespaces and forms
        c.push_back(Case{"qualified", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\"/></xs:sequence><xs:attribute name=\"x\"/></xs:complexType></xs:element>",
                                         " targetNamespace=\"urn:t\" elementFormDefault=\"qualified\""),
                         {"<r xmlns=\"urn:t\"><a/></r>", "<t:r xmlns:t=\"urn:t\"><a/></t:r>", "<r xmlns=\"urn:t\" x=\"1\"><a/></r>", "<r><a/></r>"}});
        c.push_back(Case{"unqualified", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>", " targetNamespace=\"urn:t\""),
                         {"<t:r xmlns:t=\"urn:t\"><a/></t:r>", "<r xmlns=\"urn:t\"><a/></r>"}});

        // ---- wildcards
        c.push_back(Case{"any", xs("<xs:element name=\"k\" type=\"xs:int\"/><xs:element name=\"r\"><xs:complexType><xs:sequence>"
                                   "<xs:any namespace=\"##local\" processContents=\"strict\" minOccurs=\"0\"/><xs:any namespace=\"urn:o\" processContents=\"lax\" minOccurs=\"0\"/>"
                                   "<xs:any namespace=\"urn:s\" processContents=\"skip\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><k>1</k></r>", "<r><k>x</k></r>", "<r><z/></r>", "<r><o:z xmlns:o=\"urn:o\"/></r>", "<r><s:z xmlns:s=\"urn:s\" a=\"b\"><q/></s:z></r>", "<r><q:z xmlns:q=\"urn:q\"/></r>"}});
        c.push_back(Case{"any-other", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:any namespace=\"##other\" processContents=\"lax\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>",
                                         " targetNamespace=\"urn:t\""),
                         {"<t:r xmlns:t=\"urn:t\"><o:x xmlns:o=\"urn:o\"/></t:r>", "<t:r xmlns:t=\"urn:t\"><t:x/></t:r>", "<t:r xmlns:t=\"urn:t\"><x/></t:r>"}});

        // ---- substitution groups, abstract, xsi:type, xsi:nil (Part 1, 3.3.4)
        c.push_back(Case{"substitution", xs("<xs:element name=\"shape\" abstract=\"true\" type=\"S\"/><xs:complexType name=\"S\"><xs:attribute name=\"id\"/></xs:complexType>"
                                            "<xs:element name=\"circle\" substitutionGroup=\"shape\"><xs:complexType><xs:complexContent><xs:extension base=\"S\"><xs:attribute name=\"r\"/></xs:extension></xs:complexContent></xs:complexType></xs:element>"
                                            "<xs:element name=\"square\" substitutionGroup=\"shape\" type=\"S\"/>"
                                            "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element ref=\"shape\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><circle r=\"1\"/><square/></r>", "<r><shape/></r>", "<r><circle r=\"1\"/><triangle/></r>"}});
        c.push_back(Case{"substitution-blocked", xs("<xs:element name=\"h\" block=\"substitution\"/><xs:element name=\"m\" substitutionGroup=\"h\"/>"
                                                    "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element ref=\"h\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><h/></r>", "<r><m/></r>"}});
        c.push_back(Case{"xsi-type", xs("<xs:complexType name=\"A\"><xs:sequence><xs:element name=\"a\"/></xs:sequence></xs:complexType>"
                                        "<xs:complexType name=\"B\"><xs:complexContent><xs:extension base=\"A\"><xs:sequence><xs:element name=\"b\"/></xs:sequence></xs:extension></xs:complexContent></xs:complexType>"
                                        "<xs:complexType name=\"C\"><xs:sequence><xs:element name=\"c\"/></xs:sequence></xs:complexType>"
                                        "<xs:element name=\"r\" type=\"A\"/><xs:element name=\"rb\" type=\"A\" block=\"extension\"/>"),
                         {"<r><a/></r>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"B\"><a/><b/></r>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"C\"><c/></r>",
                          "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"Z\"><a/></r>", "<rb xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"B\"><a/><b/></rb>"}});
        c.push_back(Case{"xsi-type-simple", xs("<xs:element name=\"v\" type=\"xs:decimal\"/>"),
                         {"<v xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xsi:type=\"xs:int\">5</v>",
                          "<v xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xsi:type=\"xs:int\">5.5</v>",
                          "<v xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" xsi:type=\"xs:string\">5</v>"}});
        c.push_back(Case{"abstract-type", xs("<xs:complexType name=\"A\" abstract=\"true\"/><xs:complexType name=\"B\"><xs:complexContent><xs:extension base=\"A\"/></xs:complexContent></xs:complexType><xs:element name=\"r\" type=\"A\"/>"),
                         {"<r/>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"B\"/>"}});
        c.push_back(Case{"nil", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" type=\"xs:int\" nillable=\"true\"/><xs:element name=\"b\" type=\"xs:int\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><a xsi:nil=\"true\"/><b>1</b></r>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><a xsi:nil=\"true\">1</a><b>1</b></r>",
                          "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><a>1</a><b xsi:nil=\"true\"/></r>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><a xsi:nil=\"false\">2</a><b>1</b></r>",
                          "<r><a/><b>1</b></r>"}});
        c.push_back(Case{"element-default-fixed", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" type=\"xs:int\" default=\"7\"/><xs:element name=\"b\" type=\"xs:decimal\" fixed=\"1.5\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><b/></r>", "<r><a>1</a><b>1.50</b></r>", "<r><a/><b>2</b></r>", "<r><a> </a><b/></r>"}});

        // ---- identity constraints (Part 1, 3.11)
        std::string ids = "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"p\" maxOccurs=\"unbounded\"><xs:complexType><xs:attribute name=\"id\" type=\"xs:int\"/><xs:attribute name=\"n\"/></xs:complexType></xs:element>"
                          "<xs:element name=\"ref\" minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:complexType><xs:attribute name=\"to\" type=\"xs:int\"/></xs:complexType></xs:element></xs:sequence></xs:complexType>"
                          "<xs:key name=\"k\"><xs:selector xpath=\"p\"/><xs:field xpath=\"@id\"/></xs:key><xs:keyref name=\"kr\" refer=\"k\"><xs:selector xpath=\"ref\"/><xs:field xpath=\"@to\"/></xs:keyref>"
                          "<xs:unique name=\"u\"><xs:selector xpath=\"p\"/><xs:field xpath=\"@n\"/></xs:unique></xs:element>";
        c.push_back(Case{"identity", xs(ids),
                         {"<r><p id=\"1\" n=\"a\"/><p id=\"2\" n=\"b\"/><ref to=\"2\"/></r>", "<r><p id=\"1\"/><p id=\"01\"/></r>", "<r><p id=\"1\"/><p/></r>", "<r><p id=\"1\"/><ref to=\"3\"/></r>",
                          "<r><p id=\"1\" n=\"a\"/><p id=\"2\" n=\"a\"/></r>", "<r><p id=\"1\"/><p id=\"2\"/></r>"}});
        c.push_back(Case{"identity-elements", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"i\" maxOccurs=\"unbounded\"><xs:complexType><xs:sequence><xs:element name=\"k\" type=\"xs:decimal\"/></xs:sequence></xs:complexType></xs:element></xs:sequence></xs:complexType>"
                                                 "<xs:unique name=\"u\"><xs:selector xpath=\".//i\"/><xs:field xpath=\"k\"/></xs:unique></xs:element>"),
                         {"<r><i><k>1</k></i><i><k>2</k></i></r>", "<r><i><k>1</k></i><i><k>1.0</k></i></r>"}});
        c.push_back(Case{"id-idref", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"e\" maxOccurs=\"unbounded\"><xs:complexType><xs:attribute name=\"id\" type=\"xs:ID\"/><xs:attribute name=\"ref\" type=\"xs:IDREFS\"/></xs:complexType></xs:element></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><e id=\"a\"/><e id=\"b\" ref=\"a\"/></r>", "<r><e ref=\"b\"/><e id=\"b\"/></r>", "<r><e id=\"a\"/><e id=\"a\"/></r>", "<r><e ref=\"z\"/></r>", "<r><e id=\"1\"/></r>"}});

        // ---- groups and references
        c.push_back(Case{"groups", xs("<xs:group name=\"g\"><xs:sequence><xs:element name=\"a\"/><xs:element name=\"b\" minOccurs=\"0\"/></xs:sequence></xs:group>"
                                      "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:group ref=\"g\" maxOccurs=\"2\"/><xs:element name=\"c\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><c/></r>", "<r><a/><b/><a/><c/></r>", "<r><a/><a/><a/><c/></r>", "<r><c/></r>"}});
        c.push_back(Case{"recursive-type", xs("<xs:complexType name=\"T\"><xs:sequence><xs:element name=\"n\" type=\"T\" minOccurs=\"0\"/></xs:sequence></xs:complexType><xs:element name=\"n\" type=\"T\"/>"),
                         {"<n><n><n/></n></n>", "<n><m/></n>"}});

        // ---- more of the same, the corners
        c.push_back(values("pattern-escapes", simple("xs:string", "<xs:pattern value=\"\\d{2,3}\\.\\w\\s?[\\-+]\\p{Nd}*\"/>"), {"12.a -", "123.b+9", "1.a-", "12.a  -", "12.é+٣"}));
        c.push_back(values("pattern-dot", simple("xs:string", "<xs:pattern value=\".{3}\"/>"), {"abc", "a\nb", "ab", "ąęć"}));
        c.push_back(values("list-of-union", "<xs:simpleType><xs:list><xs:simpleType><xs:union memberTypes=\"xs:int xs:date\"/></xs:simpleType></xs:list></xs:simpleType>",
                           {"1 2026-01-01 3", "1 x", ""}));
        c.push_back(values("union-of-list", "<xs:simpleType><xs:union><xs:simpleType><xs:list itemType=\"xs:int\"/></xs:simpleType><xs:simpleType><xs:restriction base=\"xs:string\"><xs:enumeration value=\"none\"/></xs:restriction></xs:simpleType></xs:union></xs:simpleType>",
                           {"1 2 3", "none", "1 none"}));
        c.push_back(values("datetime-bounds-zones", simple("xs:dateTime", "<xs:maxInclusive value=\"2020-01-01T00:00:00Z\"/>"),
                           {"2020-01-01T00:00:00Z", "2020-01-01T01:00:00+01:00", "2020-01-01T00:00:01Z", "2019-12-31T23:00:00-01:00", "2019-12-31T00:00:00"}));
        c.push_back(values("boolean-enum", simple("xs:boolean", "<xs:pattern value=\"true|false\"/>"), {"true", "1"}));
        c.push_back(Case{"block-final", xs("<xs:complexType name=\"A\" block=\"restriction\"><xs:sequence><xs:element name=\"a\" minOccurs=\"0\"/></xs:sequence></xs:complexType>"
                                           "<xs:complexType name=\"R\"><xs:complexContent><xs:restriction base=\"A\"/></xs:complexContent></xs:complexType>"
                                           "<xs:complexType name=\"E\"><xs:complexContent><xs:extension base=\"A\"/></xs:complexContent></xs:complexType>"
                                           "<xs:element name=\"r\" type=\"A\"/>"),
                         {"<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"R\"/>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\" xsi:type=\"E\"/>"}});
        c.push_back(Case{"substitution-extension-blocked", xs("<xs:complexType name=\"A\"/><xs:complexType name=\"B\"><xs:complexContent><xs:extension base=\"A\"><xs:attribute name=\"x\"/></xs:extension></xs:complexContent></xs:complexType>"
                                                              "<xs:element name=\"h\" type=\"A\" block=\"extension\"/><xs:element name=\"m\" type=\"B\" substitutionGroup=\"h\"/><xs:element name=\"n\" type=\"A\" substitutionGroup=\"h\"/>"
                                                              "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element ref=\"h\" maxOccurs=\"3\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><h/><n/></r>", "<r><m/></r>"}});
        c.push_back(Case{"mixed-extension", xs("<xs:complexType name=\"A\" mixed=\"true\"><xs:sequence><xs:element name=\"a\" minOccurs=\"0\"/></xs:sequence></xs:complexType>"
                                               "<xs:complexType name=\"B\" mixed=\"true\"><xs:complexContent><xs:extension base=\"A\"><xs:sequence><xs:element name=\"b\"/></xs:sequence></xs:extension></xs:complexContent></xs:complexType>"
                                               "<xs:element name=\"r\" type=\"B\"/>"),
                         {"<r>x<a/>y<b/>z</r>", "<r><b/></r>", "<r>t</r>"}});
        c.push_back(Case{"simple-content-twice", xs("<xs:complexType name=\"P\"><xs:simpleContent><xs:extension base=\"xs:int\"><xs:attribute name=\"a\"/></xs:extension></xs:simpleContent></xs:complexType>"
                                                    "<xs:complexType name=\"Q\"><xs:simpleContent><xs:extension base=\"P\"><xs:attribute name=\"b\" use=\"required\"/></xs:extension></xs:simpleContent></xs:complexType>"
                                                    "<xs:element name=\"q\" type=\"Q\"/>"),
                         {"<q a=\"1\" b=\"2\">5</q>", "<q a=\"1\">5</q>", "<q b=\"1\">x</q>"}});
        c.push_back(Case{"attribute-restriction", xs("<xs:complexType name=\"A\"><xs:attribute name=\"x\" type=\"xs:int\"/><xs:attribute name=\"y\"/></xs:complexType>"
                                                     "<xs:complexType name=\"B\"><xs:complexContent><xs:restriction base=\"A\"><xs:attribute name=\"x\" type=\"xs:byte\" use=\"required\"/><xs:attribute name=\"y\" use=\"prohibited\"/></xs:restriction></xs:complexContent></xs:complexType>"
                                                     "<xs:element name=\"r\" type=\"B\"/>"),
                         {"<r x=\"1\"/>", "<r x=\"300\"/>", "<r x=\"1\" y=\"2\"/>", "<r/>"}});
        c.push_back(Case{"identity-multi-field", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"p\" maxOccurs=\"unbounded\"><xs:complexType><xs:sequence><xs:element name=\"n\"/></xs:sequence><xs:attribute name=\"c\"/></xs:complexType></xs:element></xs:sequence></xs:complexType>"
                                                    "<xs:key name=\"k\"><xs:selector xpath=\"./p\"/><xs:field xpath=\"@c\"/><xs:field xpath=\"n\"/></xs:key></xs:element>"),
                         {"<r><p c=\"1\"><n>a</n></p><p c=\"1\"><n>b</n></p></r>", "<r><p c=\"1\"><n>a</n></p><p c=\"1\"><n>a</n></p></r>", "<r><p><n>a</n></p></r>"}});
        c.push_back(Case{"identity-alternatives", xs("<xs:element name=\"r\"><xs:complexType><xs:choice maxOccurs=\"unbounded\"><xs:element name=\"a\"><xs:complexType><xs:attribute name=\"id\"/></xs:complexType></xs:element>"
                                                     "<xs:element name=\"b\"><xs:complexType><xs:attribute name=\"id\"/></xs:complexType></xs:element></xs:choice></xs:complexType>"
                                                     "<xs:unique name=\"u\"><xs:selector xpath=\"a | b\"/><xs:field xpath=\"@id\"/></xs:unique></xs:element>"),
                         {"<r><a id=\"1\"/><b id=\"2\"/></r>", "<r><a id=\"1\"/><b id=\"1\"/></r>"}});
        c.push_back(Case{"keyref-key-below", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"list\"><xs:complexType><xs:sequence><xs:element name=\"i\" maxOccurs=\"unbounded\"><xs:complexType><xs:attribute name=\"id\"/></xs:complexType></xs:element></xs:sequence></xs:complexType>"
                                                "<xs:key name=\"k\"><xs:selector xpath=\"i\"/><xs:field xpath=\"@id\"/></xs:key></xs:element>"
                                                "<xs:element name=\"use\" maxOccurs=\"unbounded\"><xs:complexType><xs:attribute name=\"ref\"/></xs:complexType></xs:element></xs:sequence></xs:complexType>"
                                                "<xs:keyref name=\"kr\" refer=\"k\"><xs:selector xpath=\"use\"/><xs:field xpath=\"@ref\"/></xs:keyref></xs:element>"),
                         {"<r><list><i id=\"a\"/><i id=\"b\"/></list><use ref=\"b\"/></r>", "<r><list><i id=\"a\"/></list><use ref=\"z\"/></r>"}});
        c.push_back(Case{"all-by-group", xs("<xs:group name=\"g\"><xs:all><xs:element name=\"a\"/><xs:element name=\"b\"/></xs:all></xs:group>"
                                            "<xs:element name=\"r\"><xs:complexType><xs:group ref=\"g\"/></xs:complexType></xs:element>"),
                         {"<r><b/><a/></r>", "<r><a/></r>"}});
        c.push_back(Case{"any-local-attr", xs("<xs:element name=\"r\"><xs:complexType><xs:anyAttribute namespace=\"##local\" processContents=\"lax\"/></xs:complexType></xs:element>", " targetNamespace=\"urn:t\""),
                         {"<r xmlns=\"urn:t\" x=\"1\"/>", "<r xmlns=\"urn:t\" xmlns:o=\"urn:o\" o:x=\"1\"/>"}});
        c.push_back(Case{"choice-of-sequences", xs("<xs:element name=\"r\"><xs:complexType><xs:choice minOccurs=\"2\" maxOccurs=\"3\"><xs:sequence><xs:element name=\"a\"/><xs:element name=\"b\"/></xs:sequence><xs:element name=\"c\"/></xs:choice></xs:complexType></xs:element>"),
                         {"<r><a/><b/><c/></r>", "<r><c/></r>", "<r><c/><c/><c/><c/></r>", "<r><a/><c/></r>", "<r><c/><a/><b/><a/><b/></r>"}});
        c.push_back(Case{"element-fixed-mixed", xs("<xs:element name=\"r\" fixed=\"abc\"><xs:complexType mixed=\"true\"/></xs:element>"), {"<r>abc</r>", "<r/>", "<r>ab</r>"}});
        c.push_back(Case{"nillable-complex", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" nillable=\"true\"><xs:complexType><xs:sequence><xs:element name=\"b\"/></xs:sequence><xs:attribute name=\"x\"/></xs:complexType></xs:element></xs:sequence></xs:complexType></xs:element>"),
                         {"<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><a xsi:nil=\"true\" x=\"1\"/></r>", "<r xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><a xsi:nil=\"true\"><b/></a></r>", "<r><a/></r>"}});

        // ---- schemas that do not compile
        c.push_back(Case{"bad-circular-types", xs("<xs:simpleType name=\"a\"><xs:restriction base=\"b\"/></xs:simpleType><xs:simpleType name=\"b\"><xs:restriction base=\"a\"/></xs:simpleType>"), {}});
        c.push_back(Case{"bad-unknown-type", xs("<xs:element name=\"r\" type=\"nope\"/>"), {}});
        c.push_back(Case{"bad-facet", xs("<xs:simpleType name=\"a\"><xs:restriction base=\"xs:int\"><xs:length value=\"2\"/></xs:restriction></xs:simpleType>"), {}});
        c.push_back(Case{"bad-min-over-max", xs("<xs:simpleType name=\"a\"><xs:restriction base=\"xs:string\"><xs:minLength value=\"3\"/><xs:maxLength value=\"2\"/></xs:restriction></xs:simpleType>"), {}});
        c.push_back(Case{"bad-occurs", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" minOccurs=\"3\" maxOccurs=\"2\"/></xs:sequence></xs:complexType></xs:element>"), {}});
        c.push_back(Case{"bad-pattern", xs("<xs:simpleType name=\"a\"><xs:restriction base=\"xs:string\"><xs:pattern value=\"[a\"/></xs:restriction></xs:simpleType>"), {}});
        c.push_back(Case{"bad-upa-optional", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" minOccurs=\"0\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), {}});
        c.push_back(Case{"bad-upa-repeat", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" maxOccurs=\"2\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), {}});
        c.push_back(Case{"bad-upa-wildcard", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:any minOccurs=\"0\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"), {}});
        c.push_back(Case{"bad-edc", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\" type=\"xs:int\"/><xs:element name=\"a\" type=\"xs:string\"/></xs:sequence></xs:complexType></xs:element>"), {}});
        c.push_back(Case{"bad-group-circle", xs("<xs:group name=\"g\"><xs:sequence><xs:group ref=\"g\"/></xs:sequence></xs:group>"), {}});
        c.push_back(Case{"bad-default-value", xs("<xs:element name=\"r\" type=\"xs:int\" default=\"x\"/>"), {}});
        c.push_back(Case{"bad-not-schema", "<schema/>", {}});
        // a head of anyType that blocks restriction: a member of xs:int
        // may not stand for it (Part 1, 3.3.6 and 3.14.6 clause 2.1)
        c.push_back(Case{"substitution-blocked-by-an-anytype-head",
                         xs("<xs:element name=\"h\" block=\"restriction\"/><xs:element name=\"m\" type=\"xs:int\" substitutionGroup=\"h\"/>"
                            "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element ref=\"h\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><m>1</m></r>", "<r><h>x</h></r>"}});
        c.push_back(Case{"good-upa-sequence", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"a\"/><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><a/></r>", "<r><a/></r>"}});
        // ---- repetitions inside repetitions (Part 1, 3.8.6: the competing
        // particles are one particle, the schemas UPA-valid; the counts may
        // split in more than one way, and a document is valid when one
        // split is: W3C ctZ006, ctZ008/addB176, ctZ009, ctZ009_b/_d)
        c.push_back(Case{"nested-repeat-min2", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"2\"><xs:element name=\"a\" maxOccurs=\"2\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><a/></r>", "<r><a/></r>", "<r><a/><a/><a/></r>", "<r><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><a/></r>"}});
        c.push_back(Case{"nested-repeat-unbounded", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"2\" maxOccurs=\"unbounded\"><xs:element name=\"a\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><a/></r>", "<r><a/></r>", "<r><a/><a/><a/><a/><a/><a/></r>"}});
        c.push_back(Case{"nested-repeat-bounded", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"2\" maxOccurs=\"2\"><xs:element name=\"a\" maxOccurs=\"3\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/></r>", "<r><a/><a/></r>", "<r><a/><a/><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><a/><a/><a/></r>"}});
        c.push_back(Case{"nested-repeat-exact", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"2\" maxOccurs=\"2\"><xs:element name=\"a\" minOccurs=\"2\" maxOccurs=\"3\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><a/><a/></r>", "<r><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><a/><a/><a/></r>"}});
        c.push_back(Case{"nested-repeat-sequence", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"2\" maxOccurs=\"2\"><xs:element name=\"a\" maxOccurs=\"2\"/><xs:element name=\"b\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><a/><b/></r>", "<r><a/><b/><a/><b/></r>", "<r><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><b/></r>", "<r><a/><b/><b/></r>", "<r><a/><a/><a/><a/><a/></r>", "<r><a/></r>"}});
        c.push_back(Case{"nested-repeat-choice", xs("<xs:element name=\"r\"><xs:complexType><xs:choice minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:element name=\"foo\" minOccurs=\"3\" maxOccurs=\"5\"/>"
                                                    "<xs:element name=\"sg\" minOccurs=\"3\" maxOccurs=\"5\"/></xs:choice></xs:complexType></xs:element>"),
                         {"<r><foo/><foo/><foo/><foo/><foo/><foo/></r>", "<r><foo/><foo/></r>", "<r><foo/><foo/><foo/><foo/><foo/><foo/><foo/><foo/><foo/><foo/><foo/></r>", "<r><foo/><foo/><foo/><sg/><sg/></r>", "<r></r>"}});
        c.push_back(Case{"nested-repeat-groups", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:group ref=\"g\" minOccurs=\"2\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>"
                                                    "<xs:group name=\"g\"><xs:choice><xs:sequence minOccurs=\"3\" maxOccurs=\"unbounded\"><xs:element name=\"e1\" type=\"xs:string\"/></xs:sequence>"
                                                    "<xs:sequence><xs:element name=\"e2\" type=\"xs:string\"/></xs:sequence></xs:choice></xs:group>"),
                         {"<r><e1/><e1/><e1/><e1/><e1/><e1/></r>", "<r><e1/><e1/><e1/><e1/><e1/></r>", "<r><e1/><e1/></r>", "<r><e2/><e2/></r>", "<r><e2/></r>", "<r><e1/><e1/><e1/><e2/></r>", "<r/>"}});
        c.push_back(Case{"nested-repeat-optional-rest", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence maxOccurs=\"2\"><xs:element name=\"a\" minOccurs=\"0\"/><xs:element name=\"b\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><b/></r>", "<r><a/><b/><b/></r>", "<r><b/><b/></r>", "<r><b/><b/><b/></r>", "<r><a/><a/></r>", "<r><a/><a/><a/></r>"}});
        c.push_back(Case{"nested-repeat-three", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"2\" maxOccurs=\"2\"><xs:sequence minOccurs=\"1\" maxOccurs=\"2\"><xs:element name=\"a\" maxOccurs=\"2\"/></xs:sequence></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/></r>", "<r><a/><a/></r>", "<r><a/><a/><a/><a/><a/><a/><a/><a/></r>", "<r><a/><a/><a/><a/><a/><a/><a/><a/><a/></r>"}});

        // ---- simple content restricted, with its attributes (UBL 2.1's
        // code and identifier types; W3C ctD029-ctD035, ctE019)
        c.push_back(Case{"simple-content-restriction-attributes",
                         xs("<xs:complexType name=\"Code\"><xs:simpleContent><xs:extension base=\"xs:normalizedString\"><xs:attribute name=\"listID\" type=\"xs:normalizedString\"/>"
                            "<xs:attribute name=\"name\" type=\"xs:string\"/></xs:extension></xs:simpleContent></xs:complexType>"
                            "<xs:attributeGroup name=\"extra\"><xs:attribute name=\"lang\" type=\"xs:language\"/></xs:attributeGroup>"
                            "<xs:complexType name=\"Currency\"><xs:simpleContent><xs:restriction base=\"Code\"><xs:maxLength value=\"3\"/>"
                            "<xs:attribute name=\"listID\" type=\"xs:normalizedString\" use=\"required\"/><xs:attribute name=\"name\" use=\"prohibited\"/></xs:restriction></xs:simpleContent></xs:complexType>"
                            "<xs:complexType name=\"Wide\"><xs:simpleContent><xs:extension base=\"Code\"><xs:attributeGroup ref=\"extra\"/><xs:anyAttribute namespace=\"##other\" processContents=\"skip\"/></xs:extension></xs:simpleContent></xs:complexType>"
                            "<xs:complexType name=\"Narrow\"><xs:simpleContent><xs:restriction base=\"Wide\"><xs:enumeration value=\"EUR\"/><xs:enumeration value=\"PLN\"/>"
                            "<xs:attributeGroup ref=\"extra\"/><xs:anyAttribute namespace=\"##other\" processContents=\"skip\"/></xs:restriction></xs:simpleContent></xs:complexType>"
                            "<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"c\" type=\"Currency\" minOccurs=\"0\"/><xs:element name=\"n\" type=\"Narrow\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><c listID=\"ISO\">EUR</c></r>", "<r><c listID=\"ISO\">EURO</c></r>", "<r><c>EUR</c></r>", "<r><c listID=\"ISO\" name=\"x\">EUR</c></r>",
                          "<r><n lang=\"pl\" xmlns:o=\"urn:o\" o:x=\"1\">PLN</n></r>", "<r><n>USD</n></r>", "<r><n lang=\"1\">EUR</n></r>"}});
        c.push_back(Case{"bad-facet-name", xs("<xs:complexType name=\"C\"><xs:simpleContent><xs:extension base=\"xs:string\"/></xs:simpleContent></xs:complexType>"
                                              "<xs:complexType name=\"D\"><xs:simpleContent><xs:restriction base=\"C\"><xs:maxSize value=\"3\"/></xs:restriction></xs:simpleContent></xs:complexType>"),
                         {}});

        // ---- a prohibited attribute without a type in a complex
        // restriction (Part 1, 3.4.6 clause 2: prohibited uses are no
        // attribute uses; W3C attZ001, sun combined/009)
        c.push_back(Case{"restriction-prohibits-attribute",
                         xs("<xs:complexType name=\"B\"><xs:sequence><xs:element name=\"x\" minOccurs=\"0\"/></xs:sequence><xs:attribute name=\"a\" type=\"xs:int\"/>"
                            "<xs:attribute name=\"f\" type=\"xs:string\" fixed=\"k\"/></xs:complexType>"
                            "<xs:complexType name=\"R\"><xs:complexContent><xs:restriction base=\"B\"><xs:sequence><xs:element name=\"x\" minOccurs=\"0\"/></xs:sequence>"
                            "<xs:attribute name=\"a\" use=\"prohibited\"/><xs:attribute name=\"f\" use=\"prohibited\"/></xs:restriction></xs:complexContent></xs:complexType>"
                            "<xs:element name=\"r\" type=\"R\"/>"),
                         {"<r/>", "<r a=\"1\"/>", "<r f=\"k\"/>", "<r><x/></r>"}});
        c.push_back(Case{"bad-restriction-prohibits-required",
                         xs("<xs:complexType name=\"B\"><xs:attribute name=\"a\" type=\"xs:int\" use=\"required\"/></xs:complexType>"
                            "<xs:complexType name=\"R\"><xs:complexContent><xs:restriction base=\"B\"><xs:attribute name=\"a\" use=\"prohibited\"/></xs:restriction></xs:complexContent></xs:complexType>"),
                         {}});

        // ---- empty content: no character children at all (Part 1, 3.4.4
        // clause 2.1), white space beside an instruction or in a CDATA
        // section too
        c.push_back(Case{"empty-content-white-space", xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"e\" maxOccurs=\"unbounded\"><xs:complexType/></xs:element>"
                                                         "<xs:element name=\"s\" minOccurs=\"0\"><xs:simpleType><xs:restriction base=\"xs:string\"><xs:minLength value=\"1\"/></xs:restriction></xs:simpleType></xs:element>"
                                                         "</xs:sequence></xs:complexType></xs:element>"),
                         {"<r><e><?p?> </e></r>", "<r><e> <?p?></e></r>", "<r><e><?p?><![CDATA[ ]]></e></r>", "<r><e><?p?></e></r>", "<r><e> </e></r>", "<r><e><!--c--></e></r>",
                          "<r><e/><s><?p?><![CDATA[ ]]></s></r>", "<r><e/><s><![CDATA[ ]]></s></r>", "<r><e/><s> </s></r>"}});
        c.push_back(Case{"good-upa-nested",xs("<xs:element name=\"r\"><xs:complexType><xs:sequence><xs:sequence><xs:element name=\"a\"/><xs:element name=\"b\" minOccurs=\"0\" maxOccurs=\"unbounded\"/></xs:sequence><xs:element name=\"a\"/></xs:sequence></xs:complexType></xs:element>"),
                         {"<r><a/><b/><b/><a/></r>", "<r><a/><a/></r>", "<r><a/></r>"}});

        // ---- a small schema of common patterns of Unicode categories and
        // class escapes (\w, \i \c, \p{L}, each a class of hundreds of
        // ranges): 2.2 KB, compiled whole (5ced9763c's patterns' budget
        // refused it at the eighth)
        {
            const char* const patterns[] = {R"([\p{L}\p{N} .,-]+)", R"(\i\c*)", R"([\w.-]+@[\w.-]+)", R"([\p{L}\p{Nd}]{1,35})", R"(\w+)", R"(\p{L}+)",
                                            R"(\p{Lu}\p{Ll}*)", R"([\p{L}\p{M}' -]+)", R"(\S+( \S+)*)", R"([^\p{Cc}]*)", R"(\p{L}[\p{L}\p{Nd}_-]*)", R"([\p{Lu}\p{Nd}]{2,10})"};
            std::string b, seq;
            for (int i = 0; i < 12; ++i) {
                std::string n = std::to_string(i);
                b += "<xs:simpleType name=\"t" + n + "\"><xs:restriction base=\"xs:string\"><xs:pattern value=\"" + patterns[i] + "\"/></xs:restriction></xs:simpleType>";
                seq += "<xs:element name=\"p" + n + "\" type=\"t" + n + "\" minOccurs=\"0\"/>";
            }
            b += "<xs:element name=\"r\"><xs:complexType><xs:sequence>" + seq + "</xs:sequence></xs:complexType></xs:element>";
            c.push_back(Case{"common-category-patterns", xs(b),
                             {"<r><p0>Zażółć 12, x-y.</p0><p1>_a.b-c</p1><p2>jan.k@x-y.pl</p2><p3>Łódź90</p3><p4>słowo1</p4><p5>Ωμέγα</p5><p6>Ąbc</p6>"
                              "<p7>O'Neil Anne-Marie</p7><p8>a b c</p8><p9>tab-free</p9><p10>ż_9-x</p10><p11>PL61</p11></r>",
                              "<r><p0>a!</p0></r>", "<r><p1>1a</p1></r>", "<r><p2>a@</p2></r>", "<r><p3>" + std::string(36, 'x') + "</p3></r>", "<r><p4>a_b</p4></r>",
                              "<r><p5>a1</p5></r>", "<r><p6>ąbc</p6></r>", "<r><p7>x2</p7></r>", "<r><p8>a  b</p8></r>", "<r><p9>a&#127;b</p9></r>", "<r><p10>_x</p10></r>",
                              "<r><p11>pl61</p11></r>"}});
        }
        return c;
    }
}

TEST(XmlSchemaOracle, VerdictsAgreeWithXmllint) {
    SKIP_WITHOUT_XMLLINT();
    size_t documents = 0;
    for (auto& k : cases()) {
        SCOPED_TRACE(k.name);
        Oracle o = xmllint({{"s.xsd", k.schema}}, k.docs);
        auto s = xml_schema::parse(string(k.schema));
        for (auto& d : Deviations) {
            if (k.name == std::string(d.name) && !d.doc) {
                EXPECT_NE(o.compiled, d.valid) << "libxml2 now agrees on this one: " << d.clause;
                o.compiled = d.valid;
            }
        }
        ASSERT_EQ(s.has_value(), o.compiled) << (s ? std::string("compiled") : std::string(s.error().message().as_string_view())) << "\nxmllint:\n" << o.output;
        if (!s) continue;
        for (size_t i = 0; i < k.docs.size(); ++i) {
            SCOPED_TRACE(k.docs[i].substr(0, 200));
            Ours r = ours(*s, k.docs[i]);
            EXPECT_TRUE(r.agree) << r.disagreement;
            bool expected = o.valid[i];
            for (auto& d : Deviations) {
                if (d.doc && k.name == std::string(d.name) && k.docs[i] == d.doc) {
                    EXPECT_NE(expected, d.valid) << "libxml2 now agrees with the specification on this one: " << d.clause;
                    expected = d.valid;
                }
            }
            EXPECT_EQ(r.valid, expected) << "ours: " << (r.valid ? "valid" : r.first) << "\nxmllint:\n" << o.output;
            ++documents;
        }
    }
    EXPECT_GT(documents, 300u);
}


// ---- the W3C XML Schema test suite (xsdtests, data and metadata) and
// real schemas, where the coordinator put them on disk; skipped without

namespace {
    const fs::path Oracles = fs::path(std::getenv("HOME") ? std::getenv("HOME") : "") / "Programming" / "oracles";

    std::string slurp(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // A test group of the suite's metadata: its schema documents, whether
    // they make a schema, and its instances with their verdicts
    struct SuiteGroup {
        std::vector<fs::path> schemas;
        bool schema_valid = true;
        std::vector<std::pair<fs::path, bool>> instances;
    };

    bool find_group(const fs::path& meta, const std::string& name, SuiteGroup& out) {
        auto doc = xml::parse(string(slurp(meta)));
        if (!doc) return false;
        for (const xml& g : doc->children()) {
            if (!g.is_element() || g.local_name() != "testGroup" || g.attribute(string("name"), string()) != string(name)) continue;
            for (const xml& t : g.children()) {
                if (!t.is_element()) continue;
                bool schema = t.local_name() == "schemaTest";
                if (!schema && t.local_name() != "instanceTest") continue;
                optional<fs::path> instance;
                bool valid = true;
                for (const xml& k : t.children()) {
                    if (!k.is_element()) continue;
                    std::string href(k.attribute(string("{http://www.w3.org/1999/xlink}href"), string()).as_string_view());
                    if (k.local_name() == "schemaDocument") out.schemas.push_back(meta.parent_path() / href);
                    if (k.local_name() == "instanceDocument") instance = meta.parent_path() / href;
                    // XML Schema 1.0's verdict: one for 1.1 alone skipped
                    std::string version(k.attribute(string("version"), string()).as_string_view());
                    bool v11 = version.find("1.1") != std::string::npos && version.find("1.0") == std::string::npos;
                    if (k.local_name() == "expected" && !v11) valid = k.attribute(string("validity"), string()) == string("valid");
                }
                if (schema) out.schema_valid = valid;
                if (instance) out.instances.emplace_back(*instance, valid);
            }
            return true;
        }
        return false;
    }

    // A schema of documents on the disk: one loaded through the tree of its
    // directory (what it includes and imports found there), or several
    // given together (their imports of one another by namespace)
    expected<xml_schema, xml_schema::error> load_files(const std::vector<fs::path>& files) {
        if (files.size() == 1) {
            auto dir = io::dir_fs(string(files[0].parent_path().string()));
            if (!dir) return unexpected(xml_schema::error(errc::io, 0, string("no directory")));
            schema_options o;
            o.resolve = *dir;
            return xml_schema::load(*dir, string(files[0].filename().string()), o);
        }
        vector<string> texts;
        for (auto& f : files) texts.push_back(string(slurp(f)));
        return xml_schema::parse_all(texts);
    }
}

// Where the library departs from the suite's verdict on an instance, with
// the reason (xmllint does the same)
namespace {
    struct SuiteDeparture {
        const char* instance;
        bool valid;
        const char* reason;
    };

    const SuiteDeparture SuiteDepartures[] = {
        {"test264908_1.xml", false, "its root element is declared nowhere (an xsi:type alone): the library starts a validation at a declared root, as xmllint "
                                    "does (Part 1, 5.2: how a validation starts is the processor's); validate_options::lax_unknown_root skips such a root"},
    };
}

// The suite's groups that the reviews found misjudged: nested
// repetitions (ctZ006, ctZ008, ctZ009, ctZ009_b, ctZ009_d, addB176; a
// hundred to 10^8 repeats of an unbounded element, particlesZ034, Z036,
// Q005, stopped by the budget at d19e763a8, the invalid ones before their
// fault), simple content restricted with attributes (ctD029-ctD035,
// ctE019), a prohibited attribute without a type (attZ001, sun
// combined/009), a copy of the XML namespace's schema in the set (addB187,
// addB188); and those the sweep of every instance found (XSD fix 3):
// xsi:type of an element of anyType that blocks restriction (elemT026-029,
// 054-057, particlesIg003; Part 1, 3.4.6 and 3.14.6 clause 2.1), two IDs
// from an attribute wildcard (attZ014a/b; 3.4.4 clause 5), a prohibited
// attribute in an attribute group of a restriction (attZ015; 3.4.2 clause
// 3.2), a fixed value on mixed content with element children (ctZ013c/d,
// sun valueconstraint00701m1; 3.3.4 clause 5.2.2.1), a defaulted IDREFS
// (idZ012; 3.4.5), a field selecting a skipped attribute (idZ015) or two
// with xsi:nil (idL100; 3.11.4 clause 3), a union's fixed value compared
// as a value (stE050, 055, 065, 066; 3.3.4 clause 5.2.2.2.2). The verdicts
// are the suite's (XML Schema 1.0's where it gives two)
TEST(XmlSchemaOracle, W3cSuiteGroups) {
    fs::path suite = Oracles / "xsdtests";
    if (!fs::exists(suite / "suite.xml")) GTEST_SKIP() << "no W3C suite at " << suite;
    const std::pair<const char*, const char*> groups[] = {
        {"msMeta/ComplexType_w3c.xml", "ctZ006"}, {"msMeta/ComplexType_w3c.xml", "ctZ008"}, {"msMeta/ComplexType_w3c.xml", "ctZ009"},
        {"msMeta/ComplexType_w3c.xml", "ctZ009_b"}, {"msMeta/ComplexType_w3c.xml", "ctZ009_d"}, {"msMeta/Additional_w3c.xml", "addB176"},
        {"msMeta/ComplexType_w3c.xml", "ctD029"}, {"msMeta/ComplexType_w3c.xml", "ctD030"}, {"msMeta/ComplexType_w3c.xml", "ctD031"},
        {"msMeta/ComplexType_w3c.xml", "ctD032"}, {"msMeta/ComplexType_w3c.xml", "ctD033"}, {"msMeta/ComplexType_w3c.xml", "ctD034"},
        {"msMeta/ComplexType_w3c.xml", "ctD035"}, {"msMeta/ComplexType_w3c.xml", "ctE019"}, {"msMeta/Attribute_w3c.xml", "attZ001"},
        {"sunMeta/suntest.testSet", "test009"}, {"msMeta/Additional_w3c.xml", "addB187"}, {"msMeta/Additional_w3c.xml", "addB188"},
        {"msMeta/Particles_w3c.xml", "particlesZ034_a1"}, {"msMeta/Particles_w3c.xml", "particlesZ034_a2"}, {"msMeta/Particles_w3c.xml", "particlesZ034_a3"},
        {"msMeta/Particles_w3c.xml", "particlesZ034_b"}, {"msMeta/Particles_w3c.xml", "particlesZ036_a"}, {"msMeta/Particles_w3c.xml", "particlesZ036_b1"},
        {"msMeta/Particles_w3c.xml", "particlesZ036_b2"}, {"msMeta/Particles_w3c.xml", "particlesZ036_c"}, {"msMeta/Particles_w3c.xml", "particlesQ005"},
        {"msMeta/Element_w3c.xml", "elemT026"}, {"msMeta/Element_w3c.xml", "elemT027"}, {"msMeta/Element_w3c.xml", "elemT028"},
        {"msMeta/Element_w3c.xml", "elemT029"}, {"msMeta/Element_w3c.xml", "elemT054"}, {"msMeta/Element_w3c.xml", "elemT055"},
        {"msMeta/Element_w3c.xml", "elemT056"}, {"msMeta/Element_w3c.xml", "elemT057"}, {"msMeta/Particles_w3c.xml", "particlesIg003"},
        {"msMeta/Attribute_w3c.xml", "attZ014a"}, {"msMeta/Attribute_w3c.xml", "attZ014b"}, {"msMeta/Attribute_w3c.xml", "attZ015"},
        {"msMeta/ComplexType_w3c.xml", "ctZ013c"}, {"msMeta/ComplexType_w3c.xml", "ctZ013d"}, {"sunMeta/ElemDecl.testSet", "valueconstraint00701m1"},
        {"msMeta/IdentityConstraint_w3c.xml", "idZ012"}, {"msMeta/IdentityConstraint_w3c.xml", "idZ015"}, {"msMeta/IdentityConstraint_w3c.xml", "idL100"},
        {"msMeta/SimpleType_w3c.xml", "stE050"}, {"msMeta/SimpleType_w3c.xml", "stE055"}, {"msMeta/SimpleType_w3c.xml", "stE065"},
        {"msMeta/SimpleType_w3c.xml", "stE066"},
    };
    for (auto& [meta, name] : groups) {
        SCOPED_TRACE(name);
        SuiteGroup g;
        ASSERT_TRUE(find_group(suite / meta, name, g));
        ASSERT_FALSE(g.schemas.empty());
        auto s = load_files(g.schemas);
        ASSERT_EQ(s.has_value(), g.schema_valid) << (s ? std::string("compiled") : std::string(s.error().message().as_string_view()));
        if (!s) continue;
        for (auto& [instance, valid] : g.instances) {
            SCOPED_TRACE(instance.filename().string());
            Ours r = ours(*s, slurp(instance));
            EXPECT_TRUE(r.agree) << r.disagreement;
            bool expected = valid;
            for (auto& d : SuiteDepartures) {
                if (instance.filename() == d.instance) {
                    EXPECT_NE(expected, d.valid) << "the suite now agrees: " << d.reason;
                    expected = d.valid;
                }
            }
            EXPECT_EQ(r.valid, expected) << r.first;
            // an invalid one for its fault, never a budget's stop
            EXPECT_EQ(r.first.find("the validation stopped"), std::string::npos) << r.first;
        }
    }
}

namespace {
    // xmllint on documents against a schema of the disk, the network
    // locations the schemas import mapped to their local copies by an XML
    // catalog (the library is given the documents instead)
    Oracle xmllint_files(const fs::path& schema, const std::vector<std::pair<std::string, std::string>>& catalog, const std::vector<std::string>& docs) {
        Oracle o;
        sgcl_test::TempDir dir("xsd-real");
        std::string cat = "<?xml version=\"1.0\"?><catalog xmlns=\"urn:oasis:names:tc:entity:xmlns:xml:catalog\">";
        for (auto& [uri, file] : catalog) cat += "<uri name=\"" + uri + "\" uri=\"file://" + file + "\"/><system systemId=\"" + uri + "\" uri=\"file://" + file + "\"/>";
        put(dir.path() / "catalog.xml", cat + "</catalog>");
        std::string cmd = "XML_CATALOG_FILES='" + (dir.path() / "catalog.xml").string() + "' " + Xmllint + " --nonet --noout --schema '" + schema.string() + "'";
        for (size_t i = 0; i < docs.size(); ++i) {
            std::string name = "doc" + std::to_string(i) + ".xml";
            put(dir.path() / name, docs[i]);
            cmd += " '" + (dir.path() / name).string() + "'";
        }
        cmd += " 2>&1";
        if (FILE* f = ::popen(cmd.c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) o.output.append(buf, n);
            ::pclose(f);
        }
        o.compiled = o.output.find("failed to compile") == std::string::npos;
        for (size_t i = 0; i < docs.size(); ++i) {
            o.valid.push_back(o.output.find((dir.path() / ("doc" + std::to_string(i) + ".xml")).string() + " validates") != std::string::npos);
        }
        return o;
    }

    void agree_on(const char* what, const xml_schema& s, const Oracle& o, const std::vector<std::string>& docs) {
        SCOPED_TRACE(what);
        ASSERT_TRUE(o.compiled) << o.output.substr(0, 2000);
        for (size_t i = 0; i < docs.size(); ++i) {
            SCOPED_TRACE(docs[i].substr(0, 300));
            Ours r = ours(s, docs[i]);
            EXPECT_TRUE(r.agree) << r.disagreement;
            EXPECT_EQ(r.valid, o.valid[i]) << "ours: " << (r.valid ? "valid" : r.first) << "\nxmllint:\n" << o.output.substr(0, 3000);
        }
    }
}

// Real schemas (W3C, OASIS, the Polish KSeF FA(3)) compile, and their
// documents get xmllint's verdicts: UBL 2.1's examples, and documents
// written here for the others (valid ones and ones with a fault each)
TEST(XmlSchemaOracle, RealSchemasAgreeWithXmllint) {
    SKIP_WITHOUT_XMLLINT();
    fs::path g14 = Oracles / "specs" / "g14";
    fs::path sc = g14 / "schemas";
    if (!fs::exists(sc / "xml.xsd")) GTEST_SKIP() << "no real schemas at " << sc;
    const std::string Xml = (sc / "xml.xsd").string(), Dsig = (sc / "xmldsig-core-schema.xsd").string(), Enc = (sc / "xenc-schema.xsd").string();
    auto files = [&](std::vector<fs::path> f) {
        auto s = load_files(f);
        EXPECT_TRUE(s) << f[0].filename().string() << ": " << (s ? std::string() : std::string(s.error().message().as_string_view()));
        return s;
    };
    {
        // XHTML 1.0 strict, with the built-in xml: attributes and with xml.xsd in the set
        std::vector<std::string> docs = {
            "<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:lang=\"en\" lang=\"en\"><head><title>t</title></head><body><p>a <b>b</b></p><ul><li>x</li></ul></body></html>",
            "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head><body><li>x</li></body></html>",
            "<html xmlns=\"http://www.w3.org/1999/xhtml\"><body><p/></body></html>",
            "<html xmlns=\"http://www.w3.org/1999/xhtml\" xml:space=\"keep\"><head><title>t</title></head><body/></html>",
            "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><title>t</title></head><body><table><tr><td>1</td></tr></table><p dir=\"up\">x</p></body></html>"};
        Oracle o = xmllint_files(sc / "xhtml1-strict.xsd", {{"http://www.w3.org/2001/xml.xsd", Xml}}, docs);
        if (auto s = files({sc / "xhtml1-strict.xsd"})) agree_on("xhtml", *s, o, docs);
        if (auto s = files({sc / "xhtml1-strict.xsd", sc / "xml.xsd"})) agree_on("xhtml + xml.xsd", *s, o, docs);
    }
    {
        // SOAP 1.1 and 1.2 envelopes
        std::vector<std::string> d11 = {"<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Header/><s:Body><m:x xmlns:m=\"urn:m\"/></s:Body></s:Envelope>",
                                        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body/><s:Header/></s:Envelope>",
                                        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault><faultcode>s:Client</faultcode><faultstring>x</faultstring></s:Fault></s:Body></s:Envelope>",
                                        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><s:Fault><faultstring>x</faultstring></s:Fault></s:Body></s:Envelope>"};
        Oracle o11 = xmllint_files(sc / "soap11-envelope.xsd", {}, d11);
        if (auto s = files({sc / "soap11-envelope.xsd"})) agree_on("soap 1.1", *s, o11, d11);
        std::vector<std::string> d12 = {"<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\"><e:Body><m:x xmlns:m=\"urn:m\"/></e:Body></e:Envelope>",
                                        "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\"><e:Header><m:h xmlns:m=\"urn:m\" e:mustUnderstand=\"true\" e:role=\"urn:r\"/></e:Header><e:Body/></e:Envelope>",
                                        "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\"><e:Header><m:h xmlns:m=\"urn:m\" e:mustUnderstand=\"maybe\"/></e:Header><e:Body/></e:Envelope>",
                                        "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\"><e:Body><e:Fault><e:Code><e:Value>e:Sender</e:Value></e:Code><e:Reason><e:Text xml:lang=\"en\">x</e:Text></e:Reason></e:Fault></e:Body></e:Envelope>",
                                        "<e:Envelope xmlns:e=\"http://www.w3.org/2003/05/soap-envelope\"><e:Body><e:Fault><e:Code><e:Value>e:Sender</e:Value></e:Code><e:Reason><e:Text>x</e:Text></e:Reason></e:Fault></e:Body></e:Envelope>"};
        Oracle o12 = xmllint_files(sc / "soap12-envelope.xsd", {{"http://www.w3.org/2001/xml.xsd", Xml}}, d12);
        if (auto s = files({sc / "soap12-envelope.xsd"})) agree_on("soap 1.2", *s, o12, d12);
        if (auto s = files({sc / "soap12-envelope.xsd", sc / "xml.xsd"})) agree_on("soap 1.2 + xml.xsd", *s, o12, d12);
    }
    {
        // SAML 2.0 metadata (xmldsig, xenc, the assertion schema and xml.xsd beside it)
        std::vector<std::string> docs = {
            "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" entityID=\"https://sp.example.com\"><md:SPSSODescriptor protocolSupportEnumeration=\"urn:oasis:names:tc:SAML:2.0:protocol\">"
            "<md:AssertionConsumerService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST\" Location=\"https://sp.example.com/acs\" index=\"0\"/></md:SPSSODescriptor>"
            "<md:Organization><md:OrganizationName xml:lang=\"en\">E</md:OrganizationName><md:OrganizationDisplayName xml:lang=\"en\">E</md:OrganizationDisplayName><md:OrganizationURL xml:lang=\"en\">https://e</md:OrganizationURL></md:Organization></md:EntityDescriptor>",
            "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" entityID=\"https://sp.example.com\"><md:SPSSODescriptor protocolSupportEnumeration=\"urn:oasis:names:tc:SAML:2.0:protocol\">"
            "<md:AssertionConsumerService Binding=\"urn:b\" Location=\"https://sp.example.com/acs\"/></md:SPSSODescriptor></md:EntityDescriptor>",
            "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" entityID=\"https://sp.example.com\"><md:Organization><md:OrganizationName>E</md:OrganizationName>"
            "<md:OrganizationDisplayName xml:lang=\"en\">E</md:OrganizationDisplayName><md:OrganizationURL xml:lang=\"en\">https://e</md:OrganizationURL></md:Organization></md:EntityDescriptor>",
            "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\" entityID=\"https://idp\"><md:IDPSSODescriptor protocolSupportEnumeration=\"urn:p\">"
            "<md:KeyDescriptor use=\"signing\"><ds:KeyInfo><ds:KeyName>k</ds:KeyName></ds:KeyInfo></md:KeyDescriptor>"
            "<md:SingleSignOnService Binding=\"urn:b\" Location=\"https://idp/sso\"/></md:IDPSSODescriptor></md:EntityDescriptor>"};
        Oracle o = xmllint_files(sc / "saml-schema-metadata-2.0.xsd",
                                 {{"http://www.w3.org/2001/xml.xsd", Xml}, {"http://www.w3.org/TR/2002/REC-xmldsig-core-20020212/xmldsig-core-schema.xsd", Dsig},
                                  {"http://www.w3.org/TR/xmldsig-core/xmldsig-core-schema.xsd", Dsig}, {"http://www.w3.org/TR/2002/REC-xmlenc-core-20021210/xenc-schema.xsd", Enc},
                                  {"http://www.w3.org/TR/xmlenc-core/xenc-schema.xsd", Enc}, {"saml-schema-assertion-2.0.xsd", (sc / "saml-schema-assertion-2.0.xsd").string()}},
                                 docs);
        if (auto s = files({sc / "saml-schema-metadata-2.0.xsd", sc / "saml-schema-assertion-2.0.xsd", sc / "xmldsig-core-schema.xsd", sc / "xenc-schema.xsd", sc / "xml.xsd"})) {
            agree_on("saml metadata", *s, o, docs);
        }
    }
    {
        // KSeF FA(3): the four documents given together (their includes and
        // import name crd.gov.pl locations, never fetched)
        fs::path k = sc / "ksef";
        const std::string Base = "http://crd.gov.pl/xml/schematy/dziedzinowe/mf/2022/01/05/eD/DefinicjeTypy/";
        std::vector<std::string> docs = {
            "<Faktura xmlns=\"http://crd.gov.pl/wzor/2025/06/25/13775/\"/>",
            "<Faktura xmlns=\"http://crd.gov.pl/wzor/2025/06/25/13775/\"><Naglowek><KodFormularza kodSystemowy=\"FA (3)\" wersjaSchemy=\"1-0E\">FA</KodFormularza>"
            "<WariantFormularza>3</WariantFormularza><DataWytworzeniaFa>2026-02-01T10:00:00Z</DataWytworzeniaFa></Naglowek></Faktura>"};
        Oracle o = xmllint_files(k / "ksef-fa3-schemat.xsd",
                                 {{Base + "StrukturyDanych_v10-0E.xsd", (k / "StrukturyDanych_v10-0E.xsd").string()},
                                  {Base + "ElementarneTypyDanych_v10-0E.xsd", (k / "ElementarneTypyDanych_v10-0E.xsd").string()},
                                  {Base + "KodyKrajow_v10-0E.xsd", (k / "KodyKrajow_v10-0E.xsd").string()}},
                                 docs);
        if (auto s = files({k / "ksef-fa3-schemat.xsd", k / "StrukturyDanych_v10-0E.xsd", k / "ElementarneTypyDanych_v10-0E.xsd", k / "KodyKrajow_v10-0E.xsd"})) {
            agree_on("ksef fa(3)", *s, o, docs);
        }
    }
    {
        // UBL 2.1: every example whose document type has a 2.1 schema
        fs::path ubl = g14 / "UBL-2.1";
        if (!fs::exists(ubl / "xml")) return;
        std::vector<fs::path> samples;
        for (auto& e : fs::directory_iterator(ubl / "xml")) {
            if (e.path().extension() == ".xml") samples.push_back(e.path());
        }
        std::sort(samples.begin(), samples.end());
        size_t checked = 0;
        for (auto& p : samples) {
            std::string text = slurp(p);
            auto root = xml::parse(string(text));
            if (!root) continue;
            std::string type(root->local_name().as_string_view());
            fs::path main = ubl / "xsd" / "maindoc" / ("UBL-" + type + "-2.1.xsd");
            if (!fs::exists(main)) continue;
            SCOPED_TRACE(p.filename().string());
            Oracle o = xmllint_files(main, {}, {text});
            auto dir = io::dir_fs(string(ubl.string()));
            ASSERT_TRUE(dir);
            schema_options opt;
            opt.resolve = *dir;
            auto s = xml_schema::load(*dir, string("xsd/maindoc/UBL-" + type + "-2.1.xsd"), opt);
            ASSERT_TRUE(s) << std::string(s ? "" : s.error().message().as_string_view());
            agree_on(type.c_str(), *s, o, {text});
            ++checked;
        }
        EXPECT_GT(checked, 30u);
    }
}
