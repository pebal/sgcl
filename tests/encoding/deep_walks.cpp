//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Walks of encoding whose depth the data chooses, made loops (DESIGN 545, 546,
// 549 batch B2): plist's operator==, the path settings puts a value at, and
// the walks of an email's parts (its text, its attachments, the pieces
// set_text and set_html take apart). Each runs 10 000 levels deep on a thread
// of 128 KB of stack (musl's default; DESIGN 546), where the recursion before
// them ended the process.
#include <tests/encoding/common.h>
#include <tests/common/small_stack.h>

#include <string>

using namespace sgcl::encoding;
using small_stack::on_stack;

namespace {
    constexpr size_t Small = 128 * 1024;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }
    constexpr int Deep = 10000;

    // A plist Deep levels deep: arrays and dictionaries in turn, each level a
    // scalar beside the next level, and `bottom` at the bottom. A dictionary
    // of every 7th level has 20 members (past 16: the index of keys)
    plist deep_plist(const plist& bottom) {
        plist p = bottom;
        for (int i = 0; i < Deep; ++i) {
            if (i % 2 == 0) {
                p = plist::array({plist(int64_t(i)), p, plist(sgcl::string("s"))});
            } else if (i % 7 == 1) {
                sgcl::vector<plist::member> m;
                for (int k = 0; k < 19; ++k) {
                    m.push_back(plist::member{sgcl::string(("k" + std::to_string(k)).c_str()), plist(int64_t(k))});
                }
                m.push_back(plist::member{sgcl::string("next"), p});
                p = plist::dictionary(m);
            } else {
                p = plist::dictionary({plist::member{sgcl::string("next"), p}, plist::member{sgcl::string("n"), plist(int64_t(i))}});
            }
        }
        return p;
    }

    // A tree of parts n deep: level k a multipart/mixed of level k-1 and the
    // attachment a<k>.bin, level 0 a multipart/alternative of the text
    // "deep". Depth first, its leaves are: the text, a1.bin, a2.bin, ... an.bin
    email::part deep_parts(int n) {
        email::part p("multipart/alternative");
        p.add(email::part("text/plain; charset=utf-8", "deep"));
        for (int k = 1; k <= n; ++k) {
            email::part level("multipart/mixed");
            level.add(p);
            email::part a("application/octet-stream", "x");
            a.set_filename(sgcl::string(("a" + std::to_string(k) + ".bin").c_str()));
            level.add(a);
            p = level;
        }
        return p;
    }
}

// ---------------------------------------------------------------- plist ==

// Two plists built alike, 10 000 levels deep, equal; one leaf apart at the
// bottom, a kind apart, a key apart: not equal. Compared on a thread of
// 128 KB, which the recursion of == through every level overflowed
TEST(DeepWalks, PlistCompareOfAVeryDeepValueOnASmallStack) {
    const plist a = deep_plist(plist(int64_t(7)));
    const plist b = deep_plist(plist(int64_t(7)));
    const plist leaf = deep_plist(plist(int64_t(8)));
    const plist kind = deep_plist(plist(sgcl::string("7")));
    const plist real_nan = deep_plist(plist(std::nan("")));
    const plist real_nan2 = deep_plist(plist(std::nan("")));
    bool same = false, same_nan = false, differs_leaf = true, differs_kind = true, differs_root = true;
    on_stack([&] {
        same = a == b;
        same_nan = real_nan == real_nan2;   // two NaN reals equal, at any depth
        differs_leaf = a == leaf;
        differs_kind = kind == a;
        differs_root = a == plist::array({});
    }, Small);
    EXPECT_TRUE(same);
    EXPECT_TRUE(same_nan);
    EXPECT_FALSE(differs_leaf);
    EXPECT_FALSE(differs_kind);
    EXPECT_FALSE(differs_root);
}

