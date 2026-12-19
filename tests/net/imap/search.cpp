//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The server's SEARCH, SORT and THREAD (detail/search.h): every search key
// of RFC 9051 §6.4.4 read and judged (flags, numbers, sizes, dates of the
// day in the message's own zone, header and body text without regard to
// case, the encoded words and transfer encodings undone, Unicode's case
// folding), MODSEQ, OLDER and YOUNGER, "$"; the keys that do not read; the
// base subject of RFC 5256 §2.1; SORT's keys; THREAD's two algorithms on
// a set of replies.
#include <tests/types.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/syntax.h>
#include <sgcl/net/imap.h>

#include <memory>
#include <string>
#include <vector>

using namespace sgcl;
namespace imap = sgcl::net::imap;
namespace d = sgcl::net::imap::detail;

namespace {
    struct Msg {
        uint32_t uid;
        uint8_t flags;
        std::vector<std::string> keywords;
        uint64_t size;
        d::DateTime date;
        uint64_t modseq;
        std::string content;
    };

    // The UIDs the search keys take of the messages
    std::vector<uint32_t> run(const std::string& keys, const std::vector<Msg>& msgs, bool* parsed = nullptr, std::string charset = {}) {
        d::SearchKey root;
        d::SearchParse sp;
        sp.charset = charset;
        d::Lexer x(keys);
        std::string scratch;
        const bool ok = d::parse_search_keys(x, root, sp, scratch, 0) && x.at_end();
        if (parsed) {
            *parsed = ok;
        }
        std::vector<uint32_t> out;
        if (!ok) {
            return out;
        }
        std::vector<uint32_t> saved = {2};
        for (size_t i = 0; i < msgs.size(); ++i) {
            const Msg& m = msgs[i];
            d::SearchMessage s;
            s.seq = uint32_t(i + 1);
            s.uid = m.uid;
            s.flags = m.flags;
            s.keywords = &m.keywords;
            s.size = m.size;
            s.internal_date = m.date;
            s.modseq = m.modseq;
            s.largest_seq = uint32_t(msgs.size());
            s.largest_uid = msgs.back().uid;
            s.now = 2000000000;
            s.saved = &saved;
            s.content = [&m]() -> const std::string* { return &m.content; };
            std::unique_ptr<d::SearchText> text;
            if (d::judge(root, s, text)) {
                out.push_back(m.uid);
            }
        }
        return out;
    }

    std::vector<Msg> mailbox() {
        d::DateTime oct5{1791190800, 120};   // 2026-10-05 10:20 +02:00
        d::DateTime oct4_late{1791155400, -420};   // 2026-10-04 17:30 -07:00 (2026-10-05 00:30 UTC)
        return {
            {1, d::FlagSeen, {}, 100, oct5, 5,
             "From: Alice <alice@example.com>\r\nTo: bob@example.com\r\nSubject: Lunch\r\nDate: Mon, 5 Oct 2026 10:00:00 +0200\r\n\r\nShall we meet at noon?\r\n"},
            {2, d::FlagFlagged | d::FlagAnswered, {"$Work"}, 5000, oct4_late, 9,
             "From: =?UTF-8?Q?Pawe=C5=82?= <pawel@example.pl>\r\nSubject: =?UTF-8?B?WmHFvMOzxYLEhw==?=\r\nDate: Sun, 4 Oct 2026 17:30:00 -0700\r\n"
             "Content-Type: text/plain; charset=iso-8859-2\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\nG=EA=B6la ja=BC=F1\r\n"},
            {7, d::FlagDeleted, {}, 300, oct5, 12,
             "From: carol@example.org\r\nSubject: STRASSE\r\nX-Spam: yes\r\nContent-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\nContent-Type: text/plain\r\n\r\n"
             "straße\r\n--b\r\nContent-Type: application/zip\r\nContent-Transfer-Encoding: base64\r\n\r\nc2VjcmV0\r\n--b--\r\n"},
        };
    }
}

