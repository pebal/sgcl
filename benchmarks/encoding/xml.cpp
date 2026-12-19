//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML of the encoding module against Go's encoding/xml (benchmarks/go/xml,
// the same document, the same work).
//   xml sgcl [op=tokens] [books=5000] [count]
//
//   tokens   every token of the document in memory, xml::reader::next
//            (Go: Decoder.Token over a bytes.Reader)
//   stream   the same through a stream handing out 4 KB a read
//            (Go: Decoder.Token over a reader of 4 KB reads)
//   tree     xml::parse, the whole tree (Go has no tree: Unmarshal into a
//            node struct of any elements, attributes and chardata)
//   write    to_string of the tree (Go: Marshal of the same nodes)
//   tokenwrite xml::writer of the catalog's elements, attributes and texts,
//            token by token, without the declaration and the white space
//            between the elements; the values made once (Go:
//            Encoder.EncodeToken of the same tokens); books 1 is one book,
//            where making the writer shows. Its MB/s are of the text
//            written
//   typed    xml::parse<catalog>, the books into a program's structures
//            through describe (Go: Unmarshal into tagged structs)
//   typedwrite xml::stringify of the catalog parse<catalog> read once (Go:
//            Marshal of the tagged structs Unmarshal read once)
//   deepread xml::parse<chain> of a chain of `books` records, each inside
//            the one before (books 500: 500 levels, past the 32 the typed
//            walks take by calls; Go: Unmarshal into a struct holding a
//            pointer to its own type). Its bytes are the chain's
//   deepwrite xml::stringify of the same chain (Go: Marshal of it)
//   deepptrs xml::parse of the same text into records nesting through a
//            vector of pointers, one a level (read by frames past the 32;
//            Go: a slice of pointers to its own type)
//   deepvalues the same into records nesting through a vector of records by
//            value (read by calls inside the vector's reading; Go: a slice of
//            its own type)
//   deepvalueswrite xml::stringify of those records by value (each element
//            found again by its index after the program's code; Go: Marshal
//            of the slice)
//   viewwrite xml::stringify of a shelf of `books` entries made once from
//            the catalog (an id and a list of four words: the title, the
//            author's names, the description) through a view whose list is
//            a getter returning it by reference, as a type with private
//            members gives it: a value inside an element of a vector, of
//            strings, which the writer reads whole before the program's code
//            runs again (Go: Marshal of the same entries, the list a slice
//            field). Its bytes are the catalog's
//   viewrecswrite the same with a list of two records (the author's names,
//            and the same reversed, attributes of an element each): a value
//            the writer copies before it writes it, as the program's code
//            below it may move the entry (Go: the same, a slice of structs)
//   xpath    "//b:book[b:price > 50]/@id" compiled once, its nodes over the
//            tree parsed once (Go has no XPath: libxml2's xmlXPathEval of
//            the same expression over its tree, a scratch C program)
//   xpathid  "string(//b:book[@id='b4999']/dc:title)": a search by an
//            attribute to the last book (libxml2 the same)
//   c14n     canonical() of the tree, Canonical XML 1.1 (libxml2's
//            xmlC14NDocDumpMemory of its tree, mode 1.1)
//   exc_c14n the same, Exclusive XML Canonicalization (libxml2 the same)
//   cdatawrite xml::writer of `books` elements of a CDATA section each, five
//            lines of 40 bytes with LF line ends and no CR (no Go side yet:
//            Go's encoding/xml writes a `,cdata` field as CDATA sections
//            through Marshal, a case still owed). Its MB/s are of the text
//            written
//   cdatacrwrite the same with CR LF line ends, each CR written between two
//            sections as &#xD; (package 1599; no Go side, as above)
//   commentwrite xml::writer of `books` comments of the same text (no
//            Go side: Encoder.EncodeToken of a Comment checks nothing a
//            reader changes; the case measures the writer's checks)
//
// The document: a catalog of `books` elements, each with attributes, a
// namespace prefix, text with references and a nested element; the same
// bytes on both sides. A run takes about two seconds by default. Prints
// nanoseconds per document and megabytes of it per second; SGCL_BENCH_GC=1
// adds the collector's line over the timed loop (benchmarks/gc_line.h).
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/encoding/xpath.h>
#include <sgcl/io/stream.h>

