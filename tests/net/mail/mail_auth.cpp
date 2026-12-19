//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What DKIM, ARC and DMARC read mail and records by (sgcl/net/detail/
// mail_auth.h): a head cut into fields, a tag list. Both in time linear in
// their input, whatever the input is made of (the audit's net-dns 6a: a
// field of a million folded lines without a colon; 6b: a tag list of a
// hundred thousand distinct tags), and their rules at the boundaries: the
// colon of a field in a continuation line, a repeated tag before and past
// the 16 the index scans before its table.
#include <tests/net/mail/common.h>
#include <src/net/detail/mail_auth.h>

#include <tests/common/linearity.h>

#include <string>

using namespace mail_test;
namespace nd = sgcl::net::detail;

TEST(MailAuthText, FieldsOfAHead) {
    auto split = nd::mail_split("Subject: a\r\n b: c\r\nX-Y : z\r\n\r\nbody\r\n");
    ASSERT_EQ(split.fields.size(), 2u);
    EXPECT_EQ(split.fields[0].name, "Subject");
    EXPECT_EQ(split.fields[0].raw, "Subject: a\r\n b: c\r\n");
    EXPECT_EQ(split.fields[1].name, "X-Y");
    EXPECT_TRUE(split.has_body);
    EXPECT_EQ(split.body, "body\r\n");
    EXPECT_FALSE(split.malformed);
    // a line without a colon whose continuation has one: the name runs over the
    // line break, which is no field name; the head ends there
    auto folded = nd::mail_split("A: 1\r\nB\r\n\tc: d\r\n\r\nbody");
    ASSERT_EQ(folded.fields.size(), 1u);
    EXPECT_TRUE(folded.malformed);
    EXPECT_EQ(folded.body, "B\r\n\tc: d\r\n\r\nbody");
    // a last line without CRLF, with and without a colon
    auto last = nd::mail_split("A: 1\r\nB: 2");
    ASSERT_EQ(last.fields.size(), 2u);
    EXPECT_EQ(last.fields[1].raw, "B: 2");
    EXPECT_FALSE(last.has_body);
    auto bare = nd::mail_split("A: 1\r\nB");
    EXPECT_TRUE(bare.malformed);
    // empty input, a head that is only the empty line
    EXPECT_TRUE(nd::mail_split("").fields.empty());
    auto only = nd::mail_split("\r\nbody");
    EXPECT_TRUE(only.fields.empty());
    EXPECT_EQ(only.body, "body");
}

// A field of n folded lines without a colon: each line looked at once (it
// was the field from its start again per line, O(n^2))
TEST(MailAuthText, AColonlessFoldedFieldIsLinear) {
    auto gen = [](size_t n) {
        std::string m = "X";
        for (size_t i = 0; i < n; ++i) {
            m += "\r\n a";
        }
        m += "\r\n\r\nbody\r\n";
        return m;
    };
    std::string thousand = gen(1000);
    auto once = nd::mail_split(thousand);   // views into the message: never into a temporary
    EXPECT_TRUE(once.malformed);
    EXPECT_TRUE(once.fields.empty());
    EXPECT_LINEAR(gen, [](const std::string& m) { return nd::mail_split(m).fields.size(); }, linearity::Options{.n = 20000});
}

TEST(MailAuthText, TagLists) {
    sgcl::vector<nd::MailTag> tags;
    ASSERT_TRUE(nd::mail_tag_list(" v = 1 ; a=rsa-sha256;\r\n\tb=x ;", tags));
    ASSERT_EQ(tags.size(), 3u);
    EXPECT_EQ(tags[0].name, "v");
    EXPECT_EQ(tags[0].value, "1");
    EXPECT_EQ(tags[2].value, "x");
    EXPECT_TRUE(nd::mail_tag_list("", tags));
    EXPECT_TRUE(tags.empty());
    EXPECT_FALSE(nd::mail_tag_list("a=1;;b=2", tags));   // an empty spec between two
    EXPECT_FALSE(nd::mail_tag_list("a", tags));          // no "="
    EXPECT_FALSE(nd::mail_tag_list("1a=x", tags));       // not ALPHA first
    EXPECT_FALSE(nd::mail_tag_list("a-b=x", tags));      // not ALNUMPUNC
    EXPECT_TRUE(nd::mail_tag_list("a-b=x", tags, true)); // lenient (DMARC's unknown tags)
    // a repeated name, among the first 16 and past them (the index's table)
    EXPECT_FALSE(nd::mail_tag_list("a=1; b=2; a=3", tags));
    std::string many;
    for (int i : range(100)) {
        many += "t" + std::to_string(i) + "=" + std::to_string(i) + ";";
    }
    ASSERT_TRUE(nd::mail_tag_list(many, tags));
    EXPECT_EQ(tags.size(), 100u);
    EXPECT_EQ(nd::mail_tag(tags, "t99")->value, "99");
    EXPECT_FALSE(nd::mail_tag_list(many + "t50=again", tags));
    EXPECT_FALSE(nd::mail_tag_list(many + "t0=again", tags));
    EXPECT_FALSE(nd::mail_tag_list("t16=x;" + many, tags));
    // the names compared as they are written: case tells them apart
    EXPECT_TRUE(nd::mail_tag_list("a=1; A=2", tags));
}

// A tag list of n distinct tags: a lookup each for the repeated names (it
// was a comparison with every tag before, O(n^2); DKIM-Signature,
// ARC-Seal and ARC-Message-Signature are read by it)
TEST(MailAuthText, ManyTagsAreLinear) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "a" + std::to_string(i) + "=;";
        }
        return s;
    };
    EXPECT_LINEAR(gen, [](const std::string& s) {
        sgcl::vector<nd::MailTag> tags;
        return nd::mail_tag_list(s, tags) ? tags.size() : size_t(0);
    }, linearity::Options{.n = 5000});
}
