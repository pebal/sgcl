//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Any bytes as a document validated against one of a fixed set of XML
// Schemas (the first byte chooses; identity constraints, substitution
// groups, wildcards, all, mixed and nil content, lists, unions, patterns,
// IDs, repetitions inside repetitions): the text's violations equal a stream's read in pieces of any sizes
// (streaming == one-shot: the same messages, paths, lines and columns), and
// a document that parses as a tree has the same verdict, messages and paths
// by its tree (read keeping white space; read with the default options too
// when no instruction is inside, white space beside one being left out of
// such a tree). The last schema's model, repetitions inside repetitions
// whose counts split (W3C particlesZ034/Z036's (a+){1,100}, minimums above
// one), is also matched by a Thompson automaton of the same regular
// language, its counted repetitions written out (Part 1, 3.8.4/3.9.4): a
// root r of empty children a-e alone (no text, no attributes) is valid
// exactly when the automaton takes the children's names.
//
//   tests/fuzz/run.sh tests/encoding/fuzz/xsd_validate_fuzz.cpp 300
#include <sgcl/encoding/xml_schema.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

#define XS "<xs:schema xmlns:xs=\"http://www.w3.org/2001/XMLSchema\" "
    const char* const Schemas[] = {
        // identity constraints, IDs, a list and a union, a pattern
        XS "><xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"p\" minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:complexType><xs:sequence>"
           "<xs:element name=\"n\" type=\"xs:decimal\" minOccurs=\"0\"/></xs:sequence><xs:attribute name=\"id\" type=\"xs:ID\"/><xs:attribute name=\"k\" type=\"xs:int\"/>"
           "<xs:attribute name=\"refs\" type=\"xs:IDREFS\"/><xs:attribute name=\"l\"><xs:simpleType><xs:list itemType=\"xs:date\"/></xs:simpleType></xs:attribute></xs:complexType></xs:element>"
           "<xs:element name=\"q\" minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:complexType><xs:attribute name=\"to\" type=\"xs:int\"/></xs:complexType></xs:element>"
           "<xs:element name=\"u\" minOccurs=\"0\"><xs:simpleType><xs:union memberTypes=\"xs:boolean xs:duration\"><xs:simpleType><xs:restriction base=\"xs:string\"><xs:pattern value=\"[a-c]{2,4}\\d?\"/></xs:restriction></xs:simpleType></xs:union></xs:simpleType></xs:element>"
           "</xs:sequence></xs:complexType>"
           "<xs:key name=\"key\"><xs:selector xpath=\"p\"/><xs:field xpath=\"@k\"/></xs:key><xs:keyref name=\"ref\" refer=\"key\"><xs:selector xpath=\"q\"/><xs:field xpath=\"@to\"/></xs:keyref>"
           "<xs:unique name=\"un\"><xs:selector xpath=\".//p\"/><xs:field xpath=\"n\"/></xs:unique></xs:element></xs:schema>",
        // substitution groups, abstract heads, xsi:type, nil, wildcards
        XS "targetNamespace=\"urn:t\" xmlns:t=\"urn:t\" elementFormDefault=\"qualified\">"
           "<xs:complexType name=\"A\"><xs:sequence><xs:element name=\"a\" type=\"xs:string\" nillable=\"true\" minOccurs=\"0\"/></xs:sequence><xs:attribute name=\"x\" type=\"xs:boolean\"/></xs:complexType>"
           "<xs:complexType name=\"B\"><xs:complexContent><xs:extension base=\"t:A\"><xs:sequence><xs:any namespace=\"##other\" processContents=\"lax\" minOccurs=\"0\" maxOccurs=\"3\"/></xs:sequence>"
           "<xs:anyAttribute processContents=\"skip\"/></xs:extension></xs:complexContent></xs:complexType>"
           "<xs:element name=\"h\" type=\"t:A\" abstract=\"true\"/><xs:element name=\"m\" type=\"t:B\" substitutionGroup=\"t:h\"/><xs:element name=\"k\" type=\"t:A\" substitutionGroup=\"t:h\"/>"
           "<xs:element name=\"r\"><xs:complexType><xs:choice minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:element ref=\"t:h\"/><xs:element name=\"v\" type=\"xs:int\" nillable=\"true\"/>"
           "<xs:any namespace=\"urn:s\" processContents=\"skip\"/></xs:choice></xs:complexType></xs:element></xs:schema>",
        // all, mixed, empty, simple content, fixed and default values, counts
        XS "><xs:element name=\"r\"><xs:complexType><xs:sequence><xs:element name=\"all\" minOccurs=\"0\"><xs:complexType><xs:all><xs:element name=\"a\"/><xs:element name=\"b\" minOccurs=\"0\"/>"
           "<xs:element name=\"c\" type=\"xs:int\" default=\"5\"/></xs:all></xs:complexType></xs:element>"
           "<xs:element name=\"mix\" minOccurs=\"0\" maxOccurs=\"2\"><xs:complexType mixed=\"true\"><xs:sequence><xs:element name=\"i\" minOccurs=\"0\" maxOccurs=\"1000\"/></xs:sequence></xs:complexType></xs:element>"
           "<xs:element name=\"e\" minOccurs=\"0\"><xs:complexType/></xs:element>"
           "<xs:element name=\"price\" minOccurs=\"0\"><xs:complexType><xs:simpleContent><xs:extension base=\"xs:decimal\"><xs:attribute name=\"cur\" fixed=\"PLN\"/></xs:extension></xs:simpleContent></xs:complexType></xs:element>"
           "<xs:element name=\"f\" type=\"xs:token\" fixed=\"a b\" minOccurs=\"0\"/>"
           "<xs:element name=\"rec\" type=\"T\" minOccurs=\"0\"/></xs:sequence></xs:complexType></xs:element>"
           "<xs:complexType name=\"T\"><xs:sequence><xs:element name=\"rec\" type=\"T\" minOccurs=\"0\" maxOccurs=\"2\"/></xs:sequence><xs:attribute name=\"d\" type=\"xs:dateTime\"/></xs:complexType></xs:schema>",
        // repetitions inside repetitions (the counts split), unions of
        // unions, an enumeration, empty content
        XS "><xs:simpleType name=\"u0\"><xs:union memberTypes=\"xs:int xs:boolean\"/></xs:simpleType><xs:simpleType name=\"u1\"><xs:union memberTypes=\"u0 u0 xs:date\"/></xs:simpleType>"
           "<xs:simpleType name=\"en\"><xs:restriction base=\"xs:token\"><xs:enumeration value=\"a\"/><xs:enumeration value=\"b c\"/><xs:enumeration value=\"d\"/></xs:restriction></xs:simpleType>"
           "<xs:element name=\"r\"><xs:complexType><xs:sequence minOccurs=\"0\" maxOccurs=\"3\"><xs:sequence minOccurs=\"2\" maxOccurs=\"2\"><xs:element name=\"a\" maxOccurs=\"2\"/>"
           "<xs:element name=\"b\" minOccurs=\"0\"/></xs:sequence><xs:choice minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:element name=\"u\" type=\"u1\" minOccurs=\"2\" maxOccurs=\"3\"/>"
           "<xs:element name=\"e\" type=\"en\"/><xs:element name=\"z\"><xs:complexType/></xs:element></xs:choice></xs:sequence></xs:complexType></xs:element></xs:schema>",
        // counts that split as ranges: (a+){1,100}, b?, ((c{2,3}){2,5}|d)*,
        // ((e{1,2}){2,4}){0,3}
        XS "><xs:element name=\"r\"><xs:complexType><xs:sequence>"
           "<xs:sequence maxOccurs=\"100\"><xs:element name=\"a\" maxOccurs=\"unbounded\"/></xs:sequence><xs:element name=\"b\" minOccurs=\"0\"/>"
           "<xs:choice minOccurs=\"0\" maxOccurs=\"unbounded\"><xs:sequence minOccurs=\"2\" maxOccurs=\"5\"><xs:element name=\"c\" minOccurs=\"2\" maxOccurs=\"3\"/></xs:sequence>"
           "<xs:element name=\"d\"/></xs:choice>"
           "<xs:sequence minOccurs=\"0\" maxOccurs=\"3\"><xs:sequence minOccurs=\"2\" maxOccurs=\"4\"><xs:element name=\"e\" maxOccurs=\"2\"/></xs:sequence></xs:sequence>"
           "</xs:sequence></xs:complexType></xs:element></xs:schema>",
    };
