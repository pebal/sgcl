// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle for XPath 1.0 of sgcl/encoding (xpath.h): libxml2's
// xmlXPathEval, the system's library, asked the same questions, the answers
// written as a C++ header the tests include:
//
//     clang tools/xpath_oracle.c -I$(xcrun --show-sdk-path)/usr/include/libxml2 -lxml2 -o /tmp/xpath_oracle
//     /tmp/xpath_oracle > tests/encoding/xpath_tests.h
//
// Asked: named expressions over named documents (every axis, every node
// test, predicates by position and by value, the operators and their
// conversions, the 27 functions, namespaces through bound prefixes, the
// refusals: syntax, an unknown function, a prefix not bound, a node-set
// function of a string), then four thousand expressions generated from
// pieces of the grammar (splitmix64, the same at every run) over the same
// documents. An answer is the type and the value: a node-set as each
// node's kind, name and string-value in document order; a number as the
// bits of the double; a string; a boolean; or "!" for an error.
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xpath.h>
#include <libxml/xpathInternals.h>

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t state = 1999;

static uint64_t next(void) {
    state += 0x9E3779B97F4A7C15ull;
    uint64_t z = state;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static int pick(int n) {
    return (int)(next() % (uint64_t)n);
}

// A C++ literal of the bytes
static void quote(FILE* f, const char* s, size_t n) {
    fputc('"', f);
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\') {
            fprintf(f, "\\%c", c);
        } else if (c >= 0x20 && c < 0x7f && c != '?') {
            fputc(c, f);
        } else {
            fprintf(f, "\\x%02x\"\"", c);
        }
    }
    fputc('"', f);
}

typedef struct {
    char* p;
    size_t n, cap;
} buf;

