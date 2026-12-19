//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The recursions of imap the rules lint's G2 listed (package 1213, DESIGN
// 545, 1213), loops over explicit stacks now, each at its deepest on a
// thread of exactly 128 KB (tests/common/small_stack.h), at its limit and
// one past it: the server's SEARCH keys (101 levels) and their judging, a
// message's MIME parts (40 levels) as the server reads, writes as
// BODYSTRUCTURE and searches them, the client's BODYSTRUCTURE (50 bodies)
// and THREAD (200 lists), and an extension's value the reader passes over
// (64 lists). The depths a client, a server or a message's author sends far
// past each limit end in a refusal or a cut, never a crash. Each case carries
// plain data back from the small thread (RULES §14, 11).
#include <tests/types.h>
#include <src/net/imap/detail/mime.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/syntax.h>
#include <sgcl/net/imap.h>
#include <tests/common/small_stack.h>

#include <memory>
#include <string>

using namespace sgcl;
namespace d = sgcl::net::imap::detail;

namespace {
    constexpr size_t Small = 128 * 1024;

    std::string rep(const std::string& s, size_t n) {
        std::string o;
        for (size_t i = 0; i < n; ++i) {
            o += s;
        }
        return o;
    }

    // A search's keys read (to their end) and judged against one message of
    // flags \Seen; -1 when they do not read
    int search(const std::string& keys) {
        d::SearchKey root;
        d::SearchParse sp;
        d::Lexer x(keys);
        std::string scratch;
        if (!d::parse_search_keys(x, root, sp, scratch, 0) || !x.at_end()) {
            return -1;
        }
        d::SearchMessage m;
        m.seq = 1;
        m.uid = 1;
        m.flags = d::FlagSeen;
        m.largest_seq = 1;
        m.largest_uid = 1;
        std::unique_ptr<d::SearchText> text;
        return d::judge(root, m, text) ? 1 : 0;
    }

    // The levels of parts a message holds: the root, then each part's first
    // part down
    int part_levels(const d::Part& root) {
        int n = 1;
        for (const d::Part* p = &root; !p->children.empty(); p = p->children[0].get()) {
            ++n;
        }
        return n;
    }

    // n multiparts nested, each holding the next as its one part, a text
    // part innermost
    std::string nested_multiparts(int n) {
        std::string m;
        for (int i = 0; i < n; ++i) {
            m += "Content-Type: multipart/mixed; boundary=b" + std::to_string(i) + "\r\n\r\n--b" + std::to_string(i) + "\r\n";
        }
        m += "Content-Type: text/plain\r\n\r\ninnermost\r\n";
        for (int i = n - 1; i >= 0; --i) {
            m += "--b" + std::to_string(i) + "--\r\n";
        }
        return m;
    }
}

// A key at depth 100 reads, one at 101 does not (the root's keys at 1): 99
// NOTs, OR's or parentheses around ALL are 100 levels
TEST(ImapRecursionRows, SearchKeysAtTheLimitOnASmallStack) {
    int not99 = -2, not100 = -2, group99 = -2, group100 = -2, or99 = -2, or100 = -2, not98 = -2, far = -2;
    small_stack::on_stack([&] {
        not99 = search(rep("NOT ", 99) + "ALL");
        not98 = search(rep("NOT ", 98) + "ALL");
        not100 = search(rep("NOT ", 100) + "ALL");
        group99 = search(rep("(", 99) + "SEEN" + rep(")", 99));
        group100 = search(rep("(", 100) + "SEEN" + rep(")", 100));
        or99 = search(rep("OR ALL ", 99) + "ALL");
        or100 = search(rep("OR ALL ", 100) + "ALL");
        far = search(rep("NOT (", 50000) + "ALL" + rep(")", 50000));
    }, Small);
    EXPECT_EQ(not99, 0);   // an odd count of NOTs around a key that holds
    EXPECT_EQ(not98, 1);
    EXPECT_EQ(not100, -1);
    EXPECT_EQ(group99, 1);
    EXPECT_EQ(group100, -1);
    EXPECT_EQ(or99, 1);
    EXPECT_EQ(or100, -1);
    EXPECT_EQ(far, -1);
}

