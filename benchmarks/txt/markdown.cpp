//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Markdown to HTML over a document, whole:
//   markdown <html|commonmark|tree|links|prose|linkline|tables|pipes> [file.md]
//   html:       markdown_to_html with GitHub's extensions (the defaults)
//   commonmark: markdown_to_html of CommonMark alone
//   tree:       markdown_document::parse, the managed tree
//   links:      markdown_to_html of a text of paragraphs dense in extended
//               autolinks (www., http://, https://, e-mail, mailto:, xmpp:)
//   prose:      markdown_to_html of paragraphs of the same length with no
//               autolink, nor a "www.", a "://" or an '@' (the control)
//   linkline:   markdown_to_html of paragraphs whose lines hold many www.
//               and URL autolinks each, spaces alone between them
//   tables:     markdown_to_html of paragraphs, each with a table right
//               after its last line, and lines with pipes inside them
//   pipes:      the same with a blank line before each table, which every
//               reading ends the paragraph at (the control of tables: the
//               same blocks before and after a table may interrupt one)
// Prints megabytes of Markdown per second. Without a file the document is
// made here (headings, lists, code, tables, links, emphasis); the reference
// is md4c, a C program over the same file, in a scratch directory: it is not
// in the tree.
#include <benchmarks/common.h>
#include <sgcl/txt.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace {
    std::string made_document() {
        std::string d;
        for (int i = 0; i < 400; ++i) {
            std::string n = std::to_string(i);
            d += "## Section " + n + "\n\nSome *emphasis*, **strong** text, `code " + n + "` and a [link](/page/" + n +
                 " \"title\") with an ![image](/i/" + n + ".png). A line\nthat goes on, &amp; an entity.\n\n"
                 "- item one\n- item **two**\n  1. nested\n  2. list\n\n> A quote with _style_.\n\n"
                 "```cpp\nint main() { return " + n + "; }\n```\n\n| a | b |\n|:-|-:|\n| " + n + " | x |\n\n"
                 "Visit www.example.com or mail me@example.com ~~now~~.\n\n";
        }
        return d;
    }

    // paragraphs of 8 lines, each line of words and, in links, an extended
    // autolink of each form in turn, some with trailing punctuation
    std::string made_paragraphs(bool links) {
        static const char* const forms[] = {"www.example.com/a/b?q=1&r=2.", "https://example.org/x_(y)",
                                            "http://example.net/p;", "me@example.com,", "mailto:you@example.com",
                                            "xmpp:them@example.com/home", "(www.example.com/search?q=(a))",
                                            "https://example.com/&amp;"};
        std::string d;
        for (int i = 0; i < 3000; ++i) {
            for (int line = 0; line < 8; ++line) {
                d += "Some words of prose, then ";
                d += links ? forms[(i + line) % 8] : "a few more words of it.";
                d += " and the line ends\n";
            }
            d += "\n";
        }
        return d;
    }

    // paragraphs of 4 lines of 12 links each, spaces alone between them
    std::string made_link_lines() {
        static const char* const forms[] = {"www.example.com/a", "https://example.org/b", "(www.example.net/c)",
                                            "http://example.com/d."};
        std::string d;
        for (int i = 0; i < 2000; ++i) {
            for (int line = 0; line < 4; ++line) {
                for (int k = 0; k < 12; ++k) {
                    d += forms[(i + line + k) % 4];
                    d += ' ';
                }
                d += '\n';
            }
            d += '\n';
        }
        return d;
    }

    // paragraphs of 6 lines, two of them with pipes, then a table of 3
    // columns. pipes: one line of the paragraph a row of dashes and pipes
    // that matches no header, which leaves the paragraph without a table
    // (cmark-gfm alike), and a blank line before the table; tables: a
    // line of words in its place and the table right after the last line
    std::string made_tables(bool blank) {
        std::string d;
        for (int i = 0; i < 3000; ++i) {
            d += "Some words of prose, then a few more words of it\nx | y and a pipe in the line\n";
            d += blank ? "-|-|-|-\n" : "and some words\n";
            d += "and the paragraph goes on with words\na | b | c | d in a line\nthe last line of the paragraph\n";
            d += blank ? "\n" : "";
            d += "| a | b | c |\n|:-|:-:|-:|\n| 1 | 2 | 3 |\n| 4 | 5 | 6 |\n\n";
        }
        return d;
    }
}

int main(int argc, char** argv) {
    using namespace sgcl;
    const char* variant = argc > 1 ? argv[1] : "html";
    if (!bench::has_variant(variant, {"html", "commonmark", "tree", "links", "prose", "linkline", "tables", "pipes"})) {
        std::fprintf(stderr, "usage: markdown <html|commonmark|tree|links|prose|linkline|tables|pipes> [file.md]\n");
        return 2;
    }
    std::string text;
    if (argc > 2) {
        std::ifstream f(argv[2], std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
    } else if (!std::strcmp(variant, "links") || !std::strcmp(variant, "prose")) {
        text = made_paragraphs(!std::strcmp(variant, "links"));
    } else if (!std::strcmp(variant, "linkline")) {
        text = made_link_lines();
    } else if (!std::strcmp(variant, "tables") || !std::strcmp(variant, "pipes")) {
        text = made_tables(!std::strcmp(variant, "pipes"));
    } else {
        text = made_document();
    }
    string doc{std::string_view(text)};
    txt::markdown_options plain{.tables = false, .strikethrough = false, .autolinks = false, .task_lists = false};
    size_t sink = 0;
    int rounds = int(200000000 / (text.size() + 1));
    if (rounds < 5) {
        rounds = 5;
    }
    auto t0 = bench::Clock::now();
    for (int r = 0; r < rounds; ++r) {
        if (std::strcmp(variant, "commonmark") && std::strcmp(variant, "tree")) {
            sink += txt::markdown_to_html(doc).size();
        } else if (!std::strcmp(variant, "commonmark")) {
            sink += txt::markdown_to_html(doc, plain).size();
        } else {
            sink += txt::markdown_document::parse(doc).root().size();
        }
    }
    double s = bench::seconds_since(t0);
    std::printf("%s bytes=%zu MB/s=%.1f (%zu)\n", variant, text.size(), double(text.size()) * rounds / s / 1e6, sink % 7);
    return 0;
}