static void put(buf* b, const char* s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        b->cap = (b->n + n + 1) * 2;
        b->p = realloc(b->p, b->cap);
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void puts_(buf* b, const char* s) {
    put(b, s, strlen(s));
}

static const char* kind_of(xmlNodePtr n) {
    switch (n->type) {
        case XML_DOCUMENT_NODE: return "root";
        case XML_ELEMENT_NODE: return "element";
        case XML_TEXT_NODE:
        case XML_CDATA_SECTION_NODE: return "text";
        case XML_COMMENT_NODE: return "comment";
        case XML_PI_NODE: return "instruction";
        case XML_ATTRIBUTE_NODE: return "attribute";
        case XML_NAMESPACE_DECL: return "namespace";
        default: return "?";
    }
}

// The answer: n<kind>\x1f<name>\x1f<value>\x1e... | d<bits> | s<text> | b0/b1 | !
static void answer(xmlDocPtr doc, const char* expr, buf* out) {
    xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
    xmlXPathRegisterNs(ctx, BAD_CAST "a", BAD_CAST "urn:a");
    xmlXPathRegisterNs(ctx, BAD_CAST "b", BAD_CAST "urn:b");
    xmlXPathObjectPtr r = xmlXPathEvalExpression(BAD_CAST expr, ctx);
    if (!r) {
        puts_(out, "!");
        xmlXPathFreeContext(ctx);
        return;
    }
    char tmp[64];
    switch (r->type) {
        case XPATH_NODESET: {
            puts_(out, "n");
            xmlNodeSetPtr ns = r->nodesetval;
            for (int i = 0; ns && i < ns->nodeNr; ++i) {
                xmlNodePtr n = ns->nodeTab[i];
                puts_(out, kind_of(n));
                puts_(out, "\x1f");
                if (n->type == XML_NAMESPACE_DECL) {
                    xmlNsPtr x = (xmlNsPtr)n;
                    if (x->prefix) {
                        puts_(out, (const char*)x->prefix);
                    }
                    puts_(out, "\x1f");
                    puts_(out, (const char*)x->href);
                } else {
                    if (n->type == XML_ELEMENT_NODE || n->type == XML_ATTRIBUTE_NODE) {
                        if (n->ns && n->ns->prefix) {
                            puts_(out, (const char*)n->ns->prefix);
                            puts_(out, ":");
                        }
                        puts_(out, (const char*)n->name);
                    } else if (n->type == XML_PI_NODE) {
                        puts_(out, (const char*)n->name);
                    }
                    puts_(out, "\x1f");
                    xmlChar* v = xmlXPathCastNodeToString(n);
                    puts_(out, (const char*)v);
                    xmlFree(v);
                }
                puts_(out, "\x1e");
            }
            break;
        }
        case XPATH_BOOLEAN:
            puts_(out, r->boolval ? "b1" : "b0");
            break;
        case XPATH_NUMBER: {
            uint64_t bits;
            double d = r->floatval;
            if (isnan(d)) {
                d = NAN;   // one NaN
            }
            memcpy(&bits, &d, 8);
            snprintf(tmp, sizeof tmp, "d%016llx", (unsigned long long)bits);
            puts_(out, tmp);
            break;
        }
        case XPATH_STRING:
            puts_(out, "s");
            puts_(out, (const char*)r->stringval);
            break;
        default:
            puts_(out, "!");
    }
    xmlXPathFreeObject(r);
    xmlXPathFreeContext(ctx);
}

static const char* docs[] = {
    "<catalog xmlns:a=\"urn:a\" xml:lang=\"en-GB\"><book id=\"b1\" xml:id=\"x1\"><title>Moby Dick</title><price>8.99</price>"
    "<a:note a:k=\"v\">first</a:note></book><!--a comment--><book id=\"b2\"><title lang=\"pl\">Pan Tadeusz</title>"
    "<price>12.50</price><?pi data here?></book><book id=\"b3\" xml:id=\"x3\"><title>Ulysses</title><price>-3</price></book>"
    "<empty/><text>  some   spaced\n text </text></catalog>",
    "<r xmlns=\"urn:b\" xmlns:a=\"urn:a\"><a:x n=\"1\"><y>1</y><y>2</y><a:y>3</a:y></a:x><x n=\"2\"><y>4</y>"
    "<z xmlns=\"\"><y>5</y></z></x><x n=\"three\"/></r>",
    "<n><v>1</v><v>2</v><v>3</v><v>4.5</v><v>x</v><v></v><s>abc</s><s>ABC</s><w>\xc5\xbc\xc3\xb3\xc5\x82w</w>"
    "<d><d><d>deep</d></d></d></n>",
};

static const char* named[] = {
    "/", "/catalog", "/catalog/book", "//book", "//title", "//title/text()", "//book[1]", "//book[last()]",
    "//book[position() = 2]", "//book[@id='b2']/title", "//book[price > 10]", "//book[price < 0]/title",
    "count(//book)", "sum(//price)", "//@id", "//@*", "/catalog/*", "//node()", "//comment()", "//processing-instruction()",
    "//processing-instruction('pi')", "//processing-instruction('no')", "//text()", "string(//book[2]/title)",
    "name(/*)", "local-name(//a:note)", "namespace-uri(//a:note)", "//a:note", "//a:*", "//@a:k", "//a:note/@*",
    "//book/ancestor::*", "//title/ancestor-or-self::node()", "//price/parent::book/@id", "//title/..",
    "//book[2]/following-sibling::*", "//book[2]/preceding-sibling::*", "//book[2]/following::*", "//book[2]/preceding::*",
    "//title/following::price", "//price/preceding::title", "//book/descendant::*", "//book/descendant-or-self::*",
    "//book/self::book", "//book/self::title", "//book[1]/attribute::id", "//book[1]/namespace::*",
    "/catalog/namespace::*", "//book/child::title", "id('x1')/title", "id('x1 x3')", "id(//book/@xml:id)",
    "lang('en')", "//book[lang('en')]", "//title[lang('pl')]", "//text[normalize-space() = 'some spaced text']",
    "normalize-space(//text)", "string-length(//book[1]/title)", "substring('12345', 2, 3)", "substring('12345', 1.5, 2.6)",
    "substring('12345', 0, 3)", "substring('12345', 0 div 0, 3)", "substring('12345', 1, 0 div 0)",
    "substring('12345', -42, 1 div 0)", "substring('12345', -1 div 0, 1 div 0)", "substring-before('1999/04/01', '/')",
    "substring-after('1999/04/01', '/')", "translate('bar', 'abc', 'ABC')", "translate('--aaa--', 'abc-', 'ABC')",
    "concat('a', 'b', 1, true())", "starts-with('abc', 'ab')", "contains('abc', 'd')", "boolean(//empty)", "not(//nothing)",
    "true()", "false()", "number('  12.5 ')", "number('1e3')", "number('-.5')", "number('+1')", "floor(-1.5)",
    "ceiling(-1.5)", "round(2.5)", "round(-2.5)", "round(-0.4)", "1 div 0", "-1 div 0", "0 div 0", "5 mod 2", "-5 mod 2",
    "5 mod -2", "1.5 * 2", "2 - - 2", "1 = 1.0", "'1' = 1", "true() = 'x'", "//price = 8.99", "//price != 8.99",
    "//price > 12", "//book/@id = 'b3'", "//book/@id != //book/@id", "//title = //nothing", "//nothing = false()",
    "//book = true()", "1 < 2 < 3", "3 > 2 > 1", "(//book)[2]/@id", "(//book/title)[last()]", "//book/title[1]",
    "(//title | //price)[3]", "//title | //price", "//book[title='Ulysses' or price < 9]/@id",
    "//book[title='Ulysses' and price < 9]", "//*[local-name()='note']", "//*[name()='a:note']", "count(//*)",
    "count(//node())", "count(/descendant::node())", "count(//@*)", "string(1 div 3)", "string(1e21)", "string(-0)",
    "string(0.1)", "string(100)", "string(1234567.5)", "string(0.000001)", "string(true())", "number(true())",
    "//book[not(@xml:id)]", "//*[count(*) = 3]", "//*[string-length(text()) > 6]", "sum(//v)", "count(//v[. > 2])",
    "//v[. = 'x']", "//v[number(.) = number(.)]", "//s[. = 'abc']", "//s[. < 'b']", "string-length(//w)",
    "substring(//w, 2, 2)", "translate(//w, '\xc5\xbc', 'z')", "//d/d", "//d[d]", "//d[not(d)]", "count(//d/ancestor::*)",
    "/n/v[3]/preceding-sibling::v[1]", "/n/v[3]/preceding::v[1]", "/n/v[2]/following::*[1]", "/n/v[last() - 1]",
    "/n/v[position() mod 2 = 0]", "/n/*[self::v or self::s][4]", "//x/@n", "//a:x/y", "//b:x", "//b:x/b:y", "//b:y",
    "//a:y", "//b:z/y", "//y[not(ancestor::b:z)]", "count(//b:*)", "/b:r/namespace::*", "//b:z/namespace::*",
    "name(//a:x/namespace::*[1])", "//b:x[@n > 1]", "//b:x[@n = 'three']", "//b:x[number(@n) != number(@n)]",
    // refusals
    "", "/catalog/", "//", "book[", "book[1", "count('a')", "sum(1)", "foo()", "//c:x", "$var", "1 +", "@", "a::b",
    "child::", "//book[@]", "'unterminated", "(1", "1 2", "//book/(title)", "processing-instruction(1)", "node(1)",
    "!x", "local-name('a')", "concat('a')", "substring('a')", "translate('a', 'b')", "position(1)",
};

static const char* steps[] = {
    "*", "node()", "text()", "comment()", "book", "title", "price", "v", "d", "y", "a:*", "b:x", "b:y", "@*", "@id", "@n",
    "..", ".", "ancestor::*", "following-sibling::*", "preceding-sibling::*", "following::*", "preceding::node()",
    "descendant::*", "ancestor-or-self::*", "self::*", "parent::*", "child::node()", "descendant-or-self::node()",
};
static const char* preds[] = {
    "[1]", "[2]", "[last()]", "[position() < 3]", "[@id]", "[text()]", "[. = 'x']", "[not(*)]", "[count(*) > 1]",
    "[@n = 2]", "[. > 2]", "[name() = 'title']", "[starts-with(., 'M')]", "[1][1]", "[last() - 1]", "[string-length() > 3]",
};
static const char* fns[] = {
    "count(%s)", "string(%s)", "number(%s)", "boolean(%s)", "sum(%s)", "name(%s)", "local-name(%s)", "normalize-space(%s)",
    "string-length(%s)", "%s = 1", "%s != 'x'", "%s < 3", "%s >= %s", "not(%s)", "%s | //title", "count(%s) * 2 + 1",
    "concat(%s, '-', %s)", "translate(%s, 'aeiou', 'AEIOU')", "substring(%s, 2)", "contains(%s, 'e')", "floor(%s)",
};

static void path(buf* b) {
    puts_(b, pick(3) ? "//" : "/");
    int n = 1 + pick(3);
    for (int i = 0; i < n; ++i) {
        if (i) {
            puts_(b, pick(4) ? "/" : "//");
        }
        puts_(b, steps[pick(sizeof steps / sizeof *steps)]);
        if (!pick(3)) {
            puts_(b, preds[pick(sizeof preds / sizeof *preds)]);
        }
    }
}

int main(void) {
    xmlDocPtr d[3];
    for (int k = 0; k < 3; ++k) {
        d[k] = xmlReadMemory(docs[k], (int)strlen(docs[k]), "doc.xml", NULL, 0);
        if (!d[k]) {
            fprintf(stderr, "document %d does not parse\n", k);
            return 1;
        }
    }
    xmlSetGenericErrorFunc(NULL, NULL);
    printf("//------------------------------------------------------------------------------\n");
    printf("// SGCL: a C++20 application platform\n");
    printf("// Copyright (c) 2022-2026 Sebastian Nibisz\n");
    printf("// SPDX-License-Identifier: Apache-2.0\n");
    printf("//------------------------------------------------------------------------------\n");
    printf("// Generated by tools/xpath_oracle.c (libxml2's XPath 1.0): do not edit.\n");
    printf("#pragma once\n#include <string_view>\nnamespace xpath_oracle {\n");
    printf("inline constexpr std::string_view documents[] = {\n");
    for (int k = 0; k < 3; ++k) {
        printf("    ");
        quote(stdout, docs[k], strlen(docs[k]));
        printf(",\n");
    }
    printf("};\n");
    printf("struct eval_case { int document; std::string_view expression; std::string_view answer; };\n");
    printf("inline constexpr eval_case cases[] = {\n");
    buf out = {0};
    for (size_t i = 0; i < sizeof named / sizeof *named; ++i) {
        for (int k = 0; k < 3; ++k) {
            out.n = 0;
            puts_(&out, "");
            answer(d[k], named[i], &out);
            printf("    {%d, ", k);
            quote(stdout, named[i], strlen(named[i]));
            printf(", ");
            quote(stdout, out.p, out.n);
            printf("},\n");
        }
    }
    buf e = {0};
    for (int i = 0; i < 4000; ++i) {
        e.n = 0;
        puts_(&e, "");
        buf p1 = {0}, p2 = {0};
        puts_(&p1, "");
        puts_(&p2, "");
        path(&p1);
        path(&p2);
        if (pick(2)) {
            put(&e, p1.p, p1.n);
        } else {
            const char* f = fns[pick(sizeof fns / sizeof *fns)];
            char tmp[2048];
            snprintf(tmp, sizeof tmp, f, p1.p, p2.p);
            puts_(&e, tmp);
        }
        free(p1.p);
        free(p2.p);
        int k = pick(3);
        out.n = 0;
        puts_(&out, "");
        answer(d[k], e.p, &out);
        printf("    {%d, ", k);
        quote(stdout, e.p, e.n);
        printf(", ");
        quote(stdout, out.p, out.n);
        printf("},\n");
    }
    printf("};\n}\n");
    return 0;
}