// The results of == as before on small values: members in any order (a
// dictionary of up to 16 by a scan, past it by the index), arrays in order,
// a missing key, a duplicate key of the other side, the scalars
TEST(DeepWalks, PlistCompareResults) {
    auto dict = [](int n, bool reversed, int changed = -1) {
        sgcl::vector<plist::member> m;
        for (int k = 0; k < n; ++k) {
            const int i = reversed ? n - 1 - k : k;
            m.push_back(plist::member{sgcl::string(("k" + std::to_string(i)).c_str()),
                                      plist::array({plist(int64_t(i == changed ? -1 : i)), plist::dictionary({})})});
        }
        return plist::dictionary(m);
    };
    for (int n : {0, 1, 16, 17, 40}) {
        EXPECT_EQ(dict(n, false), dict(n, true)) << n;
        if (n) {
            EXPECT_NE(dict(n, false), dict(n, true, n - 1)) << n;
            EXPECT_NE(dict(n, false, 0), dict(n, true)) << n;
        }
    }
    // a key of a that b lacks, b the same size
    const plist ab = plist::dictionary({plist::member{sgcl::string("a"), plist(true)}, plist::member{sgcl::string("b"), plist(true)}});
    const plist ac = plist::dictionary({plist::member{sgcl::string("a"), plist(true)}, plist::member{sgcl::string("c"), plist(true)}});
    EXPECT_NE(ab, ac);
    EXPECT_NE(ac, ab);
    // a key given twice: dictionary() keeps the last value in the first
    // place (no dictionary holds a key twice), so {a:[1], a:[2]} is {a:[2]}
    // and differs from {a:[1], b:[2]} both ways, through the scan (up to 16
    // members) and through the index (17 and more, the same 16 keys added)
    for (int extra : {0, 16}) {
        sgcl::vector<plist::member> twice{plist::member{sgcl::string("a"), plist::array({plist(int64_t(1))})},
                                          plist::member{sgcl::string("a"), plist::array({plist(int64_t(2))})}};
        sgcl::vector<plist::member> two{plist::member{sgcl::string("a"), plist::array({plist(int64_t(1))})},
                                        plist::member{sgcl::string("b"), plist::array({plist(int64_t(2))})}};
        for (int k = 0; k < extra; ++k) {
            const plist::member m{sgcl::string(("x" + std::to_string(k)).c_str()), plist(int64_t(k))};
            twice.push_back(m);
            two.push_back(m);
        }
        const plist t = plist::dictionary(twice);
        const plist d = plist::dictionary(two);
        EXPECT_EQ(t.size(), size_t(1 + extra));
        EXPECT_EQ(t[sgcl::string("a")], plist::array({plist(int64_t(2))}));
        EXPECT_NE(t, d) << extra;
        EXPECT_NE(d, t) << extra;
        // set() of a key there replaces it
        EXPECT_EQ(t.set(sgcl::string("a"), plist::array({plist(int64_t(1))})).size(), size_t(1 + extra));
        // one key apart at the same count, both ways: a:[1] in place of b:[2]
        sgcl::vector<plist::member> other = two;
        other[1] = plist::member{sgcl::string("c"), plist::array({plist(int64_t(2))})};
        EXPECT_NE(plist::dictionary(other), d) << extra;
        EXPECT_NE(d, plist::dictionary(other)) << extra;
        EXPECT_EQ(plist::dictionary(two), d) << extra;
    }
    EXPECT_NE(plist::array({plist(int64_t(1)), plist(int64_t(2))}), plist::array({plist(int64_t(2)), plist(int64_t(1))}));
    EXPECT_NE(plist::array({plist(int64_t(1))}), plist::array({plist(int64_t(1)), plist(int64_t(1))}));
    EXPECT_EQ(plist(sgcl::string("x")), plist(sgcl::string("x")));
    EXPECT_NE(plist(sgcl::string("x")), plist(int64_t(1)));
    EXPECT_NE(plist(1.5), plist(2.5));
}

// == compares a container's children in a loop until one opens a frame of
// its own, and goes on after that one where it stopped: the children after
// a container are compared too (a scalar, a kind, a missing key; a
// dictionary by its scan and past 16 members by its index)
TEST(DeepWalks, PlistCompareGoesOnAfterAContainer) {
    auto dict = [](const plist& last, int extra, const char* key = "b") {
        sgcl::vector<plist::member> m{plist::member{sgcl::string("a"), plist::array({plist(int64_t(1))})},
                                      plist::member{sgcl::string(key), last}};
        for (int k = 0; k < extra; ++k) {
            m.push_back(plist::member{sgcl::string(("x" + std::to_string(k)).c_str()), plist(int64_t(k))});
        }
        return plist::dictionary(m);
    };
    for (int extra : {0, 16}) {
        EXPECT_EQ(dict(plist(int64_t(2)), extra), dict(plist(int64_t(2)), extra)) << extra;
        EXPECT_NE(dict(plist(int64_t(2)), extra), dict(plist(int64_t(3)), extra)) << extra;
        EXPECT_NE(dict(plist(int64_t(2)), extra), dict(plist(sgcl::string("2")), extra)) << extra;
        EXPECT_NE(dict(plist(int64_t(2)), extra), dict(plist(int64_t(2)), extra, "c")) << extra;
        EXPECT_NE(dict(plist(int64_t(2)), extra, "c"), dict(plist(int64_t(2)), extra)) << extra;
    }
    // the members in another order: the container last
    EXPECT_EQ(plist::dictionary({plist::member{sgcl::string("b"), plist(int64_t(2))},
                                 plist::member{sgcl::string("a"), plist::array({plist(int64_t(1))})}}),
              dict(plist(int64_t(2)), 0));
    auto arr = [](const plist& last) {
        return plist::array({plist::array({plist(int64_t(1))}), plist::dictionary({}), last});
    };
    EXPECT_EQ(arr(plist(true)), arr(plist(true)));
    EXPECT_NE(arr(plist(true)), arr(plist(false)));
    EXPECT_NE(arr(plist(true)), arr(plist(1.0)));
}