#undef XS
    constexpr size_t Ranges = 4;   // the schema the automaton checks

    // A Thompson automaton: a state's empty moves and its one move on a name
    struct Nfa {
        std::vector<std::vector<int>> empty;
        std::vector<std::pair<char, int>> step;

        int state() {
            empty.emplace_back();
            step.emplace_back('\0', -1);
            return int(empty.size()) - 1;
        }
    };

    struct Frag {
        int in, out;
    };

    Frag sym(Nfa& n, char c) {
        Frag f{n.state(), n.state()};
        n.step[size_t(f.in)] = {c, f.out};
        return f;
    }

    Frag seq(Nfa& n, Frag a, Frag b) {
        n.empty[size_t(a.out)].push_back(b.in);
        return Frag{a.in, b.out};
    }

    Frag alt(Nfa& n, Frag a, Frag b) {
        Frag f{n.state(), n.state()};
        n.empty[size_t(f.in)] = {a.in, b.in};
        n.empty[size_t(a.out)].push_back(f.out);
        n.empty[size_t(b.out)].push_back(f.out);
        return f;
    }

    // r{min,max} (max 0: unbounded), each copy made anew
    template<class Make>
    Frag repeat(Nfa& n, const Make& make, int min, int max) {
        Frag f{n.state(), n.state()};
        int at = f.in;
        for (int i = 0; i < min; ++i) at = seq(n, Frag{at, at}, make()).out;
        if (max == 0) {
            Frag r = make();
            n.empty[size_t(at)].push_back(r.in);
            n.empty[size_t(r.out)].push_back(r.in);
            n.empty[size_t(at)].push_back(f.out);
            n.empty[size_t(r.out)].push_back(f.out);
            return f;
        }
        n.empty[size_t(at)].push_back(f.out);
        for (int i = min; i < max; ++i) {
            Frag r = make();
            n.empty[size_t(at)].push_back(r.in);
            n.empty[size_t(r.out)].push_back(f.out);
            at = r.out;
        }
        return f;
    }

    struct Model {
        Nfa n;
        Frag f;
    };

    const Model& model() {
        static const Model m = [] {
            Model m;
            Nfa& n = m.n;
            Frag as = repeat(n, [&] { return repeat(n, [&] { return sym(n, 'a'); }, 1, 0); }, 1, 100);
            Frag b = repeat(n, [&] { return sym(n, 'b'); }, 0, 1);
            Frag cd = repeat(n, [&] { return alt(n, repeat(n, [&] { return repeat(n, [&] { return sym(n, 'c'); }, 2, 3); }, 2, 5), sym(n, 'd')); }, 0, 0);
            Frag es = repeat(n, [&] { return repeat(n, [&] { return repeat(n, [&] { return sym(n, 'e'); }, 1, 2); }, 2, 4); }, 0, 3);
            m.f = seq(n, seq(n, seq(n, as, b), cd), es);
            return m;
        }();
        return m;
    }

    void close(const Nfa& n, std::vector<char>& on, std::vector<int>& list) {
        for (size_t i = 0; i < list.size(); ++i) {
            for (int t : n.empty[size_t(list[i])]) {
                if (!on[size_t(t)]) {
                    on[size_t(t)] = 1;
                    list.push_back(t);
                }
            }
        }
    }

    bool accepts(const std::string& names) {
        const Model& m = model();
        std::vector<char> on(m.n.empty.size(), 0);
        std::vector<int> list{m.f.in};
        on[size_t(m.f.in)] = 1;
        close(m.n, on, list);
        for (char c : names) {
            std::vector<char> next(on.size(), 0);
            std::vector<int> moved;
            for (int s : list) {
                auto [x, t] = m.n.step[size_t(s)];
                if (x == c && !next[size_t(t)]) {
                    next[size_t(t)] = 1;
                    moved.push_back(t);
                }
            }
            if (moved.empty()) return false;
            close(m.n, next, moved);
            on.swap(next);
            list.swap(moved);
        }
        return on[size_t(m.f.out)] != 0;
    }

    // The children's names of a root r of empty children a-e alone (no
    // text but white space, no attributes), or nothing
    optional<std::string> names_of(const xml& root) {
        if (root.local_name() != string("r") || !root.namespace_uri().empty() || !root.attributes().empty()) return nullopt;
        std::string names;
        for (const xml& k : root.children()) {
            if (k.is_text()) {
                for (char c : k.text().as_string_view()) {
                    if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return nullopt;
                }
                continue;
            }
            if (!k.is_element()) return nullopt;
            string local = k.local_name();
            if (local.size() != 1 || local.as_string_view()[0] < 'a' || local.as_string_view()[0] > 'e' || !k.namespace_uri().empty() || !k.attributes().empty() || !k.children().empty()) return nullopt;
            names += local.as_string_view()[0];
        }
        return names;
    }

    // The document's bytes in pieces of the sizes the input gives
    struct Pieces {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string_view data;
        std::string_view sizes;
        size_t at = 0;
        size_t turn = 0;

        expected<size_t, io::error> read(span<std::byte> out) {
            size_t want = sizes.empty() ? 7 : size_t(uint8_t(sizes[turn % sizes.size()])) + 1;
            size_t n = std::min({want, out.size(), data.size() - at});
            std::memcpy(out.data(), data.data() + at, n);
            at += n;
            ++turn;
            return n;
        }
    };

    bool same(const vector<schema_violation>& a, const vector<schema_violation>& b, bool places) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i].message != b[i].message || a[i].path != b[i].path) return false;
            if (places && (a[i].line != b[i].line || a[i].column != b[i].column)) return false;
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    size_t k = data[0] % (sizeof(Schemas) / sizeof(Schemas[0]));
    size_t split = std::min<size_t>(data[1] % 8, size - 2);
    const sgcl_fuzz::exact sizes(data + 2, split);
    const sgcl_fuzz::exact doc(data + 2 + split, size - 2 - split);
    // compiled for each input: a schema is a handle, kept on the stack
    xml_schema s = xml_schema::parse(string(Schemas[k])).value();
    string text(std::string(doc.view()));
    validate_options o;
    o.max_violations = 1000;
    auto by_text = s.validate(text, o);
    sgcl::tracked_ptr<Pieces> p = make_tracked<Pieces>(Pieces{doc.view(), sizes.view()});
    auto by_stream = s.validate(io::reader(p), o);
    if (by_text.has_value() != by_stream.has_value()) {
        __builtin_trap();
    }
    if (!by_text && !same(by_text.error(), by_stream.error(), true)) {
        __builtin_trap();
    }
    // a tree that keeps every text has the text's verdict; one read with the
    // default options too, unless it left out white space beside an
    // instruction (an empty content's element then holds none)
    xml::options keep;
    keep.keep_whitespace = true;
    bool instruction = doc.view().find("<?", 1) != std::string_view::npos;
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && instruction) break;
        auto tree = pass == 0 ? xml::parse(text, keep) : xml::parse(text);
        if (!tree) continue;
        auto by_tree = s.validate(*tree, o);
        if (by_tree.has_value() != by_text.has_value()) {
            __builtin_trap();
        }
        if (k == Ranges && pass == 0) {
            // the automaton's states times the children: up to 4000 of them
            auto names = names_of(*tree);
            if (names && names->size() <= 4000 && accepts(*names) != by_text.has_value()) {
                __builtin_trap();
            }
        }
        if (!by_tree && !same(by_tree.error(), by_text.error(), false)) {
            __builtin_trap();
        }
    }
    return 0;
}
