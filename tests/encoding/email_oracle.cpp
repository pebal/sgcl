//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::email against two oracles: Python 3's email package
// (email_oracle/oracle.py) and Go's net/mail, mime, mime/multipart and
// mime/quotedprintable (go_mail/main.go). Each reads the messages built
// here and must take out of them what was put in; each builds messages of
// its own, which must read here as it reads them. A summary is the subject,
// the addresses, the date, the Message-ID, the text and HTML bodies and the
// attachments with their sizes and FNV-1a hashes. Then write_to over a
// stream that fails after part of the message, what it left read by
// Python's email package.
#include <tests/encoding/common.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>
#endif

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    std::string s(const sgcl::string& t) {
        return std::string(t.as_string_view());
    }

    std::string run(const std::string& cmd) {
        std::string out;
        FILE* p = popen(cmd.c_str(), "r");
        if (!p) {
            return out;
        }
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, p)) > 0) {
            out.append(buf, n);
        }
        pclose(p);
        return out;
    }

    bool have(const char* tool) {
        return std::system((std::string("command -v ") + tool + " > /dev/null 2>&1").c_str()) == 0;
    }

    std::filesystem::path work() {
        auto d = sgcl_test::temp_root() / "sgcl_email_oracle";
        std::filesystem::create_directories(d);
        return d;
    }

    const std::string& go_mail() {
        static std::string path = [] {
            if (!have("go")) {
                return std::string();
            }
            auto out = work() / "go_mail";
            auto cmd = "go build -o '" + out.string() + "' '" + (source_root() / "tests/encoding/go_mail/main.go").string() + "' 2>&1";
            return std::system(cmd.c_str()) == 0 ? out.string() : std::string();
        }();
        return path;
    }

    std::string lf(std::string t) {
        std::string out;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '\r' && i + 1 < t.size() && t[i + 1] == '\n') {
                continue;
            }
            out += t[i];
        }
        return out;
    }

    std::string hash(const sgcl::vector<byte>& v) {
        char b[17];
        std::snprintf(b, sizeof b, "%016llx", (unsigned long long)fnv(std::string_view(reinterpret_cast<const char*>(v.data()), v.size())));
        return b;
    }

    std::string addr_list(const sgcl::vector<email::address>& list) {
        std::string out;
        for (auto& a : list) {
            out += "[" + s(a.name()) + "|" + s(a.addr()) + "]";
        }
        return out;
    }

    std::string addr_list(const json& list) {
        std::string out;
        for (size_t i = 0; i < list.size(); ++i) {
            out += "[" + s(list[i][0].as_string()) + "|" + s(list[i][1].as_string()) + "]";
        }
        return out;
    }

    // What the oracle took out of a message, against what this library takes
    void same(const json& theirs, const email& ours, const std::string& what, bool attachments = true) {
        SCOPED_TRACE(what);
        EXPECT_EQ(s(theirs["subject"].as_string()), s(ours.subject()));
        sgcl::vector<email::address> from;
        if (ours.from()) {
            from.push_back(*ours.from());
        }
        EXPECT_EQ(addr_list(theirs["from"]), addr_list(from));
        EXPECT_EQ(addr_list(theirs["to"]), addr_list(ours.to()));
        EXPECT_EQ(addr_list(theirs["cc"]), addr_list(ours.cc()));
        EXPECT_EQ(theirs["date"].as_int(0), ours.date() ? ours.date()->unix_seconds() : 0);
        EXPECT_EQ(s(theirs["message_id"].as_string()), s(ours.message_id()));
        EXPECT_EQ(lf(s(theirs["text"].as_string())), s(ours.text()));
        EXPECT_EQ(lf(s(theirs["html"].as_string())), s(ours.html()));
        if (!attachments) {
            return;
        }
        auto atts = ours.attachments();
        const json& t = theirs["attachments"];
        ASSERT_EQ(t.size(), atts.size());
        for (size_t i = 0; i < atts.size(); ++i) {
            EXPECT_EQ(s(t[i][0].as_string()), s(atts[i].filename()));
            EXPECT_EQ(s(t[i][1].as_string()), s(atts[i].content_type()));
            if (t[i][2].as_int(0) >= 0) {
                EXPECT_EQ(t[i][2].as_int(0), int64_t(atts[i].content().size()));
                EXPECT_EQ(s(t[i][3].as_string()), hash(atts[i].content()));
            }
        }
    }

    sgcl::vector<byte> vbytes(std::string_view t) {
        sgcl::vector<byte> v;
        for (char c : t) {
            v.push_back(byte(uint8_t(c)));
        }
        return v;
    }

    // The messages this library builds for the oracles to read
    sgcl::vector<email> ours() {
        sgcl::vector<email> out;
        {
            email m("Alice Example <alice@example.com>", {"Bob <bob@example.org>", "carol@example.net"}, "Plain ASCII", "Hello, Bob.\nA second line.\n");
            m.set_date(time::datetime::from_unix(1791203400, time::zone::utc()));
            m.set_message_id("one@example.com");
            out.push_back(m);
        }
        {
            email m("Łucja Żółć <lucja@example.pl>", {"\"Doe, John\" <john@example.com>"},
                    "Zażółć gęślą jaźń — the encoded subject goes on long enough to be folded twice or more, with words", "Treść: zażółć.\n");
            m.add_cc("Zoë <zoe@example.fr>");
            m.set_html("<p>Treść <b>po polsku</b></p>\n");
            m.set_date(time::datetime::from_unix(1791203400, time::zone::fixed(std::chrono::hours(2))));
            out.push_back(m);
        }
        {
            email m("sender@example.com", {"rcpt@example.com"}, "Attachments", "See the files.\n");
            auto big = input(300000);
            m.attach("data.bin", sgcl::vector<byte>(big.begin(), big.end()));
            m.attach("ąę notatka.txt", vbytes("zażółć\n"));
            m.attach("a very long file name that will need the continuations of RFC 2231 to fit — ąęść.pdf", vbytes("%PDF-1.4 fake"));
            m.attach("plain.csv", vbytes("a,b\r\n1,2\r\n"));
            out.push_back(m);
        }
        {
            email m("a@example.com", {"b@example.com"}, "Long lines", sgcl::string(std::string(1200, 'x') + "\n" + std::string(600, 'y') + " ą\n"));
            out.push_back(m);
        }
        {
            email m("a@example.com", {"b@example.com"}, "Dots and spaces", ".leading dot\n..two\ntrailing space \n\ttab\nFrom the start\n=equals=\n");
            out.push_back(m);
        }
        {
            email inner("inner@example.com", {"outer@example.com"}, "The forwarded one", "Inner body.\n");
            email m("a@example.com", {"b@example.com"}, "Forward", "Forwarding.\n");
            m.attach("fwd.eml", vbytes(s(inner.to_string())), "message/rfc822");
            out.push_back(m);
        }
        return out;
    }
}