#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    std::string document(int books) {
        std::string d = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<catalog xmlns=\"urn:books\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\">\n";
        for (int i = 0; i < books; ++i) {
            auto n = std::to_string(i);
            d += "  <book id=\"b" + n + "\" lang=\"pl\" available=\"true\">\n";
            d += "    <dc:title>Title number " + n + " &amp; more</dc:title>\n";
            d += "    <author first=\"Jan\" last=\"Kowalski\"/>\n";
            d += "    <price currency=\"PLN\">" + std::to_string(10 + i % 90) + ".99</price>\n";
            d += "    <description>A book about &lt;things&gt;, number " + n + ", zażółć gęślą jaźń.</description>\n";
            d += "  </book>\n";
        }
        return d + "</catalog>\n";
    }

    // A stream handing out at most `piece` bytes a read
    class pieces final : public sgcl::io::mixin::reader<pieces> {
    public:
        using families = sgcl::families<sgcl::io::family::reader>;

        pieces(const std::string& s, size_t piece) : _s(s), _piece(piece) {}

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::slice<sgcl::byte> out) {
            size_t k = std::min({out.size(), _piece, _s.size() - _at});
            std::memcpy(out.data(), _s.data() + _at, k);
            _at += k;
            return k;
        }

        sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>> async_read(sgcl::slice<sgcl::byte> out) {
            co_return read(out);
        }

    private:
        const std::string& _s;
        size_t _piece;
        size_t _at = 0;
    };

    struct author {
        sgcl::string first, last;
        void describe(sgcl::field_list& f) {
            f.add("first", first).attribute();
            f.add("last", last).attribute();
        }
    };

    struct price {
        sgcl::string currency;
        double amount = 0;
        void describe(sgcl::field_list& f) {
            f.add("currency", currency).attribute();
            f.add("amount", amount).text();
        }
    };

    struct book {
        sgcl::string id, lang, title, description;
        bool available = false;
        author by;
        price cost;
        void describe(sgcl::field_list& f) {
            f.add("id", id).attribute();
            f.add("lang", lang).attribute();
            f.add("available", available).attribute();
            f.add("dc:title", title);
            f.add("author", by);
            f.add("price", cost);
            f.add("description", description);
        }
    };

    struct catalog {
        sgcl::vector<book> books;
        void describe(sgcl::field_list& f) {
            f.add("book", books);
        }
    };

    // viewwrite: an entry whose list a view's getter gives by reference
    struct entry {
        sgcl::string id;
        sgcl::vector<sgcl::string> words;
    };

    struct shelf {
        sgcl::vector<entry> entries;
    };

    // viewrecswrite: an entry whose list of records a view's getter gives by
    // reference
    struct rentry {
        sgcl::string id;
        sgcl::vector<author> names;
    };

    struct rshelf {
        sgcl::vector<rentry> entries;
    };

    // deepread, deepwrite: records one inside the other
    struct chain {
        int value = 0;
        sgcl::tracked_ptr<chain> next;
        void describe(sgcl::field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    // deepptrs, deepvalues: records nesting through a vector, of pointers and
    // of records by value
    struct nest {
        int value = 0;
        sgcl::vector<sgcl::tracked_ptr<nest>> next;
        void describe(sgcl::field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    struct nest_value {
        int value = 0;
        sgcl::vector<nest_value> next;
        void describe(sgcl::field_list& f) {
            f.add("value", value);
            f.add("next", next);
        }
    };

    std::string chain_document(int n) {
        std::string d = "<chain><value>1</value>";
        for (int i = 1; i < n; ++i) {
            d += "<next><value>1</value>";
        }
        for (int i = 1; i < n; ++i) {
            d += "</next>";
        }
        return d + "</chain>";
    }

    bool deep_op(const char* op) {
        return !std::strcmp(op, "deepread") || !std::strcmp(op, "deepwrite") || !std::strcmp(op, "deepptrs") || !std::strcmp(op, "deepvalues")
               || !std::strcmp(op, "deepvalueswrite");
    }

    volatile size_t sink = 0;

    template<class F>
    double timed(long count, F&& f) {
        for (long i = 0; i < std::min(count, 3L); ++i) {
            f();
        }
        bench::GcLine gc;   // SGCL_BENCH_GC=1: the collector's line over the timed loop
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            f();
        }
        const double ns = bench::seconds_since(t0) / double(count) * 1e9;
        gc.print("timed", double(count));
        return ns;
    }

    // tokenwrite: the values of a book, made once
    struct book_values {
        sgcl::string id, title, price, description;
    };

    sgcl::vector<book_values> values_of(int books) {
        sgcl::vector<book_values> vs;
        for (int i = 0; i < books; ++i) {
            auto n = std::to_string(i);
            vs.push_back(book_values{sgcl::string("b" + n), sgcl::string("Title number " + n + " & more"),
                                     sgcl::string(std::to_string(10 + i % 90) + ".99"),
                                     sgcl::string("A book about <things>, number " + n + ", zażółć gęślą jaźń.")});
        }
        return vs;
    }

    // Five lines of 40 bytes, `eol` after each
    std::string section_text(const char* eol) {
        std::string t;
        for (int i = 0; i < 5; ++i) {
            std::string line = "line " + std::to_string(i) + " of a section, < & ]] and more";
            line.resize(40, '.');
            t += line + eol;
        }
        return t;
    }

    // `n` elements of a CDATA section each, or `n` comments: the size of
    // the text written
    size_t write_sections(const char* op, int n, const std::string& text) {
        using namespace sgcl;
        using encoding::xml;
        io::buffer out;
        xml::writer w{io::writer(out)};
        w.start("doc");
        const bool comment = !std::strcmp(op, "commentwrite");
        for (int i = 0; i < n; ++i) {
            if (comment) {
                w.comment(text);
            } else {
                w.start("s").cdata(text).end();
            }
        }
        w.end();
        (void)w.flush();
        return out.size();
    }

    bool section_op(const char* op) {
        return !std::strcmp(op, "cdatawrite") || !std::strcmp(op, "cdatacrwrite") || !std::strcmp(op, "commentwrite");
    }

    // The names and the fixed values of the catalog, made once
    sgcl::vector<sgcl::string> names_of() {
        sgcl::vector<sgcl::string> v;
        for (const char* n : {"catalog", "xmlns", "urn:books", "xmlns:dc", "http://purl.org/dc/elements/1.1/", "book", "id", "lang", "pl", "available",
                              "true", "dc:title", "author", "first", "Jan", "last", "Kowalski", "price", "currency", "PLN", "description"}) {
            v.push_back(sgcl::string(n));
        }
        return v;
    }

    // The catalog written token by token: the size of its text
    size_t write_tokens(const sgcl::vector<sgcl::string>& s, const sgcl::vector<book_values>& vs) {
        using namespace sgcl;
        using encoding::xml;
        io::buffer out;
        xml::writer w{io::writer(out)};
        w.start(s[0]).attribute(s[1], s[2]).attribute(s[3], s[4]);
        for (const book_values& b : vs) {
            w.start(s[5]).attribute(s[6], b.id).attribute(s[7], s[8]).attribute(s[9], s[10]);
            w.start(s[11]).text(b.title).end();
            w.start(s[12]).attribute(s[13], s[14]).attribute(s[15], s[16]).end();
            w.start(s[17]).attribute(s[18], s[19]).text(b.price).end();
            w.start(s[20]).text(b.description).end();
            w.end();
        }
        w.end();
        (void)w.flush();
        return out.size();
    }

    double run_sgcl(const char* op, const std::string& doc, int books, long count) {
        using namespace sgcl;
        using encoding::xml;
        string text(doc);
        if (section_op(op)) {
            const std::string t = section_text(!std::strcmp(op, "cdatacrwrite") ? "\r\n" : "\n");
            return timed(count, [&] { sink += write_sections(op, books, t); });
        }
        if (!std::strcmp(op, "tokenwrite")) {
            auto names = names_of();
            auto vs = values_of(books);
            return timed(count, [&] { sink += write_tokens(names, vs); });
        }
        if (!std::strcmp(op, "tokens")) {
            return timed(count, [&] {
                xml::reader r(text);
                size_t n = 0;
                while (r.next()) {
                    ++n;
                }
                sink += n;
            });
        }
        if (!std::strcmp(op, "stream")) {
            return timed(count, [&] {
                xml::reader r(io::reader(make_tracked<pieces>(doc, 4096)));
                size_t n = 0;
                while (r.next()) {
                    ++n;
                }
                sink += n;
            });
        }
        if (!std::strcmp(op, "typed")) {
            return timed(count, [&] { sink += xml::parse<catalog>(text)->books.size(); });
        }
        if (!std::strcmp(op, "typedwrite")) {
            const catalog c = xml::parse<catalog>(text).value();
            return timed(count, [&] { sink += xml::stringify("catalog", c)->size(); });
        }
        if (!std::strcmp(op, "viewwrite")) {
            const catalog c = xml::parse<catalog>(text).value();
            shelf s;
            for (const book& b : c.books) {
                entry e;
                e.id = b.id;
                e.words.push_back(b.title);
                e.words.push_back(b.by.first);
                e.words.push_back(b.by.last);
                e.words.push_back(b.description);
                s.entries.push_back(e);
            }
            const mapper_view<entry> ev({
                {"id", &entry::id},
                {"word", [](const entry& e) -> const vector<string>& { return e.words; }},
            });
            const mapper_view<shelf> sv({{"entry", &shelf::entries, ev}});
            return timed(count, [&] { sink += xml::stringify("shelf", s, sv)->size(); });
        }
        if (!std::strcmp(op, "viewrecswrite")) {
            const catalog c = xml::parse<catalog>(text).value();
            rshelf s;
            for (const book& b : c.books) {
                rentry e;
                e.id = b.id;
                e.names.push_back(b.by);
                e.names.push_back(author{b.by.last, b.by.first});
                s.entries.push_back(e);
            }
            const mapper_view<rentry> ev({
                {"id", &rentry::id},
                {"author", [](const rentry& e) -> const vector<author>& { return e.names; }},
            });
            const mapper_view<rshelf> sv({{"entry", &rshelf::entries, ev}});
            return timed(count, [&] { sink += xml::stringify("shelf", s, sv)->size(); });
        }
        if (!std::strcmp(op, "deepread")) {
            return timed(count, [&] { sink += xml::parse<chain>(text)->value; });
        }
        if (!std::strcmp(op, "deepptrs")) {
            return timed(count, [&] { sink += xml::parse<nest>(text)->next.size(); });
        }
        if (!std::strcmp(op, "deepvalues")) {
            return timed(count, [&] { sink += xml::parse<nest_value>(text)->next.size(); });
        }
        if (!std::strcmp(op, "deepvalueswrite")) {
            const nest_value c = xml::parse<nest_value>(text).value();
            return timed(count, [&] { sink += xml::stringify("chain", c)->size(); });
        }
        if (!std::strcmp(op, "deepwrite")) {
            const chain c = xml::parse<chain>(text).value();
            return timed(count, [&] { sink += xml::stringify("chain", c)->size(); });
        }
        if (!std::strcmp(op, "tree")) {
            return timed(count, [&] { sink += xml::parse(text)->children().size(); });
        }
        if (!std::strcmp(op, "c14n") || !std::strcmp(op, "exc_c14n")) {
            xml::options keep;
            keep.keep_whitespace = true;
            auto tree = xml::parse(text, keep).value();
            xml::canonical_options o;
            o.method = !std::strcmp(op, "c14n") ? xml::canonical_method::c14n_1_1 : xml::canonical_method::exclusive;
            return timed(count, [&] { sink += tree.canonical(o).size(); });
        }
        if (!std::strcmp(op, "xpath") || !std::strcmp(op, "xpathid")) {
            auto tree = xml::parse(text).value();
            map<string, string> ns;
            ns.insert_or_assign(string("b"), string("urn:books"));
            ns.insert_or_assign(string("dc"), string("http://purl.org/dc/elements/1.1/"));
            if (!std::strcmp(op, "xpath")) {
                auto x = encoding::xpath::parse(string("//b:book[b:price > 50]/@id"), ns).value();
                return timed(count, [&] { sink += x.nodes(tree).size(); });
            }
            auto x = encoding::xpath::parse(string("string(//b:book[@id='b4999']/dc:title)"), ns).value();
            return timed(count, [&] { sink += x.string_of(tree).size(); });
        }
        auto tree = xml::parse(text).value();
        return timed(count, [&] { sink += tree.to_string().size(); });
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    if (!bench::has_variant(variant, {"sgcl"})) {
        std::fprintf(stderr, "usage: xml sgcl [tokens|stream|tree|write|tokenwrite|typed|typedwrite|deepread|deepwrite|deepptrs|deepvalues|deepvalueswrite|viewwrite|viewrecswrite|xpath|xpathid|c14n|exc_c14n|cdatawrite|cdatacrwrite|commentwrite] [books] [count]\n");
        return 2;
    }
    const char* op = argc > 2 ? argv[2] : "tokens";
    if (!bench::has_variant(op, {"tokens", "stream", "tree", "write", "typed", "typedwrite", "deepread", "deepwrite", "deepptrs", "deepvalues", "deepvalueswrite", "xpath", "xpathid", "c14n", "exc_c14n",
                                 "tokenwrite", "viewwrite", "viewrecswrite", "cdatawrite", "cdatacrwrite", "commentwrite"})) {
        std::fprintf(stderr, "xml: no op called %s\n", op);
        return 2;
    }
    int books = argc > 3 ? std::atoi(argv[3]) : 5000;
    auto doc = deep_op(op) ? chain_document(books) : document(books);
    long count = argc > 4 ? std::atol(argv[4]) : long(2'000'000'000 / 5 / (doc.size() ? doc.size() : 1)) + 1;
    double ns = run_sgcl(op, doc, books, count);
    // tokenwrite: the text written, not the document read
    size_t bytes = !std::strcmp(op, "tokenwrite") ? write_tokens(names_of(), values_of(books))
                   : section_op(op)               ? write_sections(op, books, section_text(!std::strcmp(op, "cdatacrwrite") ? "\r\n" : "\n"))
                                                  : doc.size();
    std::printf("%s op=%s books=%d bytes=%zu count=%ld ns/op=%.0f MB/s=%.0f\n", variant, op, books, bytes, count, ns, double(bytes) / ns * 1e3);
    return 0;
}
