#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
"""python3's html.parser as an oracle of tests/txt/html.cpp: the tokens it
reads from the texts html_document writes. Each line of the file named by
the first argument is a text in hex; each line printed is the tokens read
from it, in hex, in the test's canonical form, one token a line:

    S<name>[ <attribute>=<hex of the value>]...   a start tag (a self-closing one too)
    E<name>                                       an end tag
    T<hex of the text>                            text, adjacent pieces joined
    C<hex of the data>                            a comment
    D<hex of the declaration>                     <!...> (the DOCTYPE)
    P<hex of the data>                            a processing instruction

names as html.parser gives them (lowercased), the character references of
text and attribute values decoded (convert_charrefs). A text html.parser
refuses is answered "error"."""
import html.parser
import sys


class Tokens(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.out = []
        self.text = ""

    def flush(self):
        if self.text:
            self.out.append("T" + self.text.encode("utf-8", "surrogatepass").hex())
            self.text = ""

    def handle_starttag(self, tag, attrs):
        self.flush()
        self.out.append("S" + tag + "".join(" %s=%s" % (k, (v or "").encode("utf-8", "surrogatepass").hex()) for k, v in attrs))

    def handle_startendtag(self, tag, attrs):
        self.handle_starttag(tag, attrs)

    def handle_endtag(self, tag):
        self.flush()
        self.out.append("E" + tag)

    def handle_data(self, data):
        self.text += data

    def handle_comment(self, data):
        self.flush()
        self.out.append("C" + data.encode("utf-8", "surrogatepass").hex())

    def handle_decl(self, decl):
        self.flush()
        self.out.append("D" + decl.encode("utf-8", "surrogatepass").hex())

    def unknown_decl(self, data):
        self.handle_decl(data)

    def handle_pi(self, data):
        self.flush()
        self.out.append("P" + data.encode("utf-8", "surrogatepass").hex())


def main(path):
    for q in open(path, encoding="ascii"):
        try:
            p = Tokens()
            p.feed(bytes.fromhex(q.strip()).decode("utf-8"))
            p.close()
            p.flush()
            print("\n".join(p.out).encode("utf-8").hex())
        except Exception:
            print("error")


main(sys.argv[1])
