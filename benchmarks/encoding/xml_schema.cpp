//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML Schema of the encoding module: an invoice's schema (UBL-like: named
// types, patterns, enumerations, decimals with digits, dates, a key and a
// keyref) and a document of `lines` invoice lines (about 230 bytes each;
// 45 000 lines are 10 MB). Go's standard library has no validator; the
// reference is libxml2's xmllint on the same files (`write` puts them in a
// directory; `xmllint --noout --timing --schema invoice.xsd invoice.xml`
// prints the validation's own time).
//   xml_schema sgcl [op=valid] [lines=45000] [seconds=2]
//
//   compile   xml_schema::parse of the schema
//   valid     validate(text) of the document
//   tree      validate(xml) of the document parsed once
//   stream    validate(io::reader) of the document read 64 KB at a time
//   write     the schema and the document into the directory `dir` (argument 3)
//   repeat    validate(xml) of `lines` elements <a/> (default 100 000) under a
//             repetition of up to `max` (argument 5, default 100) repeats of
//             an unbounded a, a model whose counts split ((a+){1,100}, W3C
//             particlesZ034); max=1 is the plain a+ (no split)
//   repeat-write  that schema and document into `dir` (argument 3), for xmllint
//
// Prints nanoseconds per operation and megabytes of the document a second.
#include <benchmarks/common.h>
#include <sgcl/encoding/xml_schema.h>
#include <sgcl/io.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>

using namespace sgcl;
using encoding::xml;
using encoding::xml_schema;

namespace {
    volatile size_t sink = 0;