// AND and OR short-circuit as the calls did: OR's second key, NOT's, and an
// AND's keys after a false one are not judged; the content read only by a
// key that needs it
TEST(ImapRecursionRows, SearchJudgedInOrder) {
    EXPECT_EQ(search("SEEN UNSEEN"), 0);
    EXPECT_EQ(search("OR UNSEEN SEEN"), 1);
    EXPECT_EQ(search("OR SEEN UNSEEN"), 1);
    EXPECT_EQ(search("NOT (SEEN NOT SEEN)"), 1);
    EXPECT_EQ(search("(SEEN) (NOT UNSEEN) OR (UNSEEN) (ALL)"), 1);
    EXPECT_EQ(search("((SEEN)) ((UNSEEN))"), 0);
    EXPECT_EQ(search("()"), -1);
    EXPECT_EQ(search("NOT"), -1);
    EXPECT_EQ(search("OR SEEN"), -1);
    EXPECT_EQ(search("(SEEN"), -1);
    // a message with no content: a key that needs it does not hold, and
    // one judged after an AND's false key never asks for it
    int asked = 0;
    d::SearchKey root;
    d::SearchParse sp;
    d::Lexer x("UNSEEN BODY x");
    std::string scratch;
    ASSERT_TRUE(d::parse_search_keys(x, root, sp, scratch, 0));
    d::SearchMessage m;
    m.flags = d::FlagSeen;
    m.content = [&]() -> const std::string* {
        ++asked;
        return nullptr;
    };
    std::unique_ptr<d::SearchText> text;
    EXPECT_FALSE(d::judge(root, m, text));
    EXPECT_EQ(asked, 0);
}

// A part 40 levels down holds its parts, one at 41 only its header; the
// server's BODYSTRUCTURE shows 40 levels and its search reads the text
// under them. 1000 levels from the message's author: the same cut
TEST(ImapRecursionRows, MimePartsAtTheLimitOnASmallStack) {
    int levels40 = 0, levels41 = 0, levels1000 = 0;
    std::string head40, head1000;
    bool text40 = false, text41 = false;
    small_stack::on_stack([&] {
        for (int n : {40, 41, 1000}) {
            const std::string m = nested_multiparts(n);
            d::Structure st(m);
            const int levels = part_levels(st.root);
            std::string bs;
            d::put_body(bs, m, st.root, true, false);
            d::SearchText t;
            t.prepare(m);
            const bool found = t.body_text().find("innermost") != std::string::npos;
            if (n == 40) {
                levels40 = levels;
                head40 = bs.substr(0, 47);
                text40 = found;
            } else if (n == 41) {
                levels41 = levels;
                text41 = found;
            } else {
                levels1000 = levels;
                head1000 = bs.substr(0, 47);
            }
        }
    }, Small);
    // 40 multiparts and the text under them: 41 levels, the text at depth 40
    EXPECT_EQ(levels40, 41);
    EXPECT_EQ(levels41, 42);     // the 41st multipart, at depth 40, holds its text at 41
    EXPECT_EQ(levels1000, 42);   // a part at depth 41: its header, no parts
    // BODYSTRUCTURE goes down 40 multiparts, the part at depth 40 written as
    // one that holds no parts (the text, or a multipart shown as text/plain)
    EXPECT_EQ(head40, std::string(41, '(') + "\"TEXT\"");
    EXPECT_EQ(head1000, std::string(41, '(') + "\"TEXT\"");
    EXPECT_TRUE(text40);
    EXPECT_FALSE(text41);   // under 41 multiparts: deeper than the search reads
}

// message/rfc822 inside message/rfc822: the same 40 levels, each message's
// envelope and lines in BODYSTRUCTURE
TEST(ImapRecursionRows, EmbeddedMessagesOnASmallStack) {
    int levels = 0;
    size_t envelopes = 0;
    bool ends = false;
    small_stack::on_stack([&] {
        std::string m;
        for (int i = 0; i < 300; ++i) {
            m += "Subject: s" + std::to_string(i) + "\r\nContent-Type: message/rfc822\r\n\r\n";
        }
        m += "Subject: last\r\n\r\nbody\r\n";
        d::Structure st(m);
        levels = part_levels(st.root);
        std::string bs;
        d::put_body(bs, m, st.root, true, false);
        for (size_t at = bs.find("\"MESSAGE\" \"RFC822\""); at != std::string::npos; at = bs.find("\"MESSAGE\" \"RFC822\"", at + 1)) {
            ++envelopes;
        }
        ends = !bs.empty() && bs.back() == ')';
    }, Small);
    EXPECT_EQ(levels, 42);
    EXPECT_EQ(envelopes, 41u);   // the messages at depths 0 to 40 (one at 40 written without its message)
    EXPECT_TRUE(ends);
}