TEST(EmailOracle_Tests, PythonReadsWhatWeWrite) {
    if (!have("python3")) {
        GTEST_SKIP() << "no python3";
    }
    auto dir = work() / "ours_py";
    std::filesystem::create_directories(dir);
    auto msgs = ours();
    std::string files;
    for (size_t i = 0; i < msgs.size(); ++i) {
        auto p = dir / (std::to_string(i) + ".eml");
        std::ofstream(p, std::ios::binary) << s(msgs[i].to_string());
        files += " '" + p.string() + "'";
    }
    auto out = run("python3 '" + (source_root() / "tests/encoding/email_oracle/oracle.py").string() + "' summary" + files);
    auto lines = sgcl::string(out).split('\n');
    size_t i = 0;
    for (auto& line : lines) {
        if (line.empty()) {
            continue;
        }
        ASSERT_LT(i, msgs.size());
        auto j = json::parse(sgcl::string(line));
        ASSERT_TRUE(j) << s(sgcl::string(line));
        auto back = email::parse(msgs[i].to_string());
        ASSERT_TRUE(back);
        same(*j, *back, "message " + std::to_string(i));
        ++i;
    }
    EXPECT_EQ(i, msgs.size());
}

TEST(EmailOracle_Tests, WeReadWhatPythonWrites) {
    if (!have("python3")) {
        GTEST_SKIP() << "no python3";
    }
    auto dir = work() / "py";
    std::filesystem::remove_all(dir);
    run("python3 '" + (source_root() / "tests/encoding/email_oracle/oracle.py").string() + "' build '" + dir.string() + "'");
    std::ifstream summary(dir / "summary.jsonl");
    std::string line;
    int i = 0;
    while (std::getline(summary, line)) {
        char name[16];
        std::snprintf(name, sizeof name, "%02d.eml", i);
        auto m = email::load(sgcl::string((dir / name).string()));
        ASSERT_TRUE(m) << name;
        auto j = json::parse(sgcl::string(line));
        ASSERT_TRUE(j);
        // Python lists a message/rfc822 attachment but not a related part's image
        same(*j, *m, name, true);
        ++i;
    }
    EXPECT_GE(i, 7);
}