// The frames of == are as many as the values are deep, not as wide (a
// cursor a container, DESIGN 554): a flat array of 5 000 dictionaries of
// 20 members (each past 16: the positions of its keys in the other) keeps
// the inline frames and the positions of one dictionary at a time; a value
// 10 000 levels deep holds a frame a level, 32 bytes each, and nothing else
TEST(DeepWalks, PlistCompareHoldsAFrameALevel) {
    sgcl::vector<plist> rows;
    for (int i = 0; i < 5000; ++i) {
        sgcl::vector<plist::member> m;
        for (int k = 0; k < 20; ++k) {
            m.push_back(plist::member{sgcl::string(("k" + std::to_string(k)).c_str()), plist(int64_t(i + k))});
        }
        rows.push_back(plist::dictionary(m));
    }
    const plist wide = plist::array(rows);
    const plist wide2 = *plist::parse(wide.to_binary());
    namespace d = sgcl::encoding::detail;
    d::PlistCompare c;
    EXPECT_TRUE(c.equal(d::PlistAccess::data(wide), d::PlistAccess::data(wide2)));
    EXPECT_EQ(c.frames.capacity(), 16u);   // never past the inline frames
    EXPECT_LE(c.matches.capacity(), 32u);  // one dictionary's 20 positions, the buffer doubled to 32 at most
    const plist deep = deep_plist(plist(int64_t(7)));
    const plist deep2 = deep_plist(plist(int64_t(7)));
    d::PlistCompare e;
    EXPECT_TRUE(e.equal(d::PlistAccess::data(deep), d::PlistAccess::data(deep2)));
    EXPECT_GE(e.frames.capacity(), size_t(Deep));   // a frame a level, the bottom's value compared in place
    EXPECT_LE(e.frames.capacity(), size_t(2 * Deep));   // doubling
    EXPECT_EQ(sizeof(d::PlistCompare::Frame), 32u);
    EXPECT_LE(e.matches.capacity(), size_t(Deep / 7 + 1) * 32);   // the dictionaries of 20 members on the way down
}

// ---------------------------------------------------------------- settings' path

// A value put at a path of 10 000 names (a type that holds itself by a
// pointer has paths that long, from a variable's or a section's name), on a
// thread of 128 KB: the objects on the way made, an object already there
// kept with its other members, the value at the end
TEST(DeepWalks, SettingsPutAlongAVeryLongPathOnASmallStack) {
    const std::vector<std::string> names(Deep, "next");
    const json before = json::object({{sgcl::string("next"), json::object({{sgcl::string("x"), json(int64_t(2))}})},
                                      {sgcl::string("y"), json(int64_t(3))}});
    // the values made and walked on the thread: a handle lives on its own
    // thread's stack
    on_stack([&] {
        const json made = sgcl::encoding::detail::settings_put(json(int64_t(5)), names, json(int64_t(1)));   // not an object: one made
        const json merged = sgcl::encoding::detail::settings_put(before, names, json(int64_t(1)));
        json at = made;
        for (int i = 0; i < Deep; ++i) {
            ASSERT_TRUE(at.is_object()) << i;
            ASSERT_EQ(at.size(), 1u) << i;
            at = at[sgcl::string("next")];
        }
        EXPECT_EQ(at, json(int64_t(1)));
        EXPECT_EQ(merged[sgcl::string("y")], json(int64_t(3)));
        EXPECT_EQ(merged[sgcl::string("next")][sgcl::string("x")], json(int64_t(2)));
        at = merged;
        for (int i = 0; i < Deep; ++i) {
            ASSERT_TRUE(at.is_object()) << i;
            at = at[sgcl::string("next")];
        }
        EXPECT_EQ(at, json(int64_t(1)));
    }, Small);
    // one name: the object's member set, the others kept
    const json one = sgcl::encoding::detail::settings_put(before, std::vector<std::string>{"y"}, json(sgcl::string("z")));
    EXPECT_EQ(one[sgcl::string("y")], json(sgcl::string("z")));
    EXPECT_EQ(one[sgcl::string("next")][sgcl::string("x")], json(int64_t(2)));
}