TEST(ImapSearch, FlagsNumbersSizes) {
    auto box = mailbox();
    EXPECT_EQ(run("ALL", box), (std::vector<uint32_t>{1, 2, 7}));
    EXPECT_EQ(run("SEEN", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("UNSEEN", box), (std::vector<uint32_t>{2, 7}));
    EXPECT_EQ(run("FLAGGED ANSWERED", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("DELETED", box), (std::vector<uint32_t>{7}));
    EXPECT_EQ(run("UNDELETED UNDRAFT", box), (std::vector<uint32_t>{1, 2}));
    EXPECT_EQ(run("KEYWORD $work", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("UNKEYWORD $Work", box), (std::vector<uint32_t>{1, 7}));
    EXPECT_EQ(run("KEYWORD \\Seen", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("LARGER 200", box), (std::vector<uint32_t>{2, 7}));
    EXPECT_EQ(run("SMALLER 300", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("2:*", box), (std::vector<uint32_t>{2, 7}));
    EXPECT_EQ(run("UID 2:6", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("UID *", box), (std::vector<uint32_t>{7}));
    EXPECT_EQ(run("$", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("UID $", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("MODSEQ 9", box), (std::vector<uint32_t>{2, 7}));
    EXPECT_EQ(run("MODSEQ \"/flags/\\\\draft\" all 10", box), (std::vector<uint32_t>{7}));
    EXPECT_EQ(run("NOT SEEN", box), (std::vector<uint32_t>{2, 7}));
    EXPECT_EQ(run("OR SEEN DELETED", box), (std::vector<uint32_t>{1, 7}));
    EXPECT_EQ(run("(OR SEEN DELETED) LARGER 150", box), (std::vector<uint32_t>{7}));
    EXPECT_EQ(run("OLDER 1000", box), (std::vector<uint32_t>{1, 2, 7}));   // "now" is 2033
    EXPECT_EQ(run("YOUNGER 1000", box), (std::vector<uint32_t>{}));
    EXPECT_EQ(run("YOUNGER 1000000000", box), (std::vector<uint32_t>{1, 2, 7}));
}

TEST(ImapSearch, DatesOfTheDay) {
    auto box = mailbox();
    // message 2 was received on the 4th in its own zone, the 5th in UTC
    EXPECT_EQ(run("ON 5-Oct-2026", box), (std::vector<uint32_t>{1, 7}));
    EXPECT_EQ(run("ON 4-Oct-2026", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("BEFORE 5-Oct-2026", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("SINCE 5-Oct-2026", box), (std::vector<uint32_t>{1, 7}));
    EXPECT_EQ(run("SINCE \"1-Jan-2027\"", box), (std::vector<uint32_t>{}));
    EXPECT_EQ(run("SENTON 4-Oct-2026", box), (std::vector<uint32_t>{2}));
    EXPECT_EQ(run("SENTSINCE 5-Oct-2026", box), (std::vector<uint32_t>{1}));   // 7 has no Date
    EXPECT_EQ(run("SENTBEFORE 5-Oct-2026", box), (std::vector<uint32_t>{2}));
}

TEST(ImapSearch, TextWithoutCase) {
    auto box = mailbox();
    EXPECT_EQ(run("FROM ALICE", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("FROM \"Paweł\"", box), (std::vector<uint32_t>{2}));   // the encoded word decoded
    EXPECT_EQ(run("SUBJECT żółć", box), (std::vector<uint32_t>{}));      // 8-bit as an atom does not read...
    EXPECT_EQ(run("SUBJECT \"ŻÓŁĆ\"", box), (std::vector<uint32_t>{2}));  // ...quoted, folded
    EXPECT_EQ(run("TO bob", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("HEADER X-Spam yes", box), (std::vector<uint32_t>{7}));
    EXPECT_EQ(run("HEADER X-Spam \"\"", box), (std::vector<uint32_t>{7}));   // any message with the field
    EXPECT_EQ(run("BODY noon", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("BODY \"gęśla\"", box), (std::vector<uint32_t>{2}));   // quoted-printable in ISO-8859-2
    EXPECT_EQ(run("BODY strasse", box), (std::vector<uint32_t>{7}));     // ß folds to ss
    EXPECT_EQ(run("BODY secret", box), (std::vector<uint32_t>{}));      // not in an attachment
    EXPECT_EQ(run("TEXT lunch", box), (std::vector<uint32_t>{1}));
    EXPECT_EQ(run("TEXT {4}\r\nnoon", box), (std::vector<uint32_t>{1}));   // a literal
    // CHARSET: the strings converted into UTF-8
    EXPECT_EQ(run("BODY \"g\xea\xb6la\"", box, nullptr, "iso-8859-2"), (std::vector<uint32_t>{2}));
}

// A key of one field (FROM, HEADER) decodes that field alone; TEXT reads
// every field, each decoded once for all the keys of the search: a FROM
// over a mailbox costs one decoded field a message (fix-net-regress: every
// field's value and name were decoded for one FROM, imap_search 1.46x)
TEST(ImapSearch, FieldsDecodedWhenReadAndOnce) {
    auto box = mailbox();
    auto judge = [](const char* keys, const Msg& m, std::unique_ptr<d::SearchText>& text) {
        d::SearchKey root;
        d::SearchParse sp;
        d::Lexer x(keys);
        std::string scratch;
        EXPECT_TRUE(d::parse_search_keys(x, root, sp, scratch, 0) && x.at_end());
        d::SearchMessage s;
        s.uid = m.uid;
        s.seq = s.largest_seq = 1;
        s.largest_uid = m.uid;
        s.keywords = &m.keywords;
        s.content = [&m]() -> const std::string* { return &m.content; };
        return d::judge(root, s, text);
    };
    // message 2: From (an encoded word), Subject, Date, Content-Type, Content-Transfer-Encoding
    std::unique_ptr<d::SearchText> text;
    EXPECT_TRUE(judge("FROM \"pawe\xc5\x82\"", box[1], text));
    ASSERT_TRUE(text);
    ASSERT_EQ(text->values.size(), size_t(5));
    ASSERT_TRUE(text->values[0]);
    EXPECT_EQ(text->values[0]->text, "Pawe\xc5\x82 <pawel@example.pl>");
    for (size_t i = 1; i < 5; ++i) {
        EXPECT_FALSE(text->values[i]) << i;
    }
    EXPECT_TRUE(text->names.empty());
    // a second key of the same message: the field kept, another one decoded
    EXPECT_FALSE(judge("FROM alice SUBJECT \"za\xc5\xbc\"", box[1], text));
    EXPECT_TRUE(judge("FROM pawel@ SUBJECT \"ZA\xc5\xbb\"", box[1], text));
    EXPECT_TRUE(text->values[0]);
    EXPECT_TRUE(text->values[1]);
    EXPECT_FALSE(text->values[2]);
    // TEXT that no field holds: every value and name read, each once
    EXPECT_TRUE(judge("TEXT \"g\xc4\x99\xc5\x9bla\"", box[1], text));
    ASSERT_EQ(text->names.size(), size_t(5));
    for (size_t i = 0; i < 5; ++i) {
        EXPECT_TRUE(text->values[i]) << i;
        EXPECT_TRUE(text->names[i]) << i;
    }
    EXPECT_EQ(text->names[4]->text, "Content-Transfer-Encoding");
    // a key that reads no field decodes none
    std::unique_ptr<d::SearchText> none;
    EXPECT_TRUE(judge("BODY noon", box[0], none));
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->values.empty());
    EXPECT_TRUE(none->names.empty());
}

TEST(ImapSearch, KeysThatDoNotRead) {
    auto box = mailbox();
    for (const char* k : {"", "FOO", "FROM", "LARGER x", "OR SEEN", "NOT", "(SEEN", "SEEN)", "ON 5-Octo-2026", "UID", "BEFORE 2026-10-05", "OLDER 0",
                          "KEYWORD", "HEADER X", "MODSEQ", "1:", "SEEN  UNSEEN"}) {
        bool parsed = true;
        run(k, box, &parsed);
        EXPECT_FALSE(parsed) << k;
    }
    // nesting past the bound
    std::string deep;
    for (int i = 0; i < 200; ++i) {
        deep += "NOT ";
    }
    deep += "SEEN";
    bool parsed = true;
    run(deep, box, &parsed);
    EXPECT_FALSE(parsed);
}

namespace {
    // The reference: a plain scan, both sides lowered (ASCII), the
    // definition of "a substring without regard to case"
    bool plain_in(std::string_view needle, std::string_view text) {
        auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        if (needle.size() > text.size()) {
            return false;
        }
        for (size_t at = 0; at + needle.size() <= text.size(); ++at) {
            size_t i = 0;
            while (i < needle.size() && low(needle[i]) == low(text[at + i])) {
                ++i;
            }
            if (i == needle.size()) {
                return true;
            }
        }
        return false;
    }

    // Both entries of a needle on an ASCII text: a view and a SearchString
    bool needle_in(const d::Needle& n, const std::string& text) {
        d::SearchString t{text};
        const bool a = n.in(std::string_view(text));
        const bool b = n.in(t);
        EXPECT_EQ(a, b) << text;
        return a;
    }

    struct Lcg {
        uint64_t s;
        uint32_t next(uint32_t bound) {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            return uint32_t((s >> 33) % bound);
        }
    };
}

// Boundaries of the two-way search: the empty needle (in every text, the
// empty one too), a needle longer than the text, a needle as long as it
TEST(ImapSearch, NeedleEmptyAndLonger) {
    d::Needle empty("");
    EXPECT_TRUE(needle_in(empty, ""));
    EXPECT_TRUE(needle_in(empty, "abc"));
    d::Needle abcd("abcd");
    EXPECT_FALSE(needle_in(abcd, ""));
    EXPECT_FALSE(needle_in(abcd, "abc"));
    EXPECT_FALSE(needle_in(abcd, "bcd"));
    EXPECT_TRUE(needle_in(abcd, "ABCD"));
    EXPECT_FALSE(needle_in(abcd, "ABCE"));
    const std::string longer(d::Needle::LastTableFrom + 10, 'q');
    d::Needle big(longer);   // with the table
    EXPECT_FALSE(needle_in(big, longer.substr(1)));
    EXPECT_TRUE(needle_in(big, longer));
    EXPECT_FALSE(needle_in(big, ""));
}

// Periodic needles, where the two-way search keeps what matched across a
// move by the period: runs of one byte, of two, a period with a different
// tail, below and above LastTableFrom
TEST(ImapSearch, NeedlePeriodic) {
    for (size_t reps : {size_t(1), size_t(3), size_t(50), size_t(200)}) {
        for (std::string root : {"a", "ab", "aab", "abaab", "abcabd"}) {
            std::string needle;
            for (size_t i = 0; i < reps; ++i) {
                needle += root;
            }
            d::Needle n(needle);
            std::string text = "x" + needle + root + "y";
            EXPECT_TRUE(needle_in(n, text)) << root << " x" << reps;
            text = needle.substr(0, needle.size() - 1) + "#" + needle.substr(1);   // every window one byte short
            EXPECT_EQ(needle_in(n, text), plain_in(needle, text)) << root << " x" << reps;
            std::string runs;   // the needle less one byte, again and again: matches of the right part, no occurrence
            for (int i = 0; i < 5; ++i) {
                runs += needle.substr(1) + "#";
            }
            EXPECT_EQ(needle_in(n, runs), plain_in(needle, runs)) << root << " x" << reps;
            EXPECT_FALSE(needle_in(n, runs)) << root << " x" << reps;
            std::string tail = needle + "z";   // the period broken at the end
            d::Needle t(tail);
            EXPECT_TRUE(needle_in(t, needle + needle + "z"));
            EXPECT_FALSE(needle_in(t, needle + needle + "y"));
        }
    }
}

// Case folding at every position: one letter of the text upper case (each
// place in turn), then one of the needle; '@' '[' '`' '{' (next to the
// letters in ASCII) never fold
TEST(ImapSearch, NeedleCaseAtEveryPosition) {
    for (size_t len : {size_t(12), d::Needle::LastTableFrom + 7}) {
        std::string needle;
        for (size_t i = 0; i < len; ++i) {
            needle += char('a' + (i * 7) % 26);
        }
        const std::string text = "--" + needle + "--";
        d::Needle n(needle);
        for (size_t i = 0; i < text.size(); ++i) {
            std::string t = text;
            t[i] = char(t[i] >= 'a' && t[i] <= 'z' ? t[i] - 32 : t[i]);
            EXPECT_TRUE(needle_in(n, t)) << len << " at " << i;
        }
        for (size_t i = 0; i < needle.size(); ++i) {
            std::string up = needle;
            up[i] = char(up[i] - 32);
            d::Needle u(up);
            EXPECT_TRUE(needle_in(u, text)) << len << " at " << i;
            std::string other = text;
            other[2 + i] = '@';
            EXPECT_FALSE(needle_in(u, other)) << len << " at " << i;
        }
    }
    EXPECT_FALSE(needle_in(d::Needle("@"), "`"));
    EXPECT_FALSE(needle_in(d::Needle("["), "{"));
    EXPECT_FALSE(needle_in(d::Needle("`"), "@"));
    EXPECT_FALSE(needle_in(d::Needle("{"), "["));
    EXPECT_TRUE(needle_in(d::Needle("\xE2\x84\xAA" "elvin"), "LORD KELVIN"));   // the Kelvin sign folds to k
}

// The needle at every place of texts of 0 to 70 bytes (the vector scan's
// 16-byte steps, its tail, the last window), in either case; the bytes
// next to the letters ('@' '[' '`' '{') in long texts never fold
TEST(ImapSearch, NeedleAtEveryPlace) {
    for (std::string needle : std::vector<std::string>{"a", "Q", "ab", "xY", "abc", "~a", "a~", "carol", std::string(d::Needle::LastTableFrom + 3, 'k') + "z"}) {
        d::Needle n(needle);
        std::string up = needle;
        for (auto& c : up) {
            c = char(c >= 'a' && c <= 'z' ? c - 32 : c >= 'A' && c <= 'Z' ? c + 32 : c);
        }
        for (size_t len = 0; len <= 70; ++len) {
            const std::string filler(len, '.');
            EXPECT_FALSE(needle_in(n, filler)) << needle << " " << len;
            for (size_t at = 0; at <= len; ++at) {
                const std::string text = filler.substr(0, at) + (at % 2 ? up : needle) + filler.substr(at);
                ASSERT_TRUE(needle_in(n, text)) << needle << " at " << at << " of " << len;
            }
        }
    }
    const std::string pairs[][2] = {{"@", "`"}, {"[", "{"}, {"`", "@"}, {"{", "["}, {"]", "}"}, {"^", "~"}};
    for (const auto& p : pairs) {
        const std::string text = std::string(40, p[1][0]);
        EXPECT_FALSE(needle_in(d::Needle(p[0]), text)) << p[0];
        EXPECT_FALSE(needle_in(d::Needle(p[0] + p[0]), text)) << p[0];
        EXPECT_TRUE(needle_in(d::Needle(p[0] + p[0]), text + p[0] + p[0])) << p[0];
    }
}

// Against the plain scan on small alphabets (where periods and partial
// matches abound), needles of 1 to 12 bytes and on both sides of
// LastTableFrom, texts made of copies of the needle with bytes changed
TEST(ImapSearch, NeedleAgainstPlainScan) {
    Lcg r{12345};
    const std::string alphabets[] = {"ab", "abc", "aB", "aAbB#"};
    size_t found = 0;
    size_t trials = 0;
    for (const std::string& abc : alphabets) {
        for (size_t m : {size_t(1), size_t(2), size_t(3), size_t(5), size_t(8), size_t(12), d::Needle::LastTableFrom - 1, d::Needle::LastTableFrom,
                         d::Needle::LastTableFrom + 41}) {
            for (int k = 0; k < 40; ++k) {
                std::string needle;
                const size_t root = 1 + r.next(uint32_t(m < 6 ? m : 6));   // a short root: often periodic
                for (size_t i = 0; i < m; ++i) {
                    needle += i < root || r.next(8) == 0 ? abc[r.next(uint32_t(abc.size()))] : needle[i - root];
                }
                std::string text;
                const size_t pieces = 1 + r.next(4);
                for (size_t p = 0; p < pieces; ++p) {
                    text += needle.substr(r.next(uint32_t(m)));
                    for (size_t c = r.next(3); c > 0; --c) {
                        text[r.next(uint32_t(text.size()))] = abc[r.next(uint32_t(abc.size()))];
                    }
                    for (size_t c = r.next(3); c > 0; --c) {
                        text += abc[r.next(uint32_t(abc.size()))];
                    }
                }
                d::Needle n(needle);
                const bool want = plain_in(needle, text);
                EXPECT_EQ(needle_in(n, text), want) << "needle " << needle << " text " << text;
                found += want;
                ++trials;
            }
        }
    }
    EXPECT_GT(found, trials / 10);   // the texts do hold the needles often enough to test both answers
    EXPECT_LT(found, trials - trials / 10);
}

TEST(ImapSort, BaseSubject) {
    // RFC 5256 §2.1
    EXPECT_EQ(d::base_subject("Re: test"), "test");
    EXPECT_EQ(d::base_subject("re:re: RE: Re: test"), "test");
    EXPECT_EQ(d::base_subject("Fwd: test (fwd)"), "test");
    EXPECT_EQ(d::base_subject("[fwd: test]"), "test");
    EXPECT_EQ(d::base_subject("Re: [list] test"), "test");
    EXPECT_EQ(d::base_subject("[list] Re: test"), "test");
    EXPECT_EQ(d::base_subject("Re[2]: test"), "test");
    EXPECT_EQ(d::base_subject("  spaced   out  "), "spaced out");
    EXPECT_EQ(d::base_subject("[only a blob]"), "[only a blob]");
    EXPECT_EQ(d::base_subject("=?UTF-8?Q?Re=3A_caf=C3=A9?="), "café");
    bool reply = false;
    d::base_subject("Re: x", &reply);
    EXPECT_TRUE(reply);
    d::base_subject("x", &reply);
    EXPECT_FALSE(reply);
}

TEST(ImapSort, Keys) {
    std::vector<d::SortKey> keys;
    d::Lexer x("(REVERSE ARRIVAL SUBJECT)");
    ASSERT_TRUE(d::parse_sort_keys(x, keys));
    ASSERT_EQ(keys.size(), 2u);
    EXPECT_TRUE(keys[0].reverse);
    EXPECT_FALSE(keys[1].reverse);
    for (const char* bad : {"()", "(REVERSE)", "(REVERSE REVERSE DATE)", "(COLOR)", "DATE"}) {
        std::vector<d::SortKey> k;
        d::Lexer y(bad);
        EXPECT_FALSE(d::parse_sort_keys(y, k)) << bad;
    }
    // sorting the mailbox
    auto box = mailbox();
    std::vector<d::SortInfo> infos;
    for (const auto& m : box) {
        infos.push_back(d::sort_info(m.content, m.date));
    }
    std::vector<d::SortItem> items;
    for (size_t i = 0; i < box.size(); ++i) {
        items.push_back(d::SortItem{uint32_t(i + 1), box[i].uid, box[i].size, box[i].date, &infos[i]});
    }
    std::vector<d::SortKey> by_from = {{d::SortKey::Kind::from, false}};
    d::sort_items(items, by_from);
    EXPECT_EQ(items[0].uid, 1u);   // alice, carol, pawel
    EXPECT_EQ(items[2].uid, 2u);
    std::vector<d::SortKey> by_size = {{d::SortKey::Kind::size, true}};
    d::sort_items(items, by_size);
    EXPECT_EQ(items[0].uid, 2u);
    std::vector<d::SortKey> by_date = {{d::SortKey::Kind::date, false}};
    d::sort_items(items, by_date);
    EXPECT_EQ(items[0].uid, 2u);   // 00:30 UTC, then 08:00 UTC, then 7's internal date (no Date)
    EXPECT_EQ(items[2].uid, 7u);
}

TEST(ImapThread, OrderedSubjectAndReferences) {
    // a thread of replies and an unrelated message
    const std::vector<std::string> texts = {
        "Message-ID: <a@x>\r\nSubject: plan\r\nDate: Mon, 5 Oct 2026 10:00:00 +0000\r\n\r\n",
        "Message-ID: <b@x>\r\nIn-Reply-To: <a@x>\r\nSubject: Re: plan\r\nDate: Mon, 5 Oct 2026 11:00:00 +0000\r\n\r\n",
        "Message-ID: <c@x>\r\nSubject: other\r\nDate: Mon, 5 Oct 2026 10:30:00 +0000\r\n\r\n",
        "Message-ID: <d@x>\r\nReferences: <a@x> <b@x>\r\nSubject: Re: plan\r\nDate: Mon, 5 Oct 2026 12:00:00 +0000\r\n\r\n",
        "Message-ID: <e@x>\r\nReferences: <missing@x>\r\nSubject: Re: lost\r\nDate: Mon, 5 Oct 2026 13:00:00 +0000\r\n\r\n",
    };
    std::vector<d::SortInfo> infos;
    for (const auto& t : texts) {
        infos.push_back(d::sort_info(t, d::DateTime{}));
    }
    std::vector<d::SortItem> items;
    for (size_t i = 0; i < texts.size(); ++i) {
        items.push_back(d::SortItem{uint32_t(i + 1), uint32_t(10 + i), 0, d::DateTime{}, &infos[i]});
    }
    auto refs = d::thread_references(items);
    std::string out;
    for (const auto& r : refs) {
        d::put_thread(out, *r, items, true);
    }
    EXPECT_EQ(out, "(10 11 13)(12)(14)");
    auto ordered = d::thread_ordered_subject(items);
    std::string out2;
    for (const auto& r : ordered) {
        d::put_thread(out2, *r, items, false);
    }
    EXPECT_EQ(out2, "(1 (2)(4))(3)(5)");
    // the client reads what the server writes
    std::string line = "* THREAD " + out;
    d::Response resp;
    ASSERT_TRUE(d::parse_response(line, resp));
    d::Lexer x(std::string_view(line).substr(resp.data_at));
    sgcl::vector<imap::thread> t;
    ASSERT_TRUE(d::parse_threads(x, t));
    ASSERT_EQ(t.size(), 3u);
    EXPECT_EQ(t[0].children[0].children[0].uid, 13u);
}

TEST(ImapThread, CyclesInReferencesDoNotLoop) {
    const std::vector<std::string> texts = {
        "Message-ID: <a@x>\r\nReferences: <b@x>\r\nSubject: s\r\n\r\n",
        "Message-ID: <b@x>\r\nReferences: <a@x>\r\nSubject: s\r\n\r\n",
        "Message-ID: <a@x>\r\nSubject: duplicate id\r\n\r\n",
        "Subject: no id\r\n\r\n",
    };
    std::vector<d::SortInfo> infos;
    for (const auto& t : texts) {
        infos.push_back(d::sort_info(t, d::DateTime{}));
    }
    std::vector<d::SortItem> items;
    for (size_t i = 0; i < texts.size(); ++i) {
        items.push_back(d::SortItem{uint32_t(i + 1), uint32_t(i + 1), 0, d::DateTime{}, &infos[i]});
    }
    auto refs = d::thread_references(items);
    std::string out;
    for (const auto& r : refs) {
        d::put_thread(out, *r, items, true);
    }
    // every message once
    for (char c : std::string("1234")) {
        EXPECT_EQ(std::count(out.begin(), out.end(), c), 1) << out;
    }
}