TEST(EmailOracle_Tests, GoReadsWhatWeWrite) {
    if (go_mail().empty()) {
        GTEST_SKIP() << "no go";
    }
    auto dir = work() / "ours_go";
    std::filesystem::create_directories(dir);
    auto msgs = ours();
    std::string files;
    for (size_t i = 0; i < msgs.size(); ++i) {
        auto p = dir / (std::to_string(i) + ".eml");
        std::ofstream(p, std::ios::binary) << s(msgs[i].to_string());
        files += " '" + p.string() + "'";
    }
    auto out = run("'" + go_mail() + "' summary" + files);
    auto lines = sgcl::string(out).split('\n');
    size_t i = 0;
    for (auto& line : lines) {
        if (line.empty()) {
            continue;
        }
        auto j = json::parse(sgcl::string(line));
        ASSERT_TRUE(j) << s(sgcl::string(line));
        auto back = email::parse(msgs[i].to_string());
        ASSERT_TRUE(back);
        // Go's walk lists a message/rfc822 part by its name as any other
        same(*j, *back, "message " + std::to_string(i), i != 5);
        ++i;
    }
    EXPECT_EQ(i, msgs.size());
}

TEST(EmailOracle_Tests, WeReadWhatGoWrites) {
    if (go_mail().empty()) {
        GTEST_SKIP() << "no go";
    }
    auto dir = work() / "go";
    std::filesystem::remove_all(dir);
    run("'" + go_mail() + "' build '" + dir.string() + "'");
    std::ifstream summary(dir / "summary.jsonl");
    std::string line;
    int i = 0;
    while (std::getline(summary, line)) {
        char name[16];
        std::snprintf(name, sizeof name, "%02d.eml", i);
        auto m = email::load(sgcl::string((dir / name).string()));
        ASSERT_TRUE(m) << name;
        auto j = json::parse(sgcl::string(line));
        ASSERT_TRUE(j);
        same(*j, *m, name);
        ++i;
    }
    EXPECT_EQ(i, 3);
}

#if !defined(_WIN32)
namespace {
    // A multipart's boundary as its Content-Type names it, or empty
    std::string boundary_of(const std::string& text) {
        const size_t at = text.find("boundary=\"");
        if (at == std::string::npos) {
            return {};
        }
        const size_t end = text.find('"', at + 10);
        return end == std::string::npos ? std::string() : text.substr(at + 10, end - at - 10);
    }

    // A stream of the test's own that takes `room` bytes and then fails:
    // the write that passes the room keeps what fits and answers an error
    // that says how far it got (io::writer's contract, as Go's Write), and
    // every later write is counted and refused
    struct cut_sink {
        using families = sgcl::families<io::family::writer>;

        size_t room = 0;
        std::string got;
        bool failed = false;
        int after = 0;

        explicit cut_sink(size_t r) : room(r) {}

        sgcl::expected<size_t, io::error> write(sgcl::span<const byte> d) {
            if (failed) {
                ++after;
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "write", "cut"));
            }
            const size_t n = std::min(room, d.size());
            got.append(reinterpret_cast<const char*>(d.data()), n);
            room -= n;
            if (n < d.size()) {
                failed = true;
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "write", "cut", n));
            }
            return n;
        }
    };
}