// A server's BODYSTRUCTURE: 50 bodies under the top read, 51 not; the
// part numbers of the deepest
TEST(ImapRecursionRows, BodyStructureAtTheLimitOnASmallStack) {
    bool ok50 = false, ok51 = true, far = true;
    std::string part50;
    small_stack::on_stack([&] {
        auto body = [](int n) {
            return rep("(", size_t(n)) + "(\"TEXT\" \"PLAIN\" NIL NIL NIL \"7BIT\" 4 1)" + rep(" \"MIXED\")", size_t(n));
        };
        std::string scratch;
        for (int n : {50, 51, 2000}) {
            const std::string s = body(n);
            d::Lexer x(s);
            net::imap::body_structure b;
            const bool ok = d::parse_body(x, b, string(), true, scratch, 0) && x.at_end();
            if (n == 50) {
                ok50 = ok;
                const net::imap::body_structure* p = &b;
                while (!p->parts.empty()) {
                    p = &p->parts[0];
                }
                part50 = std::string(p->part.as_string_view());
            } else if (n == 51) {
                ok51 = ok;
            } else {
                far = ok;
            }
        }
    }, Small);
    EXPECT_TRUE(ok50);
    EXPECT_FALSE(ok51);
    EXPECT_FALSE(far);
    std::string ones = "1";
    for (int i = 1; i < 50; ++i) {
        ones += ".1";
    }
    EXPECT_EQ(part50, ones);
}

// THREAD: 201 lists nested read (nesting 0 to 200), 202 refused as too deep
TEST(ImapRecursionRows, ThreadListsAtTheLimitOnASmallStack) {
    bool ok201 = false, ok202 = true, deep202 = false, ok1000 = false, ok1001 = true, deep1001 = false;
    size_t chain = 0, chain1000 = 0;
    small_stack::on_stack([&] {
        auto list = [](int n) {
            std::string s;
            for (int i = 1; i <= n; ++i) {
                s += "(" + std::to_string(i) + " ";
            }
            return s + rep(")", size_t(n));
        };
        {
            const std::string s = list(201);
            d::Lexer x(s);
            vector<net::imap::thread> out;
            ok201 = d::parse_threads(x, out, nullptr);
            if (ok201 && out.size() == 1) {
                const net::imap::thread* t = &out[0];
                for (chain = 1; !t->children.empty(); ++chain) {
                    t = &t->children[0];
                }
            }
        }
        // one chain of MaxThreadDepth (1000) members, read and let go on
        // the small stack, and one of 1001
        auto members = [](int n) {
            std::string s = "(";
            for (int i = 1; i <= n; ++i) {
                s += std::to_string(i) + (i < n ? " " : ")");
            }
            return s;
        };
        {
            const std::string s = members(1000);
            d::Lexer x(s);
            vector<net::imap::thread> out;
            ok1000 = d::parse_threads(x, out, nullptr);
            if (ok1000 && out.size() == 1) {
                const net::imap::thread* t = &out[0];
                for (chain1000 = 1; !t->children.empty(); ++chain1000) {
                    t = &t->children[0];
                }
            }
        }
        {
            const std::string s = members(1001);
            d::Lexer x(s);
            vector<net::imap::thread> out;
            ok1001 = d::parse_threads(x, out, &deep1001);
        }
        const std::string s = list(202);
        d::Lexer x(s);
        vector<net::imap::thread> out;
        ok202 = d::parse_threads(x, out, &deep202);
    }, Small);
    EXPECT_TRUE(ok201);
    EXPECT_EQ(chain, 201u);
    EXPECT_FALSE(ok202);
    EXPECT_TRUE(deep202);
    EXPECT_TRUE(ok1000);
    EXPECT_EQ(chain1000, 1000u);
    EXPECT_FALSE(ok1001);
    EXPECT_TRUE(deep1001);
}

// An extension's value the reader passes over: 64 lists around an atom,
// not 65; a list's values apart by one space
TEST(ImapRecursionRows, SkippedValueAtTheLimitOnASmallStack) {
    bool ok64 = false, ok65 = true, far = true, mixed = false, spaced = true;
    small_stack::on_stack([&] {
        auto skip = [](const std::string& s) {
            d::Lexer x(s);
            return x.skip_value() && x.at_end();
        };
        ok64 = skip(rep("(", 64) + "a" + rep(")", 64));
        ok65 = skip(rep("(", 65) + "a" + rep(")", 65));
        far = skip(rep("(", 100000));
        mixed = skip("(a \"b c\" (d (e) ) \\Seen () x[1 2])");
        spaced = skip("(a  b)");
    }, Small);
    EXPECT_TRUE(ok64);
    EXPECT_FALSE(ok65);
    EXPECT_FALSE(far);
    EXPECT_TRUE(mixed);
    EXPECT_FALSE(spaced);
}