// ---------------------------------------------------------------- the parts of an email

// A body of parts 10 000 multiparts deep, built by the program: its text,
// its HTML, its attachments in their order, and set_html (which takes the
// body apart into its pieces and builds it again), on a thread of 128 KB.
// Each walk recursed a level a multipart
TEST(DeepWalks, EmailWalksOfAVeryDeepBodyOnASmallStack) {
    email m("a@b.example", {"c@d.example"}, "deep", "");
    m.set_body(deep_parts(Deep));
    std::string text, html, html_after, text_after;
    size_t files = 0, files_after = 0;
    std::string first, last;
    on_stack([&] {
        text = std::string(m.text().as_string_view());
        html = std::string(m.html().as_string_view());
        auto a = m.attachments();
        files = a.size();
        if (files) {
            first = std::string(a[0].filename().as_string_view());
            last = std::string(a[files - 1].filename().as_string_view());
        }
        m.set_html("<p>x</p>");
        html_after = std::string(m.html().as_string_view());
        text_after = std::string(m.text().as_string_view());
        files_after = m.attachments().size();
    }, Small);
    EXPECT_EQ(text, "deep");
    EXPECT_EQ(html, "");
    EXPECT_EQ(files, size_t(Deep));
    EXPECT_EQ(first, "a1.bin");   // depth first: the deepest attachment first
    EXPECT_EQ(last, "a" + std::to_string(Deep) + ".bin");
    EXPECT_EQ(html_after, "<p>x</p>");
    EXPECT_EQ(text_after, "deep");
    EXPECT_EQ(files_after, size_t(Deep));
}

// The walks' order and choices as before on a small body: the first text of
// its kind depth first, an attachment never the text, a message's own parts
// not walked into, the root alone no attachment, an inline part of a
// multipart/related related
TEST(DeepWalks, EmailWalksChooseAsBefore) {
    email::part outer("multipart/mixed");
    email::part inner("multipart/alternative");
    inner.add(email::part("text/plain; charset=utf-8", "first"));
    inner.add(email::part("text/html; charset=utf-8", "<b>first</b>"));
    email::part named("text/plain; charset=utf-8", "named");
    named.set_filename("n.txt");
    outer.add(named);
    outer.add(inner);
    outer.add(email::part("text/plain; charset=utf-8", "second"));
    email::part related("multipart/related");
    email::part image("image/png", "png");
    image.add_header("Content-ID", "<i1>");
    related.add(image);
    outer.add(related);
    email m("a@b.example", {"c@d.example"}, "s", "");
    m.set_body(outer);
    EXPECT_EQ(str(m.text()), "first");
    EXPECT_EQ(str(m.html()), "<b>first</b>");
    // an attachment by its disposition alone: not the second text (no name)
    // nor the image of the related part (a Content-ID, no name)
    auto a = m.attachments();
    ASSERT_EQ(a.size(), 1u);
    EXPECT_EQ(str(a[0].filename()), "n.txt");
    // set_text: the pieces taken apart (the image related to the HTML by its
    // parent multipart/related, the named text and the second text
    // attachments) and built again: mixed of alternative (the new text,
    // related of the HTML and the image), n.txt, the second text
    m.set_text("new");
    EXPECT_EQ(str(m.text()), "new");
    EXPECT_EQ(str(m.html()), "<b>first</b>");
    auto b = m.attachments();
    ASSERT_EQ(b.size(), 1u);
    EXPECT_EQ(str(b[0].filename()), "n.txt");
    const auto body = m.body();
    EXPECT_EQ(str(body.content_type()), "multipart/mixed");
    const auto top = body.parts();
    ASSERT_EQ(top.size(), 3u);
    EXPECT_EQ(str(top[0].content_type()), "multipart/alternative");
    EXPECT_EQ(str(top[1].filename()), "n.txt");
    EXPECT_EQ(str(top[2].text()), "second");
    const auto alternative = top[0].parts();
    ASSERT_EQ(alternative.size(), 2u);
    EXPECT_EQ(str(alternative[0].text()), "new");
    EXPECT_EQ(str(alternative[1].content_type()), "multipart/related");
    const auto rel = alternative[1].parts();
    ASSERT_EQ(rel.size(), 2u);
    EXPECT_EQ(str(rel[0].text()), "<b>first</b>");
    EXPECT_EQ(str(rel[1].content_id()), "i1");
    // a leaf body: no attachment, its text
    email plain("a@b.example", {"c@d.example"}, "s", "just text");
    EXPECT_EQ(plain.attachments().size(), 0u);
    EXPECT_EQ(str(plain.text()), "just text");
}