// write_to over a stream that fails after part of the message (inventory
// 1273, encoding.22). write_to makes one write of to_string's text: the
// first error is returned, nothing is written after it, and the stream
// holds a prefix of the text. Python's email package reads that prefix as
// the format has it: a single-part message cut in its body is a whole
// message with a shorter body, no defect found (the inventory's reading,
// confirmed: the end of the data ends such a message, RFC 5322 has no end
// mark); a multipart cut before its first delimiter line is read as no
// multipart and one cut after it lacks its closing delimiter, each a
// defect Python names; the library's parse takes both, as its
// README says it takes a multipart without its closing delimiter, as the
// readers of mail do. write_to's page says nothing of what a failed write
// leaves: a sentence owed (the report). One query for every cut. Runs in
// about 0.2 s.
TEST(EmailOracle_Tests, WriteToAStreamThatFailsHalfWay) {
    const std::string python = enc_ref::first_of({"python3"});
    if (python.empty()) {
        GTEST_SKIP() << "no python3";
    }
    std::string body;
    for (int i = 0; i < 40; ++i) {
        body += "line " + std::to_string(i) + " of the body\n";
    }
    email single("a@x.test", {"b@x.test"}, "Cut", sgcl::string(body));
    email multi("a@x.test", {"b@x.test"}, "Cut multipart", sgcl::string(body));
    std::string blob;
    for (int i = 0; i < 3000; ++i) {
        blob += char(i * 7 + i / 13);
    }
    multi.attach("data.bin", sgcl::span<const byte>(reinterpret_cast<const byte*>(blob.data()), blob.size()), "application/octet-stream");
    struct cut {
        const char* message;
        bool multipart;
        size_t at;
        std::string full;
        std::string got;   // what the stream kept
    };
    std::vector<cut> cuts;
    for (bool m : {false, true}) {
        const std::string full = s((m ? multi : single).to_string());
        const size_t head = full.find("\r\n\r\n") + 4;
        for (size_t at : {size_t(0), size_t(10), head - 2, head, head + 7, head + (full.size() - head) / 2, full.size() - 1}) {
            cuts.push_back({m ? "multipart" : "single part", m, at, full});
        }
    }
    sgcl_test::TempDir dir("email-cut");
    std::string files;
    for (size_t i = 0; i < cuts.size(); ++i) {
        cut& c = cuts[i];
        sgcl::tracked_ptr<cut_sink> sink = sgcl::make_tracked<cut_sink>(c.at);
        auto r = (c.multipart ? multi : single).write_to(io::writer(sink));
        ASSERT_FALSE(r) << c.message << " at " << c.at;
        EXPECT_EQ(r.error().code(), std::make_error_code(std::errc::io_error));
        EXPECT_EQ(r.error().count(), c.at) << "the error says how far it got";
        EXPECT_EQ(sink->after, 0) << "nothing written after the failure";
        // every write draws its multipart's boundary anew: the whole text
        // is held against the cut one under the cut one's boundary
        const std::string drawn = boundary_of(sink->got);
        const std::string earlier = boundary_of(c.full);
        if (!drawn.empty()) {
            ASSERT_EQ(drawn.size(), earlier.size());
            for (size_t at = c.full.find(earlier); at != std::string::npos; at = c.full.find(earlier, at + drawn.size())) {
                c.full.replace(at, earlier.size(), drawn);
            }
        }
        ASSERT_EQ(sink->got, c.full.substr(0, c.at)) << "a prefix of the text";
        c.got = sink->got;
        const std::string f = (dir.path() / ("cut" + std::to_string(i) + ".eml")).string();
        enc_ref::put(f, sink->got);
        files += " " + enc_ref::q(f);
    }
    // the whole text, the control: what the cut forms are held against
    {
        sgcl::tracked_ptr<cut_sink> sink = sgcl::make_tracked<cut_sink>(SIZE_MAX);
        ASSERT_TRUE(single.write_to(io::writer(sink)));
        EXPECT_EQ(sink->got, cuts.front().full);
    }
    enc_ref::runs runs("email prefixes by Python's email");
    auto res = runs(python + " -I " + enc_ref::q(enc_ref::source("tests/encoding/email_oracle/oracle.py")) + " cut" + files, 60);
    ASSERT_EQ(res.status, 0) << res.err;
    std::istringstream in(res.out);
    std::string line;
    size_t i = 0;
    for (; std::getline(in, line); ++i) {
        ASSERT_LT(i, cuts.size());
        const cut& c = cuts[i];
        auto j = json::parse(sgcl::string(line));
        ASSERT_TRUE(j) << line;
        const size_t head = c.full.find("\r\n\r\n") + 4;
        const std::string& prefix = c.got;
        const bool multipart = (*j)["multipart"].as_bool().value_or(false);
        const size_t defects = (*j)["defects"].size();
        SCOPED_TRACE(std::string(c.message) + " cut at " + std::to_string(c.at) + ": " + line);
        if (!c.multipart && c.at >= head) {
            // a whole message, its body the bytes that arrived
            EXPECT_FALSE(multipart);
            EXPECT_EQ(defects, 0u);
            EXPECT_EQ(s((*j)["subject"].as_string()), "Cut");
            EXPECT_EQ(lf(s((*j)["text"].as_string())), lf(prefix.substr(head)));
        }
        if (c.multipart && c.at >= head) {
            // RFC 2046 5.1.1: a body without its first delimiter line holds
            // no part, which Python reads as no multipart, a defect named;
            // one with it and without the close delimiter holds the parts
            // that arrived, its own defect named; with the close delimiter
            // whole, a multipart (its CRLF after "--" is not needed)
            const std::string b = boundary_of(prefix);
            const bool opened = prefix.find("--" + b + "\r\n", head - 2) != std::string::npos;
            const bool closed = prefix.find("--" + b + "--", head - 2) != std::string::npos;
            EXPECT_EQ(multipart, opened);
            if (!opened) {
                EXPECT_NE(line.find("StartBoundaryNotFoundDefect"), std::string::npos);
            } else if (!closed) {
                EXPECT_NE(line.find("CloseBoundaryNotFoundDefect"), std::string::npos);
            } else {
                EXPECT_EQ(defects, 0u);
            }
        }
        // the library reads it as the readers of mail do: whole
        auto own = email::parse(sgcl::string(prefix));
        if (c.at >= head) {
            ASSERT_TRUE(own) << own.error().message();
            if (!c.multipart) {
                // a cut between CR and LF leaves a bare CR at the body's end,
                // which RFC 5322 2.3 does not allow: the library reads it as
                // the line's end, Python keeps it; the rest equal
                std::string want = lf(prefix.substr(head));
                if (!want.empty() && want.back() == '\r') {
                    want.back() = '\n';
                }
                EXPECT_EQ(lf(s(own->text())), want);
            }
        }
    }
    EXPECT_EQ(i, cuts.size());
}
#endif