    const char* const Schema = R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema" targetNamespace="urn:bench:invoice" xmlns:i="urn:bench:invoice" elementFormDefault="qualified">
  <xs:simpleType name="Id"><xs:restriction base="xs:token"><xs:pattern value="[A-Z]{2}/[0-9]{4}/[0-9]{1,8}"/></xs:restriction></xs:simpleType>
  <xs:simpleType name="Currency"><xs:restriction base="xs:token"><xs:enumeration value="PLN"/><xs:enumeration value="EUR"/><xs:enumeration value="USD"/><xs:enumeration value="GBP"/></xs:restriction></xs:simpleType>
  <xs:simpleType name="Amount"><xs:restriction base="xs:decimal"><xs:totalDigits value="18"/><xs:fractionDigits value="2"/></xs:restriction></xs:simpleType>
  <xs:simpleType name="Quantity"><xs:restriction base="xs:decimal"><xs:totalDigits value="22"/><xs:fractionDigits value="6"/><xs:minExclusive value="0"/></xs:restriction></xs:simpleType>
  <xs:simpleType name="TaxId"><xs:restriction base="xs:string"><xs:pattern value="[0-9]{10}"/></xs:restriction></xs:simpleType>
  <xs:simpleType name="Text"><xs:restriction base="xs:string"><xs:minLength value="1"/><xs:maxLength value="256"/></xs:restriction></xs:simpleType>
  <xs:simpleType name="Unit"><xs:restriction base="xs:token"><xs:enumeration value="pcs"/><xs:enumeration value="kg"/><xs:enumeration value="h"/><xs:enumeration value="m"/></xs:restriction></xs:simpleType>
  <xs:complexType name="Address"><xs:sequence>
    <xs:element name="Street" type="i:Text"/><xs:element name="City" type="i:Text"/><xs:element name="PostalCode" type="xs:token"/>
    <xs:element name="Country"><xs:simpleType><xs:restriction base="xs:token"><xs:pattern value="[A-Z]{2}"/></xs:restriction></xs:simpleType></xs:element>
  </xs:sequence></xs:complexType>
  <xs:complexType name="Party"><xs:sequence>
    <xs:element name="Name" type="i:Text"/><xs:element name="TaxId" type="i:TaxId"/><xs:element name="Address" type="i:Address"/>
    <xs:element name="Email" type="xs:string" minOccurs="0"/>
  </xs:sequence></xs:complexType>
  <xs:complexType name="Line"><xs:sequence>
    <xs:element name="Item" type="i:Text"/>
    <xs:element name="Quantity"><xs:complexType><xs:simpleContent><xs:extension base="i:Quantity"><xs:attribute name="unit" type="i:Unit" use="required"/></xs:extension></xs:simpleContent></xs:complexType></xs:element>
    <xs:element name="Price" type="i:Amount"/><xs:element name="Net" type="i:Amount"/>
    <xs:element name="Rate"><xs:simpleType><xs:restriction base="xs:int"><xs:enumeration value="0"/><xs:enumeration value="5"/><xs:enumeration value="8"/><xs:enumeration value="23"/></xs:restriction></xs:simpleType></xs:element>
    <xs:element name="Note" type="i:Text" minOccurs="0" maxOccurs="3"/>
  </xs:sequence><xs:attribute name="no" type="xs:positiveInteger" use="required"/></xs:complexType>
  <xs:element name="Invoice"><xs:complexType><xs:sequence>
    <xs:element name="Id" type="i:Id"/><xs:element name="Issued" type="xs:date"/><xs:element name="Due" type="xs:date" minOccurs="0"/>
    <xs:element name="Currency" type="i:Currency"/>
    <xs:element name="Seller" type="i:Party"/><xs:element name="Buyer" type="i:Party"/>
    <xs:element name="Line" type="i:Line" maxOccurs="unbounded"/>
    <xs:element name="Total" type="i:Amount"/>
    <xs:element name="Ref" minOccurs="0" maxOccurs="unbounded"><xs:complexType><xs:attribute name="line" type="xs:positiveInteger"/></xs:complexType></xs:element>
  </xs:sequence></xs:complexType>
  <xs:key name="lineNo"><xs:selector xpath="i:Line"/><xs:field xpath="@no"/></xs:key>
  <xs:keyref name="lineRef" refer="i:lineNo"><xs:selector xpath="i:Ref"/><xs:field xpath="@line"/></xs:keyref>
  </xs:element>
</xs:schema>
)";

    std::string party(const char* name) {
        return std::string("<Name>") + name + "</Name><TaxId>5260250274</TaxId><Address><Street>ul. Marszalkowska 1</Street><City>Warszawa</City>"
               "<PostalCode>00-001</PostalCode><Country>PL</Country></Address>";
    }

    std::string document(size_t lines) {
        std::string d = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Invoice xmlns=\"urn:bench:invoice\">\n<Id>FV/2026/12345</Id><Issued>2026-10-18</Issued><Currency>PLN</Currency>\n<Seller>" +
                        party("Seller sp. z o.o.") + "</Seller>\n<Buyer>" + party("Buyer S.A.") + "</Buyer>\n";
        const char* units[] = {"pcs", "kg", "h", "m"};
        const char* rates[] = {"23", "8", "5", "0"};
        for (size_t i = 1; i <= lines; ++i) {
            char buf[512];
            std::snprintf(buf, sizeof buf,
                          "<Line no=\"%zu\"><Item>Service or goods number %zu</Item><Quantity unit=\"%s\">%zu.%03zu</Quantity><Price>%zu.%02zu</Price><Net>%zu.%02zu</Net><Rate>%s</Rate>%s</Line>\n",
                          i, i, units[i % 4], i % 97 + 1, i % 1000, i % 9973, i % 100, (i % 9973) * (i % 97 + 1), i % 100, rates[i % 4],
                          i % 5 == 0 ? "<Note>a note on the line</Note>" : "");
            d += buf;
        }
        d += "<Total>123456789.12</Total>\n";
        for (size_t i = 1; i <= lines / 100; ++i) d += "<Ref line=\"" + std::to_string(i * 7 % lines + 1) + "\"/>";
        return d + "\n</Invoice>\n";
    }

    std::string repeat_schema(const std::string& max) {
        return "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\">\n  <xs:element name=\"r\"><xs:complexType><xs:sequence maxOccurs=\"" + max +
               "\"><xs:element name=\"a\" maxOccurs=\"unbounded\"/></xs:sequence></xs:complexType></xs:element>\n</xs:schema>\n";
    }

    std::string repeat_document(size_t n) {
        std::string d = "<r>";
        for (size_t i = 0; i < n; ++i) d += "<a/>";
        return d + "</r>";
    }

    struct Chunks {
        using families = sgcl::families<io::family::reader>;
        std::string_view data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> out) {
            size_t n = std::min({out.size(), data.size() - at, size_t(65536)});
            std::memcpy(out.data(), data.data() + at, n);
            at += n;
            return n;
        }
    };

    template<class F>
    double timed(double seconds, long& count, F&& f) {
        f();
        auto t0 = bench::Clock::now();
        count = 0;
        while (bench::seconds_since(t0) < seconds) {
            f();
            ++count;
        }
        return bench::seconds_since(t0);
    }
}