// ---------------------------------------------------------------- no part holds itself (DESIGN 555)

// part::add refuses a part that is the target or holds it at any depth (the
// tree would hold itself: the walks above would go round without end), the
// target left as it was; a part added in several places, where no cycle
// comes of it, is kept allowed. The check walks the added part once a part
// (a tree sharing parts 60 times over has 2^60 paths and 61 parts), by a
// loop: a chain 10 000 deep on a thread of 128 KB
TEST(DeepWalks, EmailPartsNeverHoldThemselves) {
    email::part a("multipart/mixed");
    EXPECT_THROW(a.add(a), invalid_argument);
    EXPECT_EQ(a.parts().size(), 0u);
    email::part b("multipart/mixed");
    email::part leaf("text/plain; charset=utf-8", "x");
    b.add(leaf);
    a.add(b);
    EXPECT_THROW(b.add(a), invalid_argument);   // a child into its descendant
    EXPECT_EQ(b.parts().size(), 1u);
    // shared, no cycle: the same part twice in one parent, and in two parents
    a.add(leaf);
    a.add(leaf);
    b.add(leaf);
    EXPECT_EQ(a.parts().size(), 3u);
    EXPECT_EQ(b.parts().size(), 2u);
    // 60 levels, each holding the level below twice
    email::part shared("multipart/mixed");
    shared.add(email::part("text/plain; charset=utf-8", "bottom"));
    email::part bottom = shared;
    for (int i = 0; i < 60; ++i) {
        email::part up("multipart/mixed");
        up.add(shared);
        up.add(shared);
        shared = up;
    }
    email::part other("multipart/mixed");
    other.add(shared);
    EXPECT_THROW(bottom.add(shared), invalid_argument);
    EXPECT_EQ(bottom.parts().size(), 1u);
    // a chain 10 000 deep: its top refused under its bottom, on a small stack
    email::part top("multipart/mixed");
    email::part at = top;
    for (int i = 0; i < Deep; ++i) {
        email::part next("multipart/mixed");
        at.add(next);
        at = next;
    }
    bool refused = false;
    on_stack([&] {
        try {
            at.add(top);
        } catch (const invalid_argument&) {
            refused = true;
        }
    }, Small);
    EXPECT_TRUE(refused);
    EXPECT_EQ(at.parts().size(), 0u);
}

// set_body refuses a part that holds the message's own body, through parts
// and through the message a message/rfc822 part holds, the message left as
// it was; its own body, or a part of it, stays allowed. A part a parse or
// set_html put in a tree is held: adding its tree under it is refused
TEST(DeepWalks, EmailSetBodyNeverMakesTheBodyHoldItself) {
    email m("a@b.example", {"c@d.example"}, "s", "text");
    email::part outer("multipart/mixed");
    outer.add(m.body());
    EXPECT_THROW(m.set_body(outer), invalid_argument);
    EXPECT_EQ(str(m.text()), "text");
    EXPECT_EQ(str(m.body().content_type()), "text/plain");
    m.set_body(m.body());   // the body itself: no cycle, and nothing changes
    EXPECT_EQ(str(m.body().content_type()), "text/plain");
    EXPECT_EQ(str(m.text()), "text");
    email::part alt("multipart/alternative");
    alt.add(email::part("text/plain; charset=utf-8", "one"));
    m.set_body(alt);
    m.set_body(m.body().parts()[0]);   // a part of the body: its content taken
    EXPECT_EQ(str(m.text()), "one");
    // a message inside a message: the inner message's body may not take the
    // outer one's, which holds the inner message
    const std::string wire =
        "From: a@b.example\r\nTo: c@d.example\r\nSubject: outer\r\nMIME-Version: 1.0\r\n"
        "Content-Type: multipart/mixed; boundary=\"b\"\r\n\r\n"
        "--b\r\nContent-Type: text/plain\r\n\r\nouter text\r\n"
        "--b\r\nContent-Type: message/rfc822\r\n\r\n"
        "From: x@y.example\r\nSubject: inner\r\nContent-Type: text/plain\r\n\r\ninner text\r\n"
        "--b--\r\n";
    const string text(wire);
    auto parsed = email::parse(text);
    ASSERT_TRUE(parsed);
    auto inner = parsed->body().parts()[1].message();
    ASSERT_TRUE(inner);
    EXPECT_THROW(inner->set_body(parsed->body()), invalid_argument);
    EXPECT_EQ(str(inner->text()), "inner text");
    // parts a parse made and parts set_html made are held: the check walks
    // for them (a part nothing holds skips the walk)
    email::part first = parsed->body().parts()[0];
    EXPECT_THROW(first.add(parsed->body()), invalid_argument);
    email made("a@b.example", {"c@d.example"}, "s", "text");
    made.set_html("<p>x</p>");
    email::part plain = made.body().parts()[0];
    EXPECT_EQ(str(plain.content_type()), "text/plain");
    EXPECT_THROW(plain.add(made.body()), invalid_argument);
}

// A moved-from part keeps its part, as a moved-from tracked_ptr keeps its
// value (no part is ever null): add and set_body take it as the part it
// was, and a cycle through it is refused the same way (DESIGN 560 asked
// whether a moved-from part reached add or set_body as null)
TEST(DeepWalks, EmailMovedFromPartsAreTheSameParts) {
    email::part a("multipart/mixed");
    email::part gone("text/plain; charset=utf-8", "x");
    email::part taken = std::move(gone);
    a.add(gone);
    ASSERT_EQ(a.parts().size(), 1u);
    EXPECT_TRUE(a.parts()[0] == taken);
    email::part emptied("multipart/mixed");
    email::part keeper = std::move(emptied);
    emptied.add(taken);
    EXPECT_EQ(keeper.parts().size(), 1u);
    EXPECT_THROW(taken.add(std::move(keeper)), invalid_argument);   // keeper holds taken
    EXPECT_THROW(keeper.add(emptied), invalid_argument);            // the same part
    email m("a@b.example", {"c@d.example"}, "s", "text");
    m.set_body(gone);
    EXPECT_EQ(str(m.text()), "x");
}

// ---------------------------------------------------------------- deep_hash of a long cycle

namespace {
    struct ring_node {
        int32_t v = 0;
        tracked_ptr<ring_node> next;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };

    // n nodes 0, 1, ..., n-1 in a cycle, the node `changed` holding -1;
    // the node `from` returned
    tracked_ptr<ring_node> ring(int n, int from, int changed = -1) {
        tracked_ptr<ring_node> first = make_tracked<ring_node>();
        tracked_ptr<ring_node> at = first, start = first;
        for (int i = 0; i < n; ++i) {
            at->v = i == changed ? -1 : i;
            if (i == from) {
                start = at;
            }
            if (i + 1 < n) {
                at->next = make_tracked<ring_node>();
                at = at->next;
            }
        }
        at->next = first;
        return start;
    }
}

// A cycle of 100 000 objects hashed on a thread of 128 KB: the walk and
// the second pass the cycle calls for (its components found with a stack
// of their own, a component of 100 000 objects hashed in rounds) take no
// call a level. Two rings built apart hash alike, a value changed in one
// changes it, and the ring entered at another node is another value
TEST(DeepWalks, DeepHashOfALongCycleOnASmallStack) {
    constexpr int N = 100000;
    const tracked_ptr<ring_node> a = ring(N, 0);
    const tracked_ptr<ring_node> b = ring(N, 0);
    const tracked_ptr<ring_node> changed = ring(N, 0, N / 2);
    const tracked_ptr<ring_node> rotated = ring(N, 1);
    size_t ha = 0, hb = 0, hc = 0, hr = 0;
    on_stack([&] {
        ha = deep_hash(a);
        hb = deep_hash(b);
        hc = deep_hash(changed);
        hr = deep_hash(rotated);
    }, Small);
    EXPECT_EQ(ha, hb);
    EXPECT_NE(ha, hc);
    EXPECT_NE(ha, hr);
}