int main(int argc, char** argv) {
    std::string variant = argc > 1 ? argv[1] : "sgcl";
    std::string op = argc > 2 ? argv[2] : "valid";
    if (op == "write") {
        std::string dir = argc > 3 ? argv[3] : ".";
        size_t lines = argc > 4 ? size_t(std::atol(argv[4])) : 45000;
        std::ofstream(dir + "/invoice.xsd") << Schema;
        std::ofstream(dir + "/invoice.xml") << document(lines);
        return 0;
    }
    if (op == "repeat-write") {
        std::string dir = argc > 3 ? argv[3] : ".";
        size_t n = argc > 4 ? size_t(std::atol(argv[4])) : 100000;
        std::ofstream(dir + "/repeat.xsd") << repeat_schema(argc > 5 ? argv[5] : "100");
        std::ofstream(dir + "/repeat.xml") << repeat_document(n);
        return 0;
    }
    if (op == "repeat") {
        size_t n = argc > 3 ? size_t(std::atol(argv[3])) : 100000;
        double seconds = argc > 4 ? std::atof(argv[4]) : 2;
        std::string max = argc > 5 ? argv[5] : "100";
        xml_schema s = xml_schema::parse(string(repeat_schema(max))).value();
        std::string doc = repeat_document(n);
        xml tree = xml::parse(string(doc)).value();
        // the verdict printed (d19e763a8 stopped such a document at a[454])
        auto verdict = s.validate(tree);
        std::string first = verdict ? std::string("valid") : std::string(verdict.error()[0].path.as_string_view()) + ": " + std::string(verdict.error()[0].message.as_string_view());
        long count = 0;
        double t = timed(seconds, count, [&] { sink += s.validate(tree).has_value(); });
        double ns = t * 1e9 / double(count);
        std::printf("xml_schema sgcl repeat max=%s elements=%zu: %.0f ns/op, %.1f ns/element (%s)\n", max.c_str(), n, ns, ns / double(n), first.c_str());
        return 0;
    }
    size_t lines = argc > 3 ? size_t(std::atol(argv[3])) : 45000;
    double seconds = argc > 4 ? std::atof(argv[4]) : 2;
    if (variant != "sgcl") {
        std::fprintf(stderr, "variants: sgcl (the reference is xmllint on `write`'s files)\n");
        return 2;
    }
    string schema_text(Schema);
    xml_schema s = xml_schema::parse(schema_text).value();
    std::string doc = document(lines);
    string text(doc);
    long count = 0;
    double t = 0;
    if (op == "compile") {
        t = timed(seconds, count, [&] { sink += xml_schema::parse(schema_text)->elements().size(); });
    } else if (op == "valid") {
        if (!s.validate(text)) {
            std::fprintf(stderr, "the document does not validate\n");
            return 1;
        }
        t = timed(seconds, count, [&] { sink += s.validate(text).has_value(); });
    } else if (op == "tree") {
        xml tree = xml::parse(text).value();
        t = timed(seconds, count, [&] { sink += s.validate(tree).has_value(); });
    } else if (op == "stream") {
        t = timed(seconds, count, [&] { sink += s.validate(io::reader(Chunks{doc})).has_value(); });
    } else {
        std::fprintf(stderr, "unknown op %s\n", op.c_str());
        return 2;
    }
    double ns = t * 1e9 / double(count);
    std::printf("xml_schema sgcl %s lines=%zu: %.0f ns/op, %.1f MB/s (%zu bytes)\n", op.c_str(), lines, ns, op == "compile" ? 0.0 : double(doc.size()) / (ns / 1e9) / 1e6, doc.size());
    return 0;
}
