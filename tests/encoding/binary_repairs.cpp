//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The repairs of the audit of the binary encodings (DESIGN 540, package P13,
// .agent/review-code-encoding-binary.md): each test fails on the code before
// them. A binary plist's shared containers read once and bounded; a mail's
// head safe from a program's CR and LF, read in linear time, written in lines
// of 998 at most; CBOR's and MessagePack's maps hashed with the per-process
// key and compared by hashes; the reads of a stream bounded by max_size; a
// recurrence and a calendar's zones within a budget of work; protobuf's map
// entries as protoc writes them, packed runs read without a copy per element,
// ProtoJSON's ranges and duplicates; DER's SET orders; the URN prefix in any
// case; deep_equal's tentative matches taken back.
#include <tests/encoding/common.h>
#include <tests/common/temp_dir.h>
#include <tests/common/linearity.h>
#include <tests/encoding/document_values.h>

#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <vector>

using namespace sgcl::encoding;
using namespace enc_test;
namespace stime = sgcl::time;

namespace {
    template<class F>
    double seconds_of(F&& f) {
        const auto start = std::chrono::steady_clock::now();
        f();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    // The process's peak resident memory in bytes (macOS reports bytes,
    // Linux kilobytes). A rise of it past a bound is what a test of
    // memory amplification sees; a peak earlier tests reached hides it
    size_t peak_rss() {
        rusage u{};
        getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
        return size_t(u.ru_maxrss);
#else
        return size_t(u.ru_maxrss) * 1024;
#endif
    }

    // Whether this run is a child measuring one test's work (below)
    bool measuring() {
        return std::getenv("SGCL_TEST_MEASURE_RSS") != nullptr;
    }

    // The peak resident memory of this process's own image, for a child:
    // Linux keeps ru_maxrss across fork and exec (the parent's peak would
    // come with it), its VmHWM is the new image's; macOS's ru_maxrss is
    // the new task's
    size_t own_peak() {
#if defined(__linux__)
        if (FILE* f = std::fopen("/proc/self/status", "r")) {
            char line[256];
            size_t kb = 0;
            while (std::fgets(line, sizeof line, f)) {
                if (std::strncmp(line, "VmHWM:", 6) == 0) {
                    kb = size_t(std::strtoull(line + 6, nullptr, 10));
                }
            }
            std::fclose(f);
            return kb * 1024;
        }
#endif
        return peak_rss();
    }

    // The rise of the peak resident memory one test's work makes, measured
    // in a child process of this program that runs only that test: the
    // peak of this process is the highest of every test before it, and a
    // rise under it shows nothing. The test `name` does the work and
    // prints "rise=<bytes>" when measuring() (and nothing otherwise);
    // SIZE_MAX when the child printed none
    size_t child_peak_rise(const char* name) {
        const std::vector<std::string> argv = ::testing::internal::GetArgvs();
        std::string self;   // the path in single quotes, a quote in it as '\''
        for (char c : argv[0]) {
            self += c == '\'' ? std::string("'\\''") : std::string(1, c);
        }
        const std::string cmd = "env -u GTEST_SHARD_INDEX -u GTEST_TOTAL_SHARDS -u GTEST_OUTPUT SGCL_TEST_MEASURE_RSS=1 '" + self +
                                "' --gtest_filter=BinaryRepairs." + name + " 2>/dev/null";
        FILE* p = ::popen(cmd.c_str(), "r");
        if (!p) {
            return SIZE_MAX;
        }
        size_t rise = SIZE_MAX;
        char line[512];
        while (std::fgets(line, sizeof line, p)) {
            std::string_view l(line);
            if (l.substr(0, 5) == "rise=") {
                rise = size_t(std::strtoull(line + 5, nullptr, 10));
            }
        }
        ::pclose(p);
        return rise;
    }

    // A file of this process in the temporary directory, removed with the object
    struct temp_file {
        std::string path;

        explicit temp_file(const char* name)
        : path((sgcl_test::temp_root() / (std::string("sgcl_p13_") + std::to_string(::getpid()) + "_" + name)).string()) {
        }

        ~temp_file() {
            std::error_code ec;
            std::filesystem::remove(path, ec);
        }
    };

    std::string hex_of(sgcl::span<const byte> b) {
        static constexpr char d[] = "0123456789abcdef";
        std::string s;
        for (auto c : b) {
            s += d[uint8_t(c) >> 4];
            s += d[uint8_t(c) & 15];
        }
        return s;
    }

    sgcl::vector<byte> bytes_view(const std::string& s) {
        return sgcl::vector<byte>(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    // A stream of `total` bytes of 'A', counting what it hands out
    class counted final : public sgcl::io::mixin::reader<counted> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        explicit counted(size_t total) : _left(total) {}

        expected<size_t, sgcl::io::error> read(sgcl::span<byte> out) {
            const size_t k = std::min(out.size(), _left);
            std::memset(out.data(), 'A', k);
            _left -= k;
            handed += k;
            return k;
        }

        sgcl::async::task<expected<size_t, sgcl::io::error>> async_read(sgcl::slice<byte> out) {
            co_return read(out);
        }

        size_t handed = 0;

    private:
        size_t _left;
    };

    email::limits wide_limits() {
        email::limits l;
        l.max_header_bytes = size_t(1) << 30;
        return l;
    }
}

// ---------------------------------------------------------------- plist

namespace {
    // A binary property list of n objects: object i an array holding
    // object i + 1 twice, the last an integer. Its tree has 2^(n-1) leaves
    std::string plist_bomb(size_t n) {
        std::string b = "bplist00";
        std::vector<size_t> offsets;
        for (size_t i = 0; i + 1 < n; ++i) {
            offsets.push_back(b.size());
            b += char(0xA2);
            b += char(i + 1);
            b += char(i + 1);
        }
        offsets.push_back(b.size());
        b += char(0x10);
        b += char(0x01);
        const size_t table = b.size();
        for (size_t o : offsets) {
            b += char(o);
        }
        b.append(6, '\0');
        b += char(1);   // offset size
        b += char(1);   // reference size
        auto be8 = [&](uint64_t v) {
            for (int k = 7; k >= 0; --k) {
                b += char(v >> (8 * k));
            }
        };
        be8(n);
        be8(0);
        be8(table);
        return b;
    }
}

TEST(BinaryRepairs, PlistSharedContainersReadOnceAndBounded) {
    // 20 levels: a million leaves read one by one before; now refused at
    // once, past four values a byte of the input
    const std::string bomb = plist_bomb(20);
    expected<plist, plist::error> r = plist::parse(bytes_view(bomb));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), errc::limit_exceeded);
    // "at once" as growth, not against the clock (RULES, tests under
    // load): 10 levels and 20 refused alike, about twice the bytes; the
    // tree read before grows 1024 times (2^9 leaves -> 2^19). Times under
    // 0.1 ms count as 0.1 ms: a refusal takes microseconds, 2^19 leaves tens of ms
    EXPECT_LINEAR([](size_t levels) { return plist_bomb(levels); },
                  [](const std::string& b) { return plist::parse(bytes_view(b)).has_value(); },
                  linearity::Options{.n = 10, .factor = 2, .max_ratio = 4, .max_n = 20, .resolution = 1e-4});

    // a container held twice, as plistlib writes one object it holds twice:
    // read, shared, and written back once
    std::string b = "bplist00";
    b += "\xA2\x01\x01";        // 0: [1, 1]
    b += "\xA3\x02\x03\x04";    // 1: [2, 3, 4]
    b += "\x10\x07\x10\x08\x10\x09";   // 2, 3, 4: 7, 8, 9
    const size_t table = b.size();
    for (int o : {8, 11, 15, 17, 19}) {
        b += char(o);
    }
    b.append(6, '\0');
    b += char(1);
    b += char(1);
    for (uint64_t v : {uint64_t(5), uint64_t(0), uint64_t(table)}) {
        for (int k = 7; k >= 0; --k) {
            b += char(v >> (8 * k));
        }
    }
    auto shared = plist::parse(bytes_view(b));
    ASSERT_TRUE(shared.has_value()) << shared.error().message().as_string_view();
    ASSERT_EQ(shared->size(), 2u);
    EXPECT_EQ((*shared)[0], (*shared)[1]);
    EXPECT_EQ(*exact_int((*shared)[1][2]), 9);
    const sgcl::vector<byte> written = shared->to_binary();
    auto again = plist::parse(written);
    ASSERT_TRUE(again.has_value());
    EXPECT_EQ(*again, *shared);
    // the shared array written once: two arrays and three integers
    EXPECT_LE(written.size(), b.size());
    auto xml = plist::parse(shared->to_xml());
    ASSERT_TRUE(xml.has_value());
    EXPECT_EQ(*xml, *shared);
}

TEST(BinaryRepairs, PlistControlCharactersHaveNoXmlForm) {
    const plist p(sgcl::string("a\x01" "b"));
    EXPECT_THROW((void)p.to_xml(), std::invalid_argument);
    const plist key = plist::dictionary({plist::member{sgcl::string("k\x02"), plist(1)}});
    EXPECT_THROW((void)key.to_xml(), std::invalid_argument);
    // tab, line feed and carriage return are text XML holds
    const plist fine(sgcl::string("a\tb\nc\rd"));
    auto back = plist::parse(fine.to_xml());
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, fine);
    // the binary form holds any string
    const sgcl::vector<byte> binary = p.to_binary();
    auto bin = plist::parse(binary);
    ASSERT_TRUE(bin.has_value());
    EXPECT_EQ(*bin, p);
    // save in the XML form: an error, not a file that does not read back
    const temp_file file("control.plist");
    const sgcl::string path(file.path);
    auto saved = p.save(path);
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error().code(), errc::unsupported_value);
    EXPECT_TRUE(p.save(path, plist::format::binary).has_value());
}

TEST(BinaryRepairs, PlistDateDayWithinItsMonth) {
    auto doc = [](const char* date) {
        return sgcl::string(std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?><plist version=\"1.0\"><date>") + date + "</date></plist>");
    };
    auto bad = plist::parse(doc("2024-02-31T00:00:00Z"));
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().code(), errc::syntax);
    EXPECT_FALSE(plist::parse(doc("2023-02-29T00:00:00Z")).has_value());
    EXPECT_FALSE(plist::parse(doc("2024-04-31T00:00:00Z")).has_value());
    EXPECT_TRUE(plist::parse(doc("2024-02-29T00:00:00Z")).has_value());   // a leap year
    EXPECT_TRUE(plist::parse(doc("2024-12-31T23:59:59Z")).has_value());
}

TEST(BinaryRepairs, PlistLargeDictionariesCompareInLinearTime) {
    auto gen = [](size_t n) {
        std::string a = "<plist><dict>", b = "<plist><dict>";
        for (size_t i = 0; i < n; ++i) {
            a += "<key>k" + std::to_string(i) + "</key><integer>" + std::to_string(i) + "</integer>";
            const size_t j = n - 1 - i;
            b += "<key>k" + std::to_string(j) + "</key><integer>" + std::to_string(j) + "</integer>";
        }
        a += "</dict></plist>";
        b += "</dict></plist>";
        // the two in one plist on the stack (handles never in a std::pair)
        return plist::array({*plist::parse(sgcl::string(a)), *plist::parse(sgcl::string(b))});
    };
    auto small = gen(100);
    EXPECT_EQ(small[size_t(0)], small[size_t(1)]);
    EXPECT_LINEAR(gen, [](const plist& p) { return p[size_t(0)] == p[size_t(1)]; }, linearity::Options{.n = 1000, .max_n = 1 << 18});
}

namespace {
    // A binary property list of the objects given, each its bytes with its
    // references as indexes; references and offsets of 2 and 4 bytes
    struct bplist_object {
        uint8_t marker;                 // 0xA0 an array, 0x10 an integer of one byte
        std::vector<uint16_t> refs;     // an array's elements
        uint8_t value = 0;              // an integer's
    };

    std::string bplist_of(const std::vector<bplist_object>& objects, size_t top) {
        std::string b = "bplist00";
        std::vector<uint32_t> offsets;
        for (const auto& o : objects) {
            offsets.push_back(uint32_t(b.size()));
            if (o.marker == 0x10) {
                b += char(0x10);
                b += char(o.value);
                continue;
            }
            if (o.refs.size() < 15) {
                b += char(0xA0 | o.refs.size());
            } else {
                b += char(0xAF);
                b += char(0x11);   // a length of two bytes
                b += char(o.refs.size() >> 8);
                b += char(o.refs.size());
            }
            for (uint16_t r : o.refs) {
                b += char(r >> 8);
                b += char(r);
            }
        }
        const size_t table = b.size();
        for (uint32_t o : offsets) {
            for (int k = 3; k >= 0; --k) {
                b += char(o >> (8 * k));
            }
        }
        b.append(6, '\0');
        b += char(4);   // offset size
        b += char(2);   // reference size
        for (uint64_t v : {uint64_t(objects.size()), uint64_t(top), uint64_t(table)}) {
            for (int k = 7; k >= 0; --k) {
                b += char(v >> (8 * k));
            }
        }
        return b;
    }

    // [X1, Y1]: X1 → … → Xa → 7 a chain of arrays of one, Y1 → … → Yb → X1
    // another ending in the first: X1 read at depth 1 and reached again
    // at depth b + 1, its leaf there at depth a + b + 1
    std::string bplist_two_chains(size_t a, size_t b) {
        std::vector<bplist_object> o;
        o.push_back({0xA0, {1, uint16_t(2 + a)}});                 // 0: the top
        for (size_t i = 0; i < a; ++i) {                            // 1 … a: X1 … Xa
            o.push_back({0xA0, {uint16_t(i + 2)}});
        }
        o.push_back({0x10, {}, 7});                                 // a + 1: the leaf
        for (size_t i = 0; i < b; ++i) {                            // a + 2 …: Y1 … Yb
            o.push_back({0xA0, {uint16_t(i + 1 < b ? a + 3 + i : 1)}});
        }
        return bplist_of(o, 0);
    }
}

TEST(BinaryRepairs, PlistSharedContainersKeepTheDepthLimit) {
    // a chain of 500 reached again from the bottom of another of 500: a
    // tree 1001 deep, read before as the memo returned X1 unchecked
    auto deep = plist::parse(bytes_view(bplist_two_chains(500, 500)));
    ASSERT_FALSE(deep.has_value());
    EXPECT_EQ(deep.error().code(), errc::depth_limit);
    // at the limit: the leaf at depth 512 is read, at 513 refused, as a
    // chain read fresh is
    auto at = plist::parse(bytes_view(bplist_two_chains(300, 211)));
    ASSERT_TRUE(at.has_value()) << at.error().message().as_string_view();
    plist y = (*at)[size_t(1)];
    for (int i = 0; i < 211; ++i) {
        y = y[size_t(0)];
    }
    EXPECT_EQ(y, (*at)[size_t(0)]);   // X1, shared
    auto past = plist::parse(bytes_view(bplist_two_chains(300, 212)));
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().code(), errc::depth_limit);
    // the chains the other way round: X1 read first at depth 1 either way
    auto other = plist::parse(bytes_view(bplist_two_chains(211, 300)));
    ASSERT_TRUE(other.has_value());
    EXPECT_FALSE(plist::parse(bytes_view(bplist_two_chains(212, 300))).has_value());
}

TEST(BinaryRepairs, PlistSharedValueWrittenSoThatItReadsBack) {
    // one dictionary of 100 members held 100 times: 20 000 values in the
    // tree from a few KB written shared; read back past 4 values a byte
    // before, now written with copies
    sgcl::vector<plist::member> members;
    for (int i = 0; i < 100; ++i) {
        members.push_back(plist::member{sgcl::string("k" + std::to_string(i)), plist(i)});
    }
    const plist dict = plist::dictionary(members);
    sgcl::vector<plist> held;
    for (int i = 0; i < 100; ++i) {
        held.push_back(dict);
    }
    const plist p = plist::array(held);
    const sgcl::vector<byte> written = p.to_binary();
    auto back = plist::parse(written);
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_EQ(*back, p);
    // shared a little: still one object, written once
    const plist twice = plist::array({dict, dict});
    EXPECT_LT(twice.to_binary().size(), 2 * dict.to_binary().size());
    auto twice_back = plist::parse(twice.to_binary());
    ASSERT_TRUE(twice_back.has_value());
    EXPECT_EQ(*twice_back, twice);
    // a chain of arrays each holding the next twice: 2^23 values, past
    // what copies may hold (2^20): written shared at once (as plistlib
    // writes it); copies at every place before, 4 million objects
    auto chain_of = [](size_t levels) {
        plist chain = plist(1);
        for (size_t i = 0; i < levels; ++i) {
            chain = plist::array({chain, chain});
        }
        return chain;
    };
    const plist chain = chain_of(22);
    const sgcl::vector<byte> bomb = chain.to_binary();
    EXPECT_LT(bomb.size(), 1000u);
    // "at once" as growth: 11 levels and 22 written in about twice the
    // time; the copies before grow 2048 times (2^11 objects -> 2^22)
    EXPECT_LINEAR(chain_of, [](const plist& c) { return c.to_binary().size(); },
                  linearity::Options{.n = 11, .factor = 2, .max_ratio = 4, .max_n = 22, .resolution = 1e-4});
    auto refused = plist::parse(bomb);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), errc::limit_exceeded);
}

TEST(BinaryRepairs, PlistTextThatIsNoUtf8HasNoXmlForm) {
    const plist p(sgcl::string("a\xFF" "b"));
    EXPECT_THROW((void)p.to_xml(), std::invalid_argument);
    const plist key = plist::dictionary({plist::member{sgcl::string("k\xC3"), plist(1)}});
    EXPECT_THROW((void)key.to_xml(), std::invalid_argument);
    const temp_file file("utf8.plist");
    const sgcl::string path(file.path);
    auto saved = p.save(path);
    ASSERT_FALSE(saved.has_value());
    EXPECT_EQ(saved.error().code(), errc::unsupported_value);
    // UTF-8 past ASCII is text XML holds
    const plist fine(sgcl::string("za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87"));
    auto back = plist::parse(fine.to_xml());
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, fine);
}

// ---------------------------------------------------------------- email

TEST(BinaryRepairs, EmailRefusesLineBreaksInRawFields) {
    const std::vector<byte> data = bytes_of("%PDF");
    email m;
    EXPECT_THROW(m.attach(sgcl::string("a.pdf"), as_span(data), sgcl::string("application/pdf\r\nBcc: victim@example.org")), std::invalid_argument);
    EXPECT_THROW(m.attach(sgcl::string("a.txt"), as_span(data), sgcl::string("text/plain\nX: 1")), std::invalid_argument);
    EXPECT_THROW((void)m.embed(sgcl::string("a.png"), as_span(data), sgcl::string("image/png\r\nX: 1")), std::invalid_argument);
    EXPECT_THROW((void)email::part(sgcl::string("text/plain\r\nX-Evil: 1"), sgcl::string("t")), std::invalid_argument);
    EXPECT_THROW((void)email::part(sgcl::string("text/calendar\r\nX-Evil: 1\r\n\r\nforged body"), sgcl::string("ics")), std::invalid_argument);
    EXPECT_THROW((void)email::part(sgcl::string("text/plain; a\r\nb=1"), sgcl::string("t")), std::invalid_argument);
    EXPECT_THROW((void)email::part(sgcl::string("text/pl@in"), sgcl::string("t")), std::invalid_argument);
    email::part p(sgcl::string("image/png"), as_span(data));
    EXPECT_THROW(p.set_content_id(sgcl::string("a\r\nX: 1")), std::invalid_argument);
    EXPECT_THROW(p.set_content_id(sgcl::string("a b")), std::invalid_argument);
    EXPECT_THROW(p.set_content_id(sgcl::string("<>")), std::invalid_argument);
    EXPECT_THROW(p.set_content_id(sgcl::string("a<b")), std::invalid_argument);
    // the ordinary forms
    EXPECT_NO_THROW(m.attach(sgcl::string("b.pdf"), as_span(data), sgcl::string("application/pdf; name=b.pdf")));
    EXPECT_NO_THROW(p.set_content_id(sgcl::string("<logo@example.org>")));
    EXPECT_EQ(p.content_id(), "logo@example.org");
    const std::string text(m.to_string().as_string_view());
    EXPECT_EQ(text.find("\r\nBcc: victim"), std::string::npos);
}

TEST(BinaryRepairs, EmailDispositionTypeNeverWrittenWithALineBreak) {
    const std::vector<byte> data = bytes_of("x");
    email::part p(sgcl::string("application/octet-stream"), as_span(data));
    // a type a program set as text: the line break ends it, the rest is
    // not a field of its own
    p.set_header(sgcl::string("Content-Disposition"), sgcl::string("attachment\r\nBcc: x@example.org"));
    p.set_filename(sgcl::string("a.bin"));
    email m;
    m.set_body(p);
    const std::string text(m.to_string().as_string_view());
    EXPECT_EQ(text.find("\r\nbcc:"), std::string::npos) << text;
    EXPECT_EQ(text.find("\r\nBcc:"), std::string::npos) << text;
    EXPECT_EQ(m.body().disposition(), "attachment");
    // a type that is no token
    email::part q(sgcl::string("application/octet-stream"), as_span(data));
    q.set_header(sgcl::string("Content-Disposition"), sgcl::string("att@chment"));
    EXPECT_THROW(q.set_filename(sgcl::string("a.bin")), std::invalid_argument);
}

TEST(BinaryRepairs, EmailFoldedHeadReadInLinearTime) {
    auto gen = [](size_t n) {
        std::string s = "Subject: a\r\n";
        s.reserve(s.size() + 3 * n + 8);
        for (size_t i = 0; i < n; ++i) {
            s += " b\r\n";
        }
        s += "\r\nbody\r\n";
        return sgcl::string(s);
    };
    const email::limits l = wide_limits();
    auto m = email::parse(gen(3), l);
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->subject(), "a b b b");
    // bare LF breaks as the wire's CRLF: the same value
    auto lf = email::parse(sgcl::string("Subject: a\n b\n c\n\nbody\n"));
    ASSERT_TRUE(lf.has_value());
    EXPECT_EQ(lf->subject(), "a b c");
    EXPECT_EQ(lf->header("subject"), "a b c");
    EXPECT_LINEAR(gen, [&](const sgcl::string& s) { return email::parse(s, l).has_value(); }, linearity::Options{.n = 1000, .max_n = 1 << 20});
}

TEST(BinaryRepairs, EmailEncodedWordsDecodedInLinearTime) {
    auto gen = [](size_t n) {
        std::string s = "Subject: ";
        for (size_t i = 0; i < n; ++i) {
            s += "=?a?q?x";
        }
        s += "\r\n\r\nbody\r\n";
        return sgcl::string(s);
    };
    const email::limits l = wide_limits();
    EXPECT_LINEAR(gen, [&](const sgcl::string& s) { return email::parse(s, l)->subject().size(); }, linearity::Options{.n = 1000, .max_n = 1 << 18});
    // the words still decoded
    auto m = email::parse(sgcl::string("Subject: =?utf-8?q?Hello_World?= =?utf-8?b?w7M=?=\r\n\r\n"));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->subject(), "Hello World\xC3\xB3");
    auto open = email::parse(sgcl::string("Subject: =?utf-8?q?a?= =?utf-8?q?b\r\n\r\n"));
    ASSERT_TRUE(open.has_value());
    EXPECT_EQ(open->subject(), "a =?utf-8?q?b");
}

TEST(BinaryRepairs, EmailParametersReadInLinearTime) {
    auto gen = [](size_t n) {
        std::string s = "Content-Type: text/plain";
        for (size_t i = 0; i < n; ++i) {
            s += "; a" + std::to_string(i) + "=1";
        }
        s += "; charset=utf-8\r\n\r\nbody\r\n";
        return sgcl::string(s);
    };
    const email::limits l = wide_limits();
    auto m = email::parse(gen(40), l);
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->body().param("a39"), "1");
    EXPECT_EQ(m->body().charset(), "utf-8");
    EXPECT_LINEAR(gen, [&](const sgcl::string& s) { return email::parse(s, l).has_value(); }, linearity::Options{.n = 500, .max_n = 1 << 17});
    // RFC 2231 continuations still joined in order, whatever order they come in
    auto c = email::parse(sgcl::string("Content-Type: text/plain; name*1=\"b\"; x=1; name*0=\"a\"; name*2=\"c\"\r\n\r\n"));
    ASSERT_TRUE(c.has_value());
    EXPECT_EQ(c->body().param("name"), "abc");
}

TEST(BinaryRepairs, EmailParametersAtTheStackLimit) {
    // mail_parse_params keeps the places of up to KeyIndex::Inline (16)
    // pieces on the stack and of more in one vector (DESIGN 812): at 15,
    // 16, 17 and 18 pieces, the continuations of one name, apart and out
    // of order, still joined in the order of their sections (RFC 2231 §3:
    // "a" "b" "c"), and every other name keeps its value
    for (size_t n : {size_t(15), size_t(16), size_t(17), size_t(18)}) {
        std::string s = "Content-Type: text/plain; name*1=\"b\"";
        for (size_t i = 0; i + 3 < n; ++i) {
            s += "; p" + std::to_string(i) + "=" + std::to_string(i);
        }
        s += "; name*0=\"a\"; name*2=\"c\"\r\n\r\nbody\r\n";
        auto m = email::parse(sgcl::string(s));
        ASSERT_TRUE(m.has_value()) << n;
        EXPECT_EQ(m->body().param("name"), "abc") << n;
        for (size_t i = 0; i + 3 < n; ++i) {
            EXPECT_EQ(m->body().param(sgcl::string("p" + std::to_string(i))), sgcl::string(std::to_string(i))) << n;
        }
    }
}

TEST(BinaryRepairs, MimeParametersReadInLinearTime) {
    auto gen = [](size_t n) {
        std::string s = "text/plain";
        for (size_t i = 0; i < n; ++i) {
            s += ";a" + std::to_string(i) + "=1";
        }
        return sgcl::string(s);
    };
    auto m = mime::parse(gen(30));
    ASSERT_TRUE(m.has_value());
    EXPECT_LINEAR(gen, [](const sgcl::string& s) { return mime::parse(s).has_value(); }, linearity::Options{.n = 500, .max_n = 1 << 17});
    // a name twice with another value is refused, the same value taken once
    EXPECT_EQ(mime::parse(sgcl::string("text/plain;a=1;a=2")).error().code(), errc::duplicate_key);
    EXPECT_TRUE(mime::parse(sgcl::string("text/plain;a=1;a=1")).has_value());
    EXPECT_EQ(mime::parse(sgcl::string("text/plain;a*0=1;a*0*=2")).error().code(), errc::duplicate_key);
}

TEST(BinaryRepairs, EmailNestedMessagesShareOneCopy) {
    // 30 messages inside one another around 1 MB: a copy at each level was
    // 30 MB
    std::string text = "Subject: inner\r\n\r\n" + std::string(1 << 20, 'a') + "\r\n";
    std::vector<size_t> sizes;
    for (int i = 0; i < 30; ++i) {
        sizes.push_back(text.size());
        text = "Content-Type: message/rfc822\r\n\r\n" + text;
    }
    const sgcl::string all(text);
    const size_t bytes = managed_bytes_of(1, [&] { (void)email::parse(all); });
    EXPECT_LT(bytes, size_t(8) << 20);
    auto m = email::parse(all);
    ASSERT_TRUE(m.has_value());
    // a message/rfc822 part's content is still the text of the message it holds
    EXPECT_EQ(m->body().content().size(), sizes.back());
    auto inner = m->body().message();
    ASSERT_TRUE(inner.has_value());
    EXPECT_EQ(inner->body().content().size(), sizes[sizes.size() - 2]);
    // and the message written again holds them all
    auto back = email::parse(m->to_string());
    ASSERT_TRUE(back.has_value());
}

TEST(BinaryRepairs, EmailNestedMessageCopiesOnlyItself) {
    // 8 MB of attachment and one small forwarded message: the copy made for
    // the message was of the whole input (8 MB more, kept while the part
    // lives); now of the message alone
    std::string text = "Content-Type: multipart/mixed; boundary=b\r\n\r\n--b\r\nContent-Type: application/octet-stream\r\n\r\n";
    for (int i = 0; i < 8 * 1024; ++i) {
        text += std::string(1022, 'a') + "\r\n";
    }
    text += "--b\r\nContent-Type: message/rfc822\r\n\r\nSubject: forwarded\r\n\r\nhello\r\n--b--\r\n";
    const sgcl::string all(text);
    const size_t bytes = managed_bytes_of(1, [&] { (void)email::parse(all); });
    EXPECT_LT(bytes, size_t(12) << 20);   // the attachment's content, about 8 MB
    auto m = email::parse(all);
    ASSERT_TRUE(m.has_value());
    auto inner = m->body().parts()[1].message();
    ASSERT_TRUE(inner.has_value());
    EXPECT_EQ(std::string(inner->subject().as_string_view()), "forwarded");
    EXPECT_EQ(m->body().parts()[1].content().size(), std::string_view("Subject: forwarded\r\n\r\nhello").size());
}

TEST(BinaryRepairs, EmailAddressLiteralCarriesNoLineBreak) {
    // a domain literal kept its CR LF: "To: a@[x" then a line "Bcc: ..."
    email m;
    m.set_header(sgcl::string("To"), sgcl::string("a@[x\r\nBcc: victim@example.org]"));
    m.set_header(sgcl::string("Cc"), sgcl::string("b@[y\r\n\r\nforged]"));
    m.set_header(sgcl::string("Reply-To"), sgcl::string("\"c\\\r\nX-Evil: 1\"@example.org"));   // a quoted line break
    const std::string out(m.to_string().as_string_view());
    EXPECT_EQ(out.find("\r\nBcc:"), std::string::npos);
    EXPECT_EQ(out.find("\r\nforged"), std::string::npos);
    EXPECT_EQ(out.find("\r\nX-Evil"), std::string::npos);
    auto back = email::parse(sgcl::string(out));
    ASSERT_TRUE(back.has_value());
    EXPECT_FALSE(back->has_header(sgcl::string("Bcc")));
    EXPECT_FALSE(back->has_header(sgcl::string("X-Evil")));
}

TEST(BinaryRepairs, EmailVerbatimFieldsCarryNoControl) {
    // the fields written as they are given (References, Received,
    // Message-ID...): a CR or LF was a space already, a NUL or an ESC went
    // into the head as it was
    email m;
    m.set_header(sgcl::string("References"), sgcl::string("<a@b>\r\nBcc: x@example.org"));
    m.set_header(sgcl::string("Received"), sgcl::string(std::string("from x\0y\x1b[2J by z", 17)));
    m.set_message_id(sgcl::string("<a\r\nBcc: x>"));
    const std::string out(m.to_string().as_string_view());
    const std::string head = out.substr(0, out.find("\r\n\r\n"));
    EXPECT_EQ(head.find("\r\nBcc:"), std::string::npos);
    EXPECT_EQ(head.find('\0'), std::string::npos);
    EXPECT_EQ(head.find('\x1b'), std::string::npos);
    auto back = email::parse(sgcl::string(out));
    ASSERT_TRUE(back.has_value());
    EXPECT_FALSE(back->has_header(sgcl::string("Bcc")));
}

TEST(BinaryRepairs, EmailHeaderNamesAtMost900) {
    // a name of 920 leaves no room on a line for an encoded word of 75:
    // refused when it is set, not when the message is written
    email m;
    EXPECT_THROW(m.set_header(sgcl::string(std::string(901, 'X')), sgcl::string("v")), std::invalid_argument);
    EXPECT_THROW(m.add_header(sgcl::string(std::string(901, 'X')), sgcl::string("v")), std::invalid_argument);
    m.set_header(sgcl::string(std::string(900, 'X')), sgcl::string(std::string(200, 'w')));
    EXPECT_NO_THROW((void)m.to_string());
    email::part part(sgcl::string("text/plain"), sgcl::string("t"));
    EXPECT_THROW(part.set_header(sgcl::string(std::string(901, 'X')), sgcl::string("v")), std::invalid_argument);
}

TEST(BinaryRepairs, EmailMadeFieldsFoldedAndBounded) {
    const std::vector<byte> data = bytes_of("%PDF");
    // a type of 1100 characters: one word no line holds, refused when written
    {
        email m;
        m.attach(sgcl::string("a.bin"), as_span(data), sgcl::string("application/" + std::string(1100, 'x')));
        EXPECT_THROW((void)m.to_string(), std::invalid_argument);
    }
    // two quoted parameters of 500 characters: folded between them, no line past 998
    {
        email m;
        const std::string words = std::string(250, 'w') + " " + std::string(249, 'v');
        m.set_body(email::part(sgcl::string("text/plain; a=\"" + words + "\"; b=\"" + words + "\""), sgcl::string("t")));
        const std::string out(m.to_string().as_string_view());
        size_t longest = 0;
        for (size_t at = 0; at < out.size();) {
            const size_t nl = out.find("\r\n", at);
            const size_t end = nl == std::string::npos ? out.size() : nl;
            longest = std::max(longest, end - at);
            at = end + 2;
        }
        EXPECT_LE(longest, 998u);
        auto back = email::parse(sgcl::string(out));
        ASSERT_TRUE(back.has_value());
    }
    // a file's name of 600 quotes: 1200 characters escaped, so in sections, folded
    {
        email m;
        m.attach(sgcl::string(std::string(600, '"')), as_span(data));
        const std::string out(m.to_string().as_string_view());
        EXPECT_EQ(out.find(std::string(100, '"')), std::string::npos);
        for (size_t at = 0, nl; (nl = out.find("\r\n", at)) != std::string::npos; at = nl + 2) {
            EXPECT_LE(nl - at, 998u);
        }
        auto back = email::parse(sgcl::string(out));
        ASSERT_TRUE(back.has_value());
        EXPECT_EQ(std::string(back->attachments()[0].filename().as_string_view()), std::string(600, '"'));
    }
    // a multipart's parameter in RFC 2231 sections: no empty line in the head
    {
        email m;
        email::part mp(sgcl::string("multipart/mixed; title=\"za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 g\xC4\x99\xC5\x9Bl\xC4\x85 ja\xC5\xBA\xC5\x84 za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 g\xC4\x99\xC5\x9Bl\xC4\x85 ja\xC5\xBA\xC5\x84 za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87\""));
        mp.add(email::part(sgcl::string("text/plain"), sgcl::string("one")));
        m.set_body(mp);
        const std::string out(m.to_string().as_string_view());
        const size_t head_end = out.find("\r\n\r\n");
        ASSERT_NE(head_end, std::string::npos);
        EXPECT_NE(out.substr(0, head_end).find("boundary="), std::string::npos);   // the boundary in the head, not past an empty line
        auto back = email::parse(sgcl::string(out));
        ASSERT_TRUE(back.has_value());
        ASSERT_EQ(back->body().parts().size(), 1u);
    }
}

TEST(BinaryRepairs, EmailLinesNeverPast998) {
    email m;
    m.set_subject(sgcl::string(std::string(2000, 'x')));
    const std::string text(m.to_string().as_string_view());
    size_t from = 0;
    while (from < text.size()) {
        size_t end = text.find("\r\n", from);
        if (end == std::string::npos) {
            end = text.size();
        }
        EXPECT_LE(end - from, 998u);
        from = end + 2;
    }
    auto back = email::parse(sgcl::string(text));
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back->subject(), sgcl::string(std::string(2000, 'x')));
    // a field that is not text: no fold can write it, refused
    email r;
    r.set_header(sgcl::string("References"), sgcl::string("<" + std::string(2000, 'r') + "@example.org>"));
    EXPECT_THROW((void)r.to_string(), std::invalid_argument);
    // a long reference list folds at its spaces
    std::string refs;
    for (int i = 0; i < 100; ++i) {
        refs += "<ref" + std::to_string(i) + "@example.org> ";
    }
    email ok;
    ok.set_header(sgcl::string("References"), sgcl::string(refs));
    EXPECT_NO_THROW((void)ok.to_string());
}

TEST(BinaryRepairs, StreamsReadNoFurtherThanMaxSize) {
    {
        sgcl::tracked_ptr<counted> source = make_tracked<counted>(size_t(50) << 20);
        sgcl::io::reader in(source);
        icalendar::options o;
        o.max_size = 1000;
        auto r = icalendar::parse(in, o);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), errc::limit_exceeded);
        EXPECT_LE(source->handed, 1001u);
    }
    {
        sgcl::tracked_ptr<counted> source = make_tracked<counted>(size_t(50) << 20);
        sgcl::io::reader in(source);
        vcard::options o;
        o.max_size = 1000;
        auto r = vcard::parse(in, o);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), errc::limit_exceeded);
        EXPECT_LE(source->handed, 1001u);
    }
    {
        sgcl::tracked_ptr<counted> source = make_tracked<counted>(size_t(50) << 20);
        sgcl::io::reader in(source);
        email::limits l;
        l.max_size = 1000;
        auto r = email::parse(in, l);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), errc::limit_exceeded);
        EXPECT_LE(source->handed, 1001u);
    }
    {
        // exactly max_size is taken
        const std::string doc = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nEND:VCALENDAR\r\n";
        sgcl::io::reader in(make_tracked<dribble>(doc, 7));
        icalendar::options o;
        o.max_size = doc.size();
        EXPECT_TRUE(icalendar::parse(in, o).has_value());
    }
    auto task = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        sgcl::tracked_ptr<counted> source = make_tracked<counted>(size_t(50) << 20);
        sgcl::io::reader in(source);
        icalendar::options o;
        o.max_size = 1000;
        auto r = co_await icalendar::async_parse(in, o);
        co_return !r && r.error().code() == errc::limit_exceeded && source->handed <= 1001 ? 1 : -1;   // a block of 32 KiB was read before
    }());
    EXPECT_EQ(task.wait(), 1);
    auto card = sgcl::async::spawn([]() -> sgcl::async::task<int> {
        sgcl::tracked_ptr<counted> source = make_tracked<counted>(size_t(50) << 20);
        sgcl::io::reader in(source);
        vcard::options o;
        o.max_size = 1000;
        auto r = co_await vcard::async_parse(in, o);
        co_return !r && r.error().code() == errc::limit_exceeded && source->handed <= 1001 ? 1 : -1;
    }());
    EXPECT_EQ(card.wait(), 1);
    sgcl::async::scheduler::stop();
}

// ---------------------------------------------------------------- recurrence and icalendar

namespace {
    stime::datetime utc(int y, int mo, int d, int h = 0, int mi = 0, int s = 0) {
        return stime::date(y, mo, d).at(h, mi, s, stime::zone::utc());
    }
}

TEST(BinaryRepairs, RecurrenceCountCountsPeriodsWithoutWalkingThem) {
    // every second from 2025 with a COUNT that ends 100 seconds into 2026:
    // 31.5 million candidates walked (each through the zone) before
    const int64_t year = 365 * 86400;
    const recurrence every(sgcl::string("FREQ=SECONDLY;COUNT=" + std::to_string(year + 100)));
    const sgcl::vector<stime::datetime> got = every.occurrences(utc(2025, 1, 1), utc(2026, 1, 1), utc(2026, 1, 2));
    // the seconds before from not walked, as growth (RULES, tests
    // under load): a start 1 year and 4 years before from take about the
    // same time; the walk before grew with the years, 4 times (31.5 million
    // candidates a year, seconds). Times under 0.1 ms count as 0.1 ms
    struct counted {
        recurrence rule;
        stime::datetime start;
    };
    EXPECT_LINEAR([](size_t years) {
                      const stime::datetime start = utc(2026 - int(years), 1, 1);
                      const int64_t before = utc(2026, 1, 1).unix_seconds() - start.unix_seconds();
                      return counted{recurrence(sgcl::string("FREQ=SECONDLY;COUNT=" + std::to_string(before + 100))), start};
                  },
                  [](const counted& c) { return c.rule.occurrences(c.start, utc(2026, 1, 1), utc(2026, 1, 2)).size(); },
                  linearity::Options{.n = 1, .factor = 4, .max_ratio = 2, .max_n = 4, .resolution = 1e-4});
    ASSERT_EQ(got.size(), 100u);
    EXPECT_EQ(got.front().unix_seconds(), utc(2026, 1, 1).unix_seconds());
    EXPECT_EQ(got.back().unix_seconds(), utc(2026, 1, 1, 0, 1, 39).unix_seconds());
    // an interval: instance k at start + 7k minutes, 1000 of them
    const recurrence seven(sgcl::string("FREQ=MINUTELY;INTERVAL=7;COUNT=1000"));
    auto s = seven.occurrences(utc(2026, 1, 1), utc(2026, 1, 3), utc(2026, 1, 10));
    ASSERT_EQ(s.size(), 588u);
    EXPECT_EQ(s.front().unix_seconds(), utc(2026, 1, 3, 0, 4).unix_seconds());
    EXPECT_EQ(s.back().unix_seconds(), utc(2026, 1, 5, 20, 33).unix_seconds());
    const recurrence weekly(sgcl::string("FREQ=WEEKLY;COUNT=5"));
    auto w = weekly.occurrences(utc(2026, 1, 1, 9), utc(2026, 1, 20), utc(2026, 3, 1));
    ASSERT_EQ(w.size(), 2u);
    EXPECT_EQ(w[0].unix_seconds(), utc(2026, 1, 22, 9).unix_seconds());
    EXPECT_EQ(w[1].unix_seconds(), utc(2026, 1, 29, 9).unix_seconds());
    const recurrence daily(sgcl::string("FREQ=DAILY;INTERVAL=3;COUNT=4"));
    auto d = daily.occurrences(utc(2026, 1, 1, 9), utc(2026, 1, 8), utc(2026, 2, 1));
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0].unix_seconds(), utc(2026, 1, 10, 9).unix_seconds());
}

TEST(BinaryRepairs, RecurrencePeriodCandidatesNotHeld) {
    // every day of the year (BYMONTHDAY 1 to 31), every second of it: 31.5
    // million candidates in one period, all held before the first was given
    auto days_of_seconds = [](size_t days) {
        std::string rule = "FREQ=YEARLY;BYMONTHDAY=";
        for (size_t d = 1; d <= days; ++d) {
            rule += (d > 1 ? "," : "") + std::to_string(d);
        }
        rule += ";BYHOUR=";
        for (int h = 0; h < 24; ++h) {
            rule += (h ? "," : "") + std::to_string(h);
        }
        rule += ";BYMINUTE=";
        for (int m = 0; m < 60; ++m) {
            rule += (m ? "," : "") + std::to_string(m);
        }
        rule += ";BYSECOND=";
        for (int s = 0; s < 60; ++s) {
            rule += (s ? "," : "") + std::to_string(s);
        }
        return recurrence{sgcl::string(rule)};
    };
    const recurrence r = days_of_seconds(31);
    sgcl::vector<stime::datetime> got;
    const size_t before = peak_rss();
    got = r.occurrences(utc(2026, 1, 1), utc(2026, 1, 1), utc(2027, 1, 1), 10);
    EXPECT_LT(peak_rss() - before, size_t(64) << 20);
    // the first ten given before the period's rest, as growth (RULES,
    // tests under load): 7 month days and 28 take about the same time; the
    // candidates held before grew 4 times (7 · 12 · 86 400 -> 28 · 12 · 86 400).
    // Times under 0.1 ms count as 0.1 ms
    EXPECT_LINEAR(days_of_seconds,
                  [](const recurrence& rule) { return rule.occurrences(utc(2026, 1, 1), utc(2026, 1, 1), utc(2027, 1, 1), 10).size(); },
                  linearity::Options{.n = 7, .factor = 4, .max_ratio = 2, .max_n = 28, .resolution = 1e-4});
    ASSERT_EQ(got.size(), 10u);
    EXPECT_EQ(got[9].unix_seconds(), utc(2026, 1, 1, 0, 0, 9).unix_seconds());
    // BYSETPOS past the first and the last few of a period (1440 a day)
    std::string pos = "FREQ=DAILY;BYHOUR=";
    for (int h = 0; h < 24; ++h) {
        pos += (h ? "," : "") + std::to_string(h);
    }
    pos += ";BYMINUTE=";
    for (int m = 0; m < 60; ++m) {
        pos += (m ? "," : "") + std::to_string(m);
    }
    pos += ";BYSETPOS=1,300,-300,-1";
    auto p = recurrence(sgcl::string(pos)).occurrences(utc(2026, 1, 1), utc(2026, 1, 1), utc(2026, 1, 2));
    ASSERT_EQ(p.size(), 4u);
    EXPECT_EQ(p[0].unix_seconds(), utc(2026, 1, 1, 0, 0).unix_seconds());
    EXPECT_EQ(p[1].unix_seconds(), utc(2026, 1, 1, 4, 59).unix_seconds());
    EXPECT_EQ(p[2].unix_seconds(), utc(2026, 1, 1, 19, 0).unix_seconds());
    EXPECT_EQ(p[3].unix_seconds(), utc(2026, 1, 1, 23, 59).unix_seconds());
}

TEST(BinaryRepairs, CalendarZonesAndExdatesBounded) {
    // a zone of 100 rules of every second from 1970, and n EXDATEs of it on
    // an event of n / 20 hourly instances
    auto calendar = [](size_t n) {
        std::string text = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\nBEGIN:VTIMEZONE\r\nTZID:X\r\n";
        for (int i = 0; i < 100; ++i) {
            text += "BEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0000\r\nTZOFFSETTO:+0000\r\nRRULE:FREQ=SECONDLY\r\nEND:STANDARD\r\n";
        }
        text += "END:VTIMEZONE\r\nBEGIN:VEVENT\r\nDTSTART;TZID=X:20260101T090000\r\nRRULE:FREQ=HOURLY;COUNT=" + std::to_string(n / 20) + "\r\nEXDATE;TZID=X:";
        for (size_t i = 0; i < n; ++i) {
            text += i ? ",19800101T000000" : "19800101T000000";
        }
        text += "\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
        return icalendar::parse(sgcl::string(text)).value();
    };
    const icalendar cal = calendar(200000);
    const icalendar event = cal.components_of("VEVENT")[0];
    const sgcl::vector<stime::datetime> got = cal.occurrences(event, utc(2026, 1, 1), utc(2028, 1, 1));
    // bounded as growth (RULES, tests under load): 4 times the
    // EXDATEs and instances, about 4 times the time; every instance against
    // every EXDATE before, 16 times (and the zone's seconds from 1970 walked
    // without end)
    EXPECT_LINEAR(calendar,
                  [](const icalendar& c) { return c.occurrences(c.components_of("VEVENT")[0], utc(2026, 1, 1), utc(2028, 1, 1)).size(); },
                  linearity::Options{.n = 50000, .max_n = 200000, .repeats = 3});
    ASSERT_EQ(got.size(), 10000u);
    EXPECT_EQ(got.front().unix_seconds(), utc(2026, 1, 1, 9).unix_seconds());
    // and an EXDATE that does hit an instance still takes it out
    auto one = icalendar::parse(sgcl::string("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\nBEGIN:VEVENT\r\nDTSTART:20260101T090000Z\r\n"
                                             "RRULE:FREQ=DAILY;COUNT=5\r\nEXDATE:20260103T090000Z,20260102T090000Z\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"));
    ASSERT_TRUE(one.has_value());
    auto five = one->occurrences(one->components_of("VEVENT")[0], utc(2026, 1, 1), utc(2026, 2, 1));
    ASSERT_EQ(five.size(), 3u);
    EXPECT_EQ(five[1].unix_seconds(), utc(2026, 1, 4, 9).unix_seconds());
}

TEST(BinaryRepairs, CalendarZoneResolvesGapsAndOverlaps) {
    auto cal = icalendar::parse(sgcl::string(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\nBEGIN:VTIMEZONE\r\nTZID:NY\r\n"
        "BEGIN:STANDARD\r\nDTSTART:19701101T020000\r\nTZOFFSETFROM:-0400\r\nTZOFFSETTO:-0500\r\nRRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=1SU\r\nEND:STANDARD\r\n"
        "BEGIN:DAYLIGHT\r\nDTSTART:19700308T020000\r\nTZOFFSETFROM:-0500\r\nTZOFFSETTO:-0400\r\nRRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=2SU\r\nEND:DAYLIGHT\r\n"
        "END:VTIMEZONE\r\nBEGIN:VEVENT\r\nDTSTART;TZID=NY:20260308T023000\r\nDTEND;TZID=NY:20261101T013000\r\nDUE;TZID=NY:20260701T120000\r\n"
        "END:VEVENT\r\nEND:VCALENDAR\r\n"));
    ASSERT_TRUE(cal.has_value());
    const icalendar event = cal->components_of("VEVENT")[0];
    // a time the change to daylight time skips: moved on by the skip
    EXPECT_EQ(cal->datetime_of(*event.property_of("DTSTART"))->unix_seconds(), utc(2026, 3, 8, 7, 30).unix_seconds());
    // a time shown twice: the first
    EXPECT_EQ(cal->datetime_of(*event.property_of("DTEND"))->unix_seconds(), utc(2026, 11, 1, 5, 30).unix_seconds());
    EXPECT_EQ(cal->datetime_of(*event.property_of("DUE"))->unix_seconds(), utc(2026, 7, 1, 16, 0).unix_seconds());
}

TEST(BinaryRepairs, RecurrenceRepeatedByValuesCountOnce) {
    // BYHOUR=0 given 100 000 times: the list scanned whole at every
    // second's period before (345 600 periods of 4 days, each 10^5)
    std::string rule = "FREQ=SECONDLY;BYHOUR=";
    for (int i = 0; i < 100000; ++i) {
        rule += i ? ",0" : "0";
    }
    const recurrence r{sgcl::string(rule)};
    const sgcl::vector<stime::datetime> got = r.occurrences(utc(2026, 1, 1), utc(2026, 1, 1, 1), utc(2026, 1, 5));
    ASSERT_EQ(got.size(), 3u * 3600);   // hour 0 of the 2nd, 3rd and 4th
    EXPECT_EQ(got.front().unix_seconds(), utc(2026, 1, 2).unix_seconds());
    EXPECT_EQ(got.back().unix_seconds(), utc(2026, 1, 4, 0, 59, 59).unix_seconds());
    // the same rule written once: the same instances
    const recurrence single(sgcl::string("FREQ=SECONDLY;BYHOUR=0"));
    auto once = single.occurrences(utc(2026, 1, 1), utc(2026, 1, 1, 1), utc(2026, 1, 5));
    ASSERT_EQ(once.size(), got.size());
    EXPECT_EQ(once[1234].unix_seconds(), got[1234].unix_seconds());
    // and in about its time, against the rule written once, not the clock
    // (RULES, tests under load): 10^5 values a period scanned before,
    // thousands of times the time
    EXPECT_TIME_RATIO([&] { return single.occurrences(utc(2026, 1, 1), utc(2026, 1, 1, 1), utc(2026, 1, 5)).size(); },
                      [&] { return r.occurrences(utc(2026, 1, 1), utc(2026, 1, 1, 1), utc(2026, 1, 5)).size(); }, 5.0,
                      linearity::Options{.repeats = 3});
}

TEST(BinaryRepairs, RecurrenceSubDailyRuleJumpsToItsHour) {
    // one minute a day, COUNT 5000, from 2017: 1440 periods a day walked
    // before, the budget spent in 2027 (2030 asked: nothing returned)
    const recurrence r(sgcl::string("FREQ=MINUTELY;BYHOUR=9;BYMINUTE=0;COUNT=5000"));
    const sgcl::vector<stime::datetime> got = r.occurrences(utc(2017, 1, 1, 9), utc(2026, 1, 1), utc(2026, 2, 1));
    // in about the time of the same instances as a daily rule, not against
    // the clock (RULES, tests under load): a period a day as DAILY's,
    // where 1440 a day were walked before
    const recurrence daily(sgcl::string("FREQ=DAILY;BYHOUR=9;BYMINUTE=0;COUNT=5000"));
    EXPECT_EQ(daily.occurrences(utc(2017, 1, 1, 9), utc(2026, 1, 1), utc(2026, 2, 1)).size(), got.size());
    EXPECT_TIME_RATIO([&] { return daily.occurrences(utc(2017, 1, 1, 9), utc(2026, 1, 1), utc(2026, 2, 1)).size(); },
                      [&] { return r.occurrences(utc(2017, 1, 1, 9), utc(2026, 1, 1), utc(2026, 2, 1)).size(); }, 50.0,
                      linearity::Options{.repeats = 3});
    ASSERT_EQ(got.size(), 31u);
    EXPECT_EQ(got.front().unix_seconds(), utc(2026, 1, 1, 9).unix_seconds());
    EXPECT_EQ(got.back().unix_seconds(), utc(2026, 1, 31, 9).unix_seconds());
    // and the COUNT still ends it: instance 5000 on the 4999th day after the start
    auto end = r.occurrences(utc(2017, 1, 1, 9), utc(2030, 1, 1), utc(2031, 1, 1));
    const int64_t last = utc(2017, 1, 1, 9).unix_seconds() + int64_t(4999) * 86400;
    ASSERT_FALSE(end.empty());
    EXPECT_EQ(end.back().unix_seconds(), last);
    // HOURLY with BYHOUR: from 22:00 on to the next day's 07:00
    auto hourly = recurrence(sgcl::string("FREQ=HOURLY;BYHOUR=7,21")).occurrences(utc(2026, 1, 1, 7), utc(2026, 1, 1, 8), utc(2026, 1, 3));
    ASSERT_EQ(hourly.size(), 3u);
    EXPECT_EQ(hourly[0].unix_seconds(), utc(2026, 1, 1, 21).unix_seconds());
    EXPECT_EQ(hourly[1].unix_seconds(), utc(2026, 1, 2, 7).unix_seconds());
    EXPECT_EQ(hourly[2].unix_seconds(), utc(2026, 1, 2, 21).unix_seconds());
}

TEST(BinaryRepairs, RecurrenceInstantsInOrderAcrossASkip) {
    // Warsaw skipped 01:00-02:00 on 1979-04-01: the walls 01:10 and 01:44
    // move on by the skip to 00:10 and 00:44 UTC, past 02:18's 00:18; they
    // were given in the walls' order (the fuzzer's find)
    const stime::zone warsaw = stime::zone::load(sgcl::string("Europe/Warsaw")).value();
    const recurrence r(sgcl::string("FREQ=MINUTELY;INTERVAL=34;BYHOUR=1,2"));
    const stime::datetime start = stime::date(1979, 3, 31).at(13, 50, 8, warsaw);
    auto v = r.occurrences(start, start, stime::date(1979, 4, 3).at(0, 0, 0, warsaw));
    ASSERT_GE(v.size(), 5u);
    EXPECT_EQ(v[0], start);
    for (size_t i = 1; i < v.size(); ++i) {
        EXPECT_LT(v[i - 1], v[i]) << i;
    }
    EXPECT_EQ(v[1].unix_seconds(), utc(1979, 4, 1, 0, 10, 8).unix_seconds());   // 01:10 moved on to 02:10 CEST
    EXPECT_EQ(v[2].unix_seconds(), utc(1979, 4, 1, 0, 18, 8).unix_seconds());   // 02:18 CEST
    EXPECT_EQ(v[3].unix_seconds(), utc(1979, 4, 1, 0, 44, 8).unix_seconds());   // 01:44 moved on
    // to at 00:30 UTC: 01:44 (00:44) is past it, 02:18 after it (00:18) is not;
    // the walk stopped at the first wall past to
    auto cut = r.occurrences(start, start, stime::datetime::from_unix(utc(1979, 4, 1, 0, 30).unix_seconds(), warsaw));
    ASSERT_EQ(cut.size(), 3u);
    EXPECT_EQ(cut[2].unix_seconds(), utc(1979, 4, 1, 0, 18, 8).unix_seconds());
    // every 10 minutes of 00:00 to 02:59 on the day of the skip: 01:x0 moved
    // on lands on 02:x0, the same instant; limit 14 walls (+4) were 12
    // instants, though more follow the next night
    const recurrence ten(sgcl::string("FREQ=MINUTELY;INTERVAL=10;BYHOUR=0,1,2"));
    const stime::datetime midnight = stime::date(1979, 4, 1).at(0, 0, 0, warsaw);
    auto many = ten.occurrences(midnight, midnight, stime::date(1979, 4, 5).at(0, 0, 0, warsaw), 14);
    ASSERT_EQ(many.size(), 14u);
    for (size_t i = 1; i < many.size(); ++i) {
        EXPECT_LT(many[i - 1], many[i]) << i;
    }
    EXPECT_EQ(many[11].unix_seconds(), utc(1979, 4, 1, 0, 50).unix_seconds());
    EXPECT_EQ(many[12].unix_seconds(), utc(1979, 4, 1, 22, 0).unix_seconds());   // 00:00 CEST the next night
    EXPECT_EQ(many[13].unix_seconds(), utc(1979, 4, 1, 22, 10).unix_seconds());
}

TEST(BinaryRepairs, RecurrenceLimitOfAllStillBounded) {
    // limit SIZE_MAX, "all in the range": a budget of 2^64 before, every
    // second of 60 days returned (5.2 million); now a call returns at most
    // 2^22, whatever limit asks
    const recurrence every(sgcl::string("FREQ=SECONDLY"));
    sgcl::vector<stime::datetime> got = every.occurrences(utc(2026, 1, 1), utc(2026, 1, 1), utc(2026, 3, 2), SIZE_MAX);
    ASSERT_EQ(got.size(), size_t(1) << 22);
    EXPECT_EQ(got[0].unix_seconds(), utc(2026, 1, 1).unix_seconds());
    EXPECT_EQ(got[got.size() - 1].unix_seconds() - got[0].unix_seconds(), int64_t(got.size()) - 1);
    // a limit within it: exactly that many
    EXPECT_EQ(every.occurrences(utc(2026, 1, 1), utc(2026, 1, 1), utc(2026, 3, 2), 100000).size(), 100000u);
}

TEST(BinaryRepairs, RecurrenceDayListsTestedInConstantTime) {
    // every year day and month day both ways, week 1: 900 values scanned
    // for each of the 366 days of a YEARLY period, from 1678 (COUNT walks
    // from the start). The same instances as BYWEEKNO=1 alone
    std::string rule = "FREQ=YEARLY;COUNT=999999999;BYWEEKNO=1;BYYEARDAY=";
    for (int d = 1; d <= 366; ++d) {
        rule += (d > 1 ? "," : "") + std::to_string(d) + ",-" + std::to_string(d);
    }
    rule += ";BYMONTHDAY=";
    for (int d = 1; d <= 31; ++d) {
        rule += (d > 1 ? "," : "") + std::to_string(d) + ",-" + std::to_string(d);
    }
    const recurrence heavy{sgcl::string(rule)};
    const recurrence plain(sgcl::string("FREQ=YEARLY;COUNT=999999999;BYWEEKNO=1"));
    sgcl::vector<stime::datetime> got, want;
    // the work counted, not the clock (RULES, tests under load: it
    // read 0.27 s against 0.066 s beside a loaded machine's burners,
    // fix-fuzz-five's run of 2026-10-17); nominal seconds of instructions
    const double t_plain = linearity::work_of([&] {
        for (int i = 0; i < 10; ++i) {
            want = plain.occurrences(utc(1678, 1, 3), utc(2261, 1, 1), utc(2262, 1, 1));
        }
    });
    const double t = linearity::work_of([&] {
        for (int i = 0; i < 10; ++i) {
            got = heavy.occurrences(utc(1678, 1, 3), utc(2261, 1, 1), utc(2262, 1, 1));
        }
    });
    EXPECT_LT(t, 3 * t_plain + 0.05) << "BYWEEKNO=1: " << t_plain << " s, with the lists: " << t << " s";   // 10-20 times before
    ASSERT_FALSE(want.empty());
    ASSERT_EQ(got.size(), want.size());
    for (size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].unix_seconds(), want[i].unix_seconds());
    }
}

TEST(BinaryRepairs, CalendarDuplicateTzidTakesTheFirstWithOnsets) {
    // two VTIMEZONEs of one TZID, the first without a valid observance: the
    // second was used before the zones were indexed, then the first alone
    auto cal = icalendar::parse(sgcl::string(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\n"
        "BEGIN:VTIMEZONE\r\nTZID:Custom\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0200\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
        "BEGIN:VTIMEZONE\r\nTZID:Custom\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0200\r\nTZOFFSETTO:+0200\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n"
        "BEGIN:VEVENT\r\nDTSTART;TZID=Custom:20260101T090000\r\nRRULE:FREQ=DAILY;COUNT=3\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"));
    ASSERT_TRUE(cal.has_value());
    const icalendar event = cal->components_of("VEVENT")[0];
    auto at = cal->datetime_of(*event.property_of("DTSTART"));
    ASSERT_TRUE(at.has_value());
    EXPECT_EQ(at->unix_seconds(), utc(2026, 1, 1, 7).unix_seconds());
    auto got = cal->occurrences(event, utc(2026, 1, 1), utc(2026, 2, 1));
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[2].unix_seconds(), utc(2026, 1, 3, 7).unix_seconds());
}

TEST(BinaryRepairs, CalendarUnknownTzidAskedOfTheSystemOnce) {
    // 200 000 EXDATE values of a TZID neither the calendar nor the system
    // knows: every one a round of failed opens of the zone directories
    // before (tens of microseconds each); now about what values in UTC cost
    auto calendar = [](const char* exdate, const char* suffix) {
        std::string text = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\nBEGIN:VEVENT\r\nDTSTART:20260101T090000Z\r\n"
                           "RRULE:FREQ=DAILY;COUNT=5\r\n";
        text += exdate;
        for (int i = 0; i < 200000; ++i) {
            text += i ? "," : "";
            text += "20260102T090000";
            text += suffix;
        }
        text += "\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
        return *icalendar::parse(sgcl::string(text));
    };
    const icalendar unknown = calendar("EXDATE;TZID=No/Such:", "");
    const icalendar in_utc = calendar("EXDATE:", "Z");
    sgcl::vector<stime::datetime> got, base;
    const double t_utc = seconds_of([&] { base = in_utc.occurrences(in_utc.components_of("VEVENT")[0], utc(2026, 1, 1), utc(2026, 2, 1)); });
    const double t = seconds_of([&] { got = unknown.occurrences(unknown.components_of("VEVENT")[0], utc(2026, 1, 1), utc(2026, 2, 1)); });
    EXPECT_LT(t, 20 * t_utc + 0.2) << "UTC: " << t_utc << " s, unknown TZID: " << t << " s";
    ASSERT_EQ(got.size(), 5u);    // an EXDATE of an unknown zone takes nothing out
    ASSERT_EQ(base.size(), 4u);   // one in UTC does
}

TEST(BinaryRepairs, CalendarZonesOfOneCallBounded) {
    // 300 zones, each a rule of every second (10 000 onsets a zone), each
    // named by an RDATE of the event: every zone built whole and held to
    // the end of the call before, hundreds of MB; now 100 000 onsets in all
    std::string text = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\n";
    for (int i = 0; i < 300; ++i) {
        text += "BEGIN:VTIMEZONE\r\nTZID:Z" + std::to_string(i) +
                "\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0000\r\nTZOFFSETTO:+0000\r\nRRULE:FREQ=SECONDLY\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n";
    }
    text += "BEGIN:VEVENT\r\nDTSTART:20260101T080000Z\r\n";
    for (int i = 0; i < 300; ++i) {
        text += "RDATE;TZID=Z" + std::to_string(i) + ":20260101T090000\r\n";
    }
    text += "END:VEVENT\r\nEND:VCALENDAR\r\n";
    auto cal = icalendar::parse(sgcl::string(text));
    ASSERT_TRUE(cal.has_value());
    const icalendar event = cal->components_of("VEVENT")[0];
    sgcl::vector<stime::datetime> got;
    const size_t before = peak_rss();
    const double t = seconds_of([&] { got = cal->occurrences(event, utc(2026, 1, 1), utc(2026, 2, 1)); });
    // the defect is memory (3 million onsets built and held: the rise
    // below); the clock is only a net for a walk without end (RULES,
    // tests under load: a wall-clock bound only as a generous net)
    EXPECT_LT(t, 60.0);
    EXPECT_LT(peak_rss() - before, size_t(64) << 20);
    ASSERT_EQ(got.size(), 2u);   // DTSTART, and 09:00 of the zones built
    EXPECT_EQ(got[1].unix_seconds(), utc(2026, 1, 1, 9).unix_seconds());
}

TEST(BinaryRepairs, CalendarZoneKeepsTheOffsetOfARuleThatEnded) {
    // a zone that kept its summer time for good in 2016: both rules end
    // years before the window of onsets a call makes for 2026, and the
    // offset in effect was taken from their 1970 DTSTARTs (+02, not +03)
    auto cal = icalendar::parse(sgcl::string(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\nBEGIN:VTIMEZONE\r\nTZID:X\r\n"
        "BEGIN:STANDARD\r\nDTSTART:19701025T030000\r\nTZOFFSETFROM:+0300\r\nTZOFFSETTO:+0200\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU;UNTIL=20151025T010000Z\r\nEND:STANDARD\r\n"
        "BEGIN:DAYLIGHT\r\nDTSTART:19700329T030000\r\nTZOFFSETFROM:+0200\r\nTZOFFSETTO:+0300\r\n"
        "RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU;UNTIL=20160327T010000Z\r\nEND:DAYLIGHT\r\n"
        "END:VTIMEZONE\r\nBEGIN:VEVENT\r\nDTSTART;TZID=X:20260115T120000\r\nRRULE:FREQ=MONTHLY;COUNT=3\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"));
    ASSERT_TRUE(cal.has_value());
    const icalendar event = cal->components_of("VEVENT")[0];
    auto at = cal->datetime_of(*event.property_of("DTSTART"));
    ASSERT_TRUE(at.has_value());
    EXPECT_EQ(at->unix_seconds(), utc(2026, 1, 15, 9).unix_seconds());
    auto got = cal->occurrences(event, utc(2026, 1, 1), utc(2027, 1, 1));
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0].unix_seconds(), utc(2026, 1, 15, 9).unix_seconds());
    EXPECT_EQ(got[2].unix_seconds(), utc(2026, 3, 15, 9).unix_seconds());
    // and a zone whose rules go on: its window's onsets, summer and winter
    auto ny = icalendar::parse(sgcl::string(
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//t//t//EN\r\nBEGIN:VTIMEZONE\r\nTZID:NY\r\n"
        "BEGIN:STANDARD\r\nDTSTART:19701101T020000\r\nTZOFFSETFROM:-0400\r\nTZOFFSETTO:-0500\r\nRRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=1SU\r\nEND:STANDARD\r\n"
        "BEGIN:DAYLIGHT\r\nDTSTART:19700308T020000\r\nTZOFFSETFROM:-0500\r\nTZOFFSETTO:-0400\r\nRRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=2SU\r\nEND:DAYLIGHT\r\n"
        "END:VTIMEZONE\r\nBEGIN:VEVENT\r\nDTSTART;TZID=NY:20260115T120000\r\nRRULE:FREQ=MONTHLY;COUNT=7\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"));
    ASSERT_TRUE(ny.has_value());
    auto months = ny->occurrences(ny->components_of("VEVENT")[0], utc(2026, 1, 1), utc(2027, 1, 1));
    ASSERT_EQ(months.size(), 7u);
    EXPECT_EQ(months[0].unix_seconds(), utc(2026, 1, 15, 17).unix_seconds());   // EST
    EXPECT_EQ(months[6].unix_seconds(), utc(2026, 7, 15, 16).unix_seconds());   // EDT
}

// ---------------------------------------------------------------- CBOR and MessagePack

namespace {
    // A map of two keys, each a map of the same n integer keys; the second
    // with two values swapped and its members in reverse order: a sum of
    // the members' k·31 + v made the two hashes one
    cbor two_twin_keys(size_t n) {
        sgcl::vector<cbor::member> a, b;
        for (size_t i = 0; i < n; ++i) {
            a.push_back(cbor::member{cbor(int64_t(i)), cbor(int64_t(i * 7))});
        }
        for (size_t i = n; i-- > 0;) {
            int64_t v = int64_t(i * 7);
            if (i == 0) {
                v = 7;
            } else if (i == 1) {
                v = 0;
            }
            b.push_back(cbor::member{cbor(int64_t(i)), cbor(v)});
        }
        return cbor::map({cbor::member{cbor::map(a), cbor(0)}, cbor::member{cbor::map(b), cbor(1)}});
    }
}

TEST(BinaryRepairs, CborMapKeysOfEqualStructuralHashes) {
    EXPECT_NE(cbor::map({{cbor(1), cbor(2)}, {cbor(3), cbor(4)}}).hash(), cbor::map({{cbor(1), cbor(4)}, {cbor(3), cbor(2)}}).hash());
    EXPECT_EQ(cbor::map({{cbor(1), cbor(2)}, {cbor(3), cbor(4)}}).hash(), cbor::map({{cbor(3), cbor(4)}, {cbor(1), cbor(2)}}).hash());
    EXPECT_NE(cbor::array({cbor(1), cbor(2)}).hash(), cbor::array({cbor(2), cbor(1)}).hash());
    auto gen = [](size_t n) {
        auto v = two_twin_keys(n).to_bytes();
        return std::vector<byte>(v.begin(), v.end());
    };
    auto r = cbor::parse(as_span(gen(100)));
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->size(), 2u);
    EXPECT_LINEAR(gen, [](const std::vector<byte>& v) { return cbor::parse(as_span(v)).has_value(); }, linearity::Options{.n = 500, .max_n = 1 << 17});
    auto pack = [](size_t n) {
        auto v = msgpack::encode(two_twin_keys(n));
        return std::vector<byte>(v.begin(), v.end());
    };
    EXPECT_LINEAR(pack, [](const std::vector<byte>& v) { return msgpack::parse(as_span(v)).has_value(); }, linearity::Options{.n = 500, .max_n = 1 << 17});
    // a key really given twice is still found
    auto twice = cbor::map({{cbor::map({{cbor(1), cbor(2)}, {cbor(3), cbor(4)}}), cbor(0)}, {cbor::map({{cbor(3), cbor(4)}, {cbor(1), cbor(2)}}), cbor(1)}});
    auto dup = cbor::parse(sgcl::span<const byte>(twice.to_bytes()));
    ASSERT_FALSE(dup.has_value());
    EXPECT_EQ(dup.error().code(), errc::duplicate_key);
}

TEST(BinaryRepairs, CborLargeMapsCompareInLinearTime) {
    auto gen = [](size_t n) {
        sgcl::vector<cbor::member> a, b;
        for (size_t i = 0; i < n; ++i) {
            a.push_back(cbor::member{cbor(int64_t(i)), cbor(int64_t(i))});
            b.push_back(cbor::member{cbor(int64_t(n - 1 - i)), cbor(int64_t(n - 1 - i))});
        }
        // the two in one cbor on the stack (handles never in a std::pair)
        return cbor::array({cbor::map(a), cbor::map(b)});
    };
    auto small = gen(50);
    EXPECT_EQ(small[0], small[1]);
    EXPECT_FALSE(small[0] == cbor::map({{cbor(1), cbor(1)}}));
    EXPECT_LINEAR(gen, [](const cbor& p) { return p[0] == p[1]; }, linearity::Options{.n = 1000, .max_n = 1 << 18});
}

TEST(BinaryRepairs, CborNestedKeysHashedOnce) {
    // n maps inside one another, each a key of the next beside 0: 0, the
    // innermost key an array of n integers: hashed again at every level
    // before (n · n)
    auto gen = [](size_t n) {
        std::string s(n, char(0xA2));
        s += char(0x9A);
        for (int k = 3; k >= 0; --k) {
            s += char(uint32_t(n) >> (8 * k));
        }
        s.append(n, char(0x01));
        for (size_t i = 0; i < n; ++i) {
            s += std::string(3, '\0');
        }
        return s;
    };
    cbor::options o;
    o.max_depth = 1u << 30;
    auto r = cbor::parse(bytes_view(gen(10)), o);
    ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
    EXPECT_LINEAR(gen, [&](const std::string& s) { return cbor::parse(bytes_view(s), o).has_value(); }, linearity::Options{.n = 256, .max_n = 1 << 17});
}

TEST(BinaryRepairs, CborSmallMapsOfContainerKeysCompareFast) {
    // level l: a map of 16 members, key j the array [j, level l-1] (the
    // level below shared within a value), b built apart with its members
    // in reverse order. Each of a's keys was compared whole with about 8 of
    // b's before its own, each time the level below whole first: 144^4
    // against 16^4 values
    auto build = [](bool reverse, int levels = 4) {
        cbor below = cbor(0);
        for (int l = 0; l < levels; ++l) {
            sgcl::vector<cbor::member> m;
            for (int i = 0; i < 16; ++i) {
                const int j = reverse ? 15 - i : i;
                m.push_back(cbor::member{cbor::array({cbor(j), below}), cbor(j)});
            }
            below = cbor::map(m);
        }
        return below;
    };
    const cbor a = build(false);
    const cbor b = build(true);
    EXPECT_TRUE(a == b);
    // a level more as growth, not against the clock (RULES, tests
    // under load): about 16 times the lookups of a hash (a million at 4
    // levels), 144 times the compares before (4·10^8 at 4 levels): at most
    // 50 times the time of 3 levels
    const cbor a3 = build(false, 3), b3 = build(true, 3);
    EXPECT_TIME_RATIO([&] { return a3 == b3; }, [&] { return a == b; }, 50.0, linearity::Options{.repeats = 3});
    EXPECT_EQ(a.hash(), b.hash());
    // the same members in another order sharing a's keys: one buffer, equal at once
    sgcl::vector<cbor::member> reversed;
    for (size_t i = a.size(); i-- > 0;) {
        reversed.push_back(a.members()[i]);
    }
    EXPECT_EQ(a, cbor::map(reversed));
    EXPECT_EQ(a, cbor(a));
    // a key that differs deep down: not equal, as fast
    sgcl::vector<cbor::member> changed;
    for (size_t i = 0; i < a.size(); ++i) {
        changed.push_back(a.members()[i]);
    }
    changed[0].key = cbor::array({cbor(0), cbor(1)});
    const cbor c = cbor::map(changed);
    EXPECT_FALSE(a == c);
    EXPECT_FALSE(c == a);
    // the first equal key is the one taken, as before: scalar keys too
    EXPECT_TRUE(cbor::map({{cbor(1), cbor(2)}, {cbor::array({cbor(1)}), cbor(3)}}) == cbor::map({{cbor::array({cbor(1)}), cbor(3)}, {cbor(1), cbor(2)}}));
    EXPECT_FALSE(cbor::map({{cbor::array({cbor(1)}), cbor(3)}}) == cbor::map({{cbor::array({cbor(1)}), cbor(4)}}));
    EXPECT_FALSE(cbor::map({{cbor::array({cbor(1)}), cbor(3)}}) == cbor::map({{cbor::tagged(1, cbor(1)), cbor(3)}}));
}

// ---------------------------------------------------------------- protobuf

namespace {
    struct pm_sint {
        sgcl::map<string, int32_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(1).value_zigzag();
        }
    };

    struct pm_fixed {
        sgcl::map<string, uint64_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(1).value_fixed();
        }
    };

    struct pm_bool {
        sgcl::map<bool, int32_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(1);
        }
    };

    struct pm_skey {
        sgcl::map<int64_t, int32_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(1).key_zigzag();
        }
    };

    struct pm_sfixed {
        sgcl::map<int32_t, int32_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(1).key_fixed();
        }
    };

    struct pm_int {
        sgcl::map<int32_t, int32_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(3);
        }
    };

    struct pm_packed {
        sgcl::vector<int32_t> v;
        void describe(field_list& f) {
            f.add("v", v).number(1);
        }
    };

    struct pj {
        float f = 0;
        int32_t foo_bar = 0;
        optional<sgcl::variant<int32_t, string>> choice;
        void describe(field_list& fl) {
            fl.add("f", f).number(1);
            fl.add("foo_bar", foo_bar).number(2);
            fl.add("choice", choice).oneof({"a", "b"}, {3, 4});
        }
    };

    template<class T>
    std::string pb_hex(const T& v) {
        return hex_of(sgcl::span<const byte>(protobuf::encode(v)));
    }
}

TEST(BinaryRepairs, ProtobufMapEntriesAsProtocWritesThem) {
    pm_sint a;
    a.m[sgcl::string("a")] = -1;
    EXPECT_EQ(pb_hex(a), "0a050a01611001");
    pm_fixed b;
    b.m[sgcl::string("a")] = 5;
    EXPECT_EQ(pb_hex(b), "0a0c0a0161110500000000000000");
    pm_bool c;
    c.m[true] = 1;
    EXPECT_EQ(pb_hex(c), "0a0408011001");
    pm_skey d;
    d.m[-2] = 1;
    EXPECT_EQ(pb_hex(d), "0a0408031001");
    pm_sfixed e;
    e.m[-1] = 7;
    EXPECT_EQ(pb_hex(e), "0a070dffffffff1007");
    // and read back
    auto ra = protobuf::decode<pm_sint>(as_span(from_hex("0a050a01611001")));
    ASSERT_TRUE(ra.has_value());
    EXPECT_EQ(ra->m[sgcl::string("a")], -1);
    auto rb = protobuf::decode<pm_fixed>(as_span(from_hex("0a0c0a0161110500000000000000")));
    ASSERT_TRUE(rb.has_value());
    EXPECT_EQ(rb->m[sgcl::string("a")], 5u);
    auto rc = protobuf::decode<pm_bool>(as_span(from_hex("0a0408011001")));
    ASSERT_TRUE(rc.has_value());
    EXPECT_EQ(rc->m[true], 1);
    auto rd = protobuf::decode<pm_skey>(as_span(from_hex("0a0408031001")));
    ASSERT_TRUE(rd.has_value());
    EXPECT_EQ(rd->m[-2], 1);
    auto re = protobuf::decode<pm_sfixed>(as_span(from_hex("0a070dffffffff1007")));
    ASSERT_TRUE(re.has_value());
    EXPECT_EQ(re->m[-1], 7);
    // a key of another wire type than the entry's key field
    auto wrong = protobuf::decode<pm_sfixed>(as_span(from_hex("0a0408011007")));
    ASSERT_FALSE(wrong.has_value());
    EXPECT_EQ(wrong.error().code(), errc::type_mismatch);
}

namespace {
    struct pm_skey32 {
        sgcl::map<int32_t, int32_t> m;
        void describe(field_list& f) {
            f.add("m", m).number(1).key_zigzag();
        }
    };

    struct pm_inner {
        sgcl::map<string, int32_t> e;
        sgcl::vector<int32_t> r;
        void describe(field_list& f) {
            f.add("e", e).number(1);
            f.add("r", r).number(2);
        }
    };

    struct pm_outer {
        pm_inner m;
        void describe(field_list& f) {
            f.add("m", m).number(1);
        }
    };

    struct pm_choice {
        optional<sgcl::variant<pm_inner, int32_t>> c;
        void describe(field_list& f) {
            f.add("c", c).oneof({"x", "y"}, {1, 2});
        }
    };
}

TEST(BinaryRepairs, ProtobufMessageGivenTwiceReadAsOne) {
    // a map in a message given twice: the entries of both, as protoc
    // merges them (the second occurrence's map replaced the first's)
    auto merged = protobuf::decode<pm_outer>(as_span(from_hex("0a070a050a01611001" "0a070a050a01621002")));
    ASSERT_TRUE(merged.has_value()) << merged.error().message().as_string_view();
    ASSERT_EQ(merged->m.e.size(), 2u);
    EXPECT_EQ(merged->m.e[sgcl::string("a")], 1);
    EXPECT_EQ(merged->m.e[sgcl::string("b")], 2);
    // 50 000 occurrences of the message, each one more element of its
    // repeated field: every occurrence re-read all the elements before it
    // (1.25·10^9 element round trips)
    const size_t k = 50000;
    auto occurrences = [](size_t n) {
        std::string wire;
        for (size_t i = 0; i < n; ++i) {
            wire += "\x0a\x02\x10\x01";
        }
        return wire;
    };
    auto r = protobuf::decode<pm_outer>(bytes_view(occurrences(k)));
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->m.r.size(), k);
    // as growth, not against the clock (RULES, tests under load):
    // 4 times the occurrences, about 4 times the time; 16 times before
    EXPECT_LINEAR(occurrences, [](const std::string& w) { return protobuf::decode<pm_outer>(bytes_view(w)).has_value(); },
                  linearity::Options{.n = 2000, .max_n = 1 << 18});
    // a oneof's message alternative given again: merged the same way
    auto alt = protobuf::decode<pm_choice>(as_span(from_hex("0a021001" "0a021002" "0a070a050a01611003")));
    ASSERT_TRUE(alt.has_value());
    ASSERT_TRUE(alt->c.has_value());
    ASSERT_EQ(alt->c->index(), 0u);
    const pm_inner& x = sgcl::get<0>(*alt->c);
    ASSERT_EQ(x.r.size(), 2u);
    EXPECT_EQ(x.r[1], 2);
    EXPECT_EQ(x.e.size(), 1u);
    // another alternative between them: the last run alone
    auto switched = protobuf::decode<pm_choice>(as_span(from_hex("0a021001" "1007" "0a021002")));
    ASSERT_TRUE(switched.has_value());
    ASSERT_EQ(sgcl::get<0>(*switched->c).r.size(), 1u);
}

TEST(BinaryRepairs, ProtobufMapKeysAsProtocReadsThem) {
    // a sint32 key from a varint past 32 bits: its low 32 bits, then
    // unzigzagged (2^32 + 2 is 1; unzigzagged first it was -2147483647)
    auto wide = protobuf::decode<pm_skey32>(as_span(from_hex("0a080882808080101001")));
    ASSERT_TRUE(wide.has_value()) << wide.error().message().as_string_view();
    ASSERT_EQ(wide->m.size(), 1u);
    EXPECT_EQ(wide->m[1], 1);
    // a string key that is no UTF-8: refused as a string field's value is
    auto bad = protobuf::decode<pm_sint>(as_span(from_hex("0a050a01ff1001")));
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().code(), errc::invalid_utf8);
    // many entries of one key: one entry kept, the last
    std::string same;
    for (int i = 0; i < 1000; ++i) {
        same += std::string("\x0a\x05\x0a\x01\x61\x10", 6) + char(i & 0x7F ? i & 0x7F : 1);
    }
    auto one = protobuf::decode<pm_sint>(bytes_view(same));
    ASSERT_TRUE(one.has_value());
    ASSERT_EQ(one->m.size(), 1u);
}

// Run by ProtobufReaderKeepsLittleAnOccurrence in a child process: 16 M
// unpacked occurrences of a repeated int32 (32 MB), the rise of the peak
TEST(BinaryRepairs, ChildProtobufOccurrences) {
    if (!measuring()) {
        return;
    }
    const size_t n = size_t(16) << 20;
    std::string wire;
    wire.reserve(2 * n);
    for (size_t i = 0; i < n; ++i) {
        wire += "\x08\x01";
    }
    const size_t before = own_peak();
    auto r = protobuf::decode<pm_packed>(bytes_view(wire));
    const size_t rise = own_peak() - before;
    if (r && r->v.size() == n && r->v[n - 1] == 1) {
        std::printf("rise=%zu\n", rise);
        std::fflush(stdout);
    }
}

// The same for 16 M entries of one map, each "0a 00" (the default key)
TEST(BinaryRepairs, ChildProtobufMapOccurrences) {
    if (!measuring()) {
        return;
    }
    const size_t n = size_t(16) << 20;
    std::string wire;
    wire.reserve(2 * n);
    for (size_t i = 0; i < n; ++i) {
        wire += std::string("\x0a\x00", 2);
    }
    const size_t before = own_peak();
    auto r = protobuf::decode<pm_sint>(bytes_view(wire));
    const size_t rise = own_peak() - before;
    if (r && r->m.size() == 1) {
        std::printf("rise=%zu\n", rise);
        std::fflush(stdout);
    }
}

TEST(BinaryRepairs, ProtobufReaderKeepsLittleAnOccurrence) {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    GTEST_SKIP() << "a sanitizer's shadow memory counts in the resident memory measured";
#endif
    // a record of 48 bytes for each occurrence and 16 more to sort it: 32
    // MB of fields of two bytes were about 1 GB; now a place of 4 bytes
    // each (64 MB) beside the elements read (64 MB of int32, grown)
    EXPECT_LT(child_peak_rise("ChildProtobufOccurrences"), size_t(400) << 20) << "SIZE_MAX: the child printed no rise (a wrong decode)";
    // the entries of one key: one entry kept, the places of the 16 M occurrences
    EXPECT_LT(child_peak_rise("ChildProtobufMapOccurrences"), size_t(160) << 20) << "SIZE_MAX: the child printed no rise (a wrong decode)";
}

namespace {
    struct pm_list {
        sgcl::vector<pm_inner> items;
        void describe(field_list& f) {
            f.add("items", items).number(1);
        }
    };
}

TEST(BinaryRepairs, ProtobufMergeIntoAMapKeepsItsEntries) {
    // protobuf's merge of a map: entry by entry, the value given winning
    // for a key the map holds; the map was replaced by the entries given
    pm_sint m;
    m.m[sgcl::string("a")] = 1;
    m.m[sgcl::string("b")] = 2;
    pm_sint given;
    given.m[sgcl::string("b")] = 5;
    given.m[sgcl::string("c")] = 7;
    auto r = protobuf::merge(m, protobuf::encode(given));
    ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
    ASSERT_EQ(m.m.size(), 3u);
    EXPECT_EQ(m.m[sgcl::string("a")], 1);
    EXPECT_EQ(m.m[sgcl::string("b")], 5);
    EXPECT_EQ(m.m[sgcl::string("c")], 7);
    // into an empty map: the entries given, as decode reads them
    pm_sint empty;
    ASSERT_TRUE(protobuf::merge(empty, protobuf::encode(given)).has_value());
    EXPECT_EQ(empty.m.size(), 2u);
    // a repeated message merged: the messages held kept in front, read
    // again from their own bytes (their maps and lists whole)
    pm_list held;
    pm_inner one;
    one.e[sgcl::string("a")] = 1;
    one.r.push_back(1);
    held.items.push_back(one);
    pm_list more;
    pm_inner two;
    two.r.push_back(2);
    two.r.push_back(3);
    more.items.push_back(two);
    ASSERT_TRUE(protobuf::merge(held, protobuf::encode(more)).has_value());
    ASSERT_EQ(held.items.size(), 2u);
    EXPECT_EQ(held.items[0].e[sgcl::string("a")], 1);
    ASSERT_EQ(held.items[0].r.size(), 1u);
    EXPECT_EQ(held.items[0].r[0], 1);
    ASSERT_EQ(held.items[1].r.size(), 2u);
    EXPECT_EQ(held.items[1].r[1], 3);
}

TEST(BinaryRepairs, ProtobufMapEntryWithoutKeyTakesTheDefault) {
    auto v = protobuf::decode<pm_int>(as_span(from_hex("1a021000")));
    ASSERT_TRUE(v.has_value()) << v.error().message().as_string_view();
    ASSERT_EQ(v->m.size(), 1u);
    EXPECT_EQ(v->m[0], 0);
    auto empty = protobuf::decode<pm_int>(as_span(from_hex("1a00")));
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(empty->m.size(), 1u);
    auto b = protobuf::decode<pm_bool>(as_span(from_hex("0a021005")));
    ASSERT_TRUE(b.has_value());
    EXPECT_EQ(b->m[false], 5);
}

// Run by ProtobufPackedRunsReadWithoutACopyPerElement in a child process:
// 16 M elements of a byte in one packed run, the rise of the peak printed
TEST(BinaryRepairs, ChildProtobufPackedRun) {
    if (!measuring()) {
        return;
    }
    const size_t n = size_t(16) << 20;
    std::string wire = "\x0a";
    uint64_t len = n;
    while (len >= 0x80) {
        wire += char(uint8_t(len) | 0x80);
        len >>= 7;
    }
    wire += char(len);
    wire.append(n, char(0x01));
    const size_t before = own_peak();
    auto r = protobuf::decode<pm_packed>(bytes_view(wire));
    const size_t rise = own_peak() - before;
    if (r && r->v.size() == n && r->v[n - 1] == 1) {
        std::printf("rise=%zu\n", rise);
        std::fflush(stdout);
    }
}

TEST(BinaryRepairs, ProtobufPackedRunsReadWithoutACopyPerElement) {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    GTEST_SKIP() << "a sanitizer's shadow memory counts in the resident memory measured";
#endif
    // 48 bytes of an occurrence for each element was 768 MB and more (in
    // a child: this process's peak is every earlier test's)
    EXPECT_LT(child_peak_rise("ChildProtobufPackedRun"), size_t(400) << 20) << "SIZE_MAX: the child printed no rise (a wrong decode)";
    // packed and unpacked occurrences of one field, in their order
    auto mixed = protobuf::decode<pm_packed>(as_span(from_hex("0a020102" "0803" "0a00" "0a0104")));
    ASSERT_TRUE(mixed.has_value());
    ASSERT_EQ(mixed->v.size(), 4u);
    EXPECT_EQ(mixed->v[0], 1);
    EXPECT_EQ(mixed->v[2], 3);
    EXPECT_EQ(mixed->v[3], 4);
    // a packed run cut inside a varint
    auto cut = protobuf::decode<pm_packed>(as_span(from_hex("0a0201ff")));
    ASSERT_FALSE(cut.has_value());
    EXPECT_EQ(cut.error().code(), errc::unexpected_end);
}

TEST(BinaryRepairs, ProtoJsonRangeAndDuplicates) {
    auto big = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"f": 1e300})")));
    ASSERT_FALSE(big.has_value());
    EXPECT_EQ(big.error().code(), errc::out_of_range);
    auto text = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"f": "-1e300"})")));
    ASSERT_FALSE(text.has_value());
    EXPECT_EQ(text.error().code(), errc::out_of_range);
    auto fine = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"f": 3.5, "fooBar": 2})")));
    ASSERT_TRUE(fine.has_value());
    EXPECT_EQ(fine->f, 3.5f);
    EXPECT_EQ(fine->foo_bar, 2);
    auto inf = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"f": "Infinity"})")));
    ASSERT_TRUE(inf.has_value());
    auto twice = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"fooBar": 1, "foo_bar": 2})")));
    ASSERT_FALSE(twice.has_value());
    EXPECT_EQ(twice.error().code(), errc::duplicate_key);
    auto two_of_one = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"a": 1, "b": "x"})")));
    ASSERT_FALSE(two_of_one.has_value());
    EXPECT_EQ(two_of_one.error().code(), errc::duplicate_key);
    // FLT_MAX as every runtime writes it (3.4028235e38, a double past
    // FLT_MAX that rounds to it) is in range; what rounds to infinity is not
    pj most;
    most.f = std::numeric_limits<float>::max();
    auto back = protobuf::from_json<pj>(protobuf::to_json(most));
    ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
    EXPECT_EQ(back->f, std::numeric_limits<float>::max());
    auto written = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"f": -3.4028235e38})")));
    ASSERT_TRUE(written.has_value());
    EXPECT_EQ(written->f, -std::numeric_limits<float>::max());
    auto past = protobuf::from_json<pj>(*json::parse(sgcl::string(R"({"f": 3.4028237e38})")));
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().code(), errc::out_of_range);
}

// ---------------------------------------------------------------- ASN.1

namespace {
    // An element parsed from the bytes of the hex text, in a managed copy
    // the element keeps alive (DER's elements view the bytes they were read
    // from: parsed from a temporary std::vector, they outlived it)
    expected<asn1, asn1::error> parse_hex(std::string_view hex, const asn1::options& o = asn1::der) {
        const std::vector<byte> b = from_hex(hex);
        const sgcl::vector<byte> owned(b.begin(), b.end());
        return asn1::parse(owned, o);
    }
}

TEST(BinaryRepairs, Asn1SetByTagsSetOfByEncodings) {
    const asn1 two = asn1::implicit_tag(2, asn1::integer(1));
    const asn1 one = asn1::explicit_tag(1, asn1::null());
    const asn1 zero = asn1::implicit_tag(0, asn1::integer(1));
    // a SET: [0], [1], [2], whatever their encodings (0x80, 0xA1, 0x82)
    EXPECT_EQ(hex_of(asn1::set({two, one, zero}).bytes()), "310a800101a1020500820101");
    // a SET OF: by the encodings
    EXPECT_EQ(hex_of(asn1::set_of({two, one, zero}).bytes()), "310a800101820101a1020500");
    // a tag twice: no SET, a SET OF
    EXPECT_EQ(hex_of(asn1::set({asn1::integer(2), asn1::integer(1)}).bytes()), "3106020101020102");
    EXPECT_EQ(hex_of(asn1::set_of(sgcl::vector<asn1>{asn1::integer(2), asn1::integer(1)}).bytes()), "3106020101020102");
    // the universal class before the context-specific one, a high number after a low one
    const asn1 high = asn1::implicit_tag(31, asn1::integer(1));
    const asn1 five = asn1::explicit_tag(5, asn1::null());
    EXPECT_EQ(hex_of(asn1::set({high, five, asn1::boolean(true)}).bytes()), "310b0101ffa50205009f1f0101");
}

TEST(BinaryRepairs, Asn1ParseTakesASetInAnyOrder) {
    // the owner's decision 2026-10-10, lenient reading and strict writing:
    // parse in DER takes a SET's elements in any order, kept as encoded (as
    // Go and OpenSSL); it refused one in neither of DER's orders before
    auto unsorted = parse_hex("3106020102020101");
    ASSERT_TRUE(unsorted.has_value()) << unsorted.error().message().as_string_view();
    ASSERT_EQ(unsorted->size(), 2u);
    EXPECT_EQ(*(*unsorted)[0].as_int(), 2);   // as encoded
    EXPECT_EQ(*(*unsorted)[1].as_int(), 1);
    EXPECT_EQ(hex_of(unsorted->bytes()), "3106020102020101");   // viewed where it lies, not sorted
    EXPECT_FALSE(unsorted->as_set_of().has_value());   // the schema's reading is strict
    EXPECT_FALSE(unsorted->as_set().has_value());
    // neither order (tags 2, 0, 1; encodings 82.., 80.., a1..)
    auto neither = parse_hex("310a820101800101a1020500");
    ASSERT_TRUE(neither.has_value());
    EXPECT_FALSE(neither->as_set().has_value());
    EXPECT_FALSE(neither->as_set_of().has_value());
    // inside a SEQUENCE too
    auto nested = parse_hex("30083106020102020101");
    ASSERT_TRUE(nested.has_value());
    EXPECT_FALSE((*nested)[0].as_set_of().has_value());
    // in order: the reading strict for its kind takes it
    auto sorted = parse_hex("3106020101020102");
    ASSERT_TRUE(sorted.has_value());
    EXPECT_TRUE(sorted->as_set_of().has_value());
    auto twins = parse_hex("3106020101020101");   // equal elements: non-decreasing
    ASSERT_TRUE(twins.has_value());
    EXPECT_TRUE(twins->as_set_of().has_value());
    // raw takes a SET in the order given, as BER's protocols write it (LDAP's
    // SET OF attributes and values); set and set_of are DER's writers
    const asn1 given = asn1::raw(asn1::tag_class::universal, 17, true, as_span(from_hex("020102020101")));
    EXPECT_EQ(hex_of(given.bytes()), "3106020102020101");
    const asn1 inside = asn1::raw(asn1::tag_class::universal, 16, true, as_span(from_hex("3106020102020101")));
    EXPECT_EQ(hex_of(inside.bytes()), "30083106020102020101");
}

TEST(BinaryRepairs, Asn1WritesDerOrderWhateverItIsGiven) {
    // set by tags, set_of by encodings, whatever order the program gives
    const asn1 s = asn1::set({asn1::implicit_tag(2, asn1::integer(1)), asn1::explicit_tag(1, asn1::null()), asn1::integer(5)});
    EXPECT_EQ(hex_of(s.bytes()), "310a020105a1020500820101");
    EXPECT_TRUE(s.as_set().has_value());
    const asn1 o = asn1::set_of({asn1::integer(300), asn1::integer(-1), asn1::integer(2)});
    EXPECT_EQ(hex_of(o.bytes()), "310a0201020201ff0202012c");
    EXPECT_TRUE(o.as_set_of().has_value());
    // a SET OF read out of order and written again by set_of: in order
    auto read = parse_hex("3106020102020101");
    ASSERT_TRUE(read.has_value());
    sgcl::vector<asn1> elements;
    for (const asn1 e : *read) {
        elements.push_back(e);
    }
    EXPECT_EQ(hex_of(asn1::set_of(elements).bytes()), "3106020101020102");
    // a tag given twice: no SET, written as a SET OF by encodings
    const asn1 twice = asn1::set({asn1::integer(9), asn1::integer(3)});
    EXPECT_EQ(hex_of(twice.bytes()), "3106020103020109");
}

TEST(BinaryRepairs, Asn1SetAndSetOfReadInTheirOwnOrder) {
    // a parse cannot tell a SET from a SET OF (tag 17 both) and takes the
    // elements in any order; the schema asks for its kind and gets that
    // kind's order alone (strict where code asks). Before as_set and
    // as_set_of, nothing read a SET in its kind's order
    // tags 0, 1 ascending; encodings a0.. then 81..: a SET's order only
    auto by_tags = parse_hex("3108a003020105810107");
    ASSERT_TRUE(by_tags.has_value());
    EXPECT_TRUE(by_tags->as_set().has_value());
    EXPECT_FALSE(by_tags->as_set_of().has_value());
    // encodings 80.., 82.., a1.. ascending; tags 0, 2, 1: a SET OF's order only
    auto by_encodings = parse_hex("310a800101820101a1020500");
    ASSERT_TRUE(by_encodings.has_value());
    EXPECT_FALSE(by_encodings->as_set().has_value());
    EXPECT_TRUE(by_encodings->as_set_of().has_value());
    // a SET OF of one tag: equal encodings side by side are in order
    auto twins = parse_hex("3106020101020101");
    ASSERT_TRUE(twins.has_value());
    EXPECT_TRUE(twins->as_set_of().has_value());
    EXPECT_FALSE(twins->as_set().has_value());   // a SET has each tag once
    // [0] IMPLICIT SET and [1] IMPLICIT SET OF: the parse checks no order
    // under a tag of its own; the schema's reading does
    auto implicit_set = parse_hex("a008a003020105810107");
    ASSERT_TRUE(implicit_set.has_value());
    EXPECT_TRUE(implicit_set->as_set().has_value());
    EXPECT_FALSE(implicit_set->as_set_of().has_value());
    auto unsorted_set = parse_hex("a008810107a003020105");
    ASSERT_TRUE(unsorted_set.has_value());
    EXPECT_FALSE(unsorted_set->as_set().has_value());
    auto implicit_set_of = parse_hex("a1060201020201" "01");
    ASSERT_TRUE(implicit_set_of.has_value());
    EXPECT_FALSE(implicit_set_of->as_set_of().has_value());   // 2 before 1
    // read as BER, any order
    auto ber = parse_hex("a008810107a003020105", asn1::ber);
    ASSERT_TRUE(ber.has_value());
    EXPECT_TRUE(ber->as_set().has_value());
    // another type, a primitive, nothing
    EXPECT_FALSE(parse_hex("3003020101")->as_set().has_value());
    EXPECT_FALSE(parse_hex("020101")->as_set_of().has_value());
    EXPECT_FALSE(asn1().as_set().has_value());
    // what set and set_of write is in its own kind's order
    const asn1 s = asn1::set({asn1::explicit_tag(1, asn1::null()), asn1::implicit_tag(2, asn1::integer(1)), asn1::integer(5)});
    EXPECT_TRUE(asn1::parse(s.bytes())->as_set().has_value());
    const asn1 o = asn1::set_of({asn1::integer(300), asn1::integer(2), asn1::integer(-1)});
    EXPECT_TRUE(asn1::parse(o.bytes())->as_set_of().has_value());
}

TEST(BinaryRepairs, Asn1BerRewriteKeepsNoNodePerElement) {
    // the definite form of BER still right
    auto strings = parse_hex("2480040161248004016200000000", asn1::ber);
    ASSERT_TRUE(strings.has_value());
    EXPECT_EQ(hex_of(strings->bytes()), "04026162");
    auto bits = parse_hex("23800302006103020" "4b00000", asn1::ber);
    ASSERT_TRUE(bits.has_value());
    EXPECT_EQ(hex_of(bits->bytes()), "03030461b0");
    auto nested = parse_hex("3080308002010500000000", asn1::ber);
    ASSERT_TRUE(nested.has_value());
    EXPECT_EQ(hex_of(nested->bytes()), "30053003020105");
    auto inside = parse_hex("300a02010124800401610000", asn1::ber);
    ASSERT_TRUE(inside.has_value());   // a definite SEQUENCE holding a string in pieces
    EXPECT_EQ(hex_of(inside->bytes()), "3006020101040161");
    EXPECT_FALSE(asn1::parse(owned(from_hex("300a0201012480040161000002")), asn1::ber).has_value());   // a byte after the element
    auto mixed = parse_hex("3080020101248004016104016200000500" "0000", asn1::ber);
    ASSERT_TRUE(mixed.has_value()) << mixed.error().message().as_string_view();
    EXPECT_EQ(hex_of(mixed->bytes()), "300902010104026162" "0500");
    // 8 million empty OCTET STRINGs in one indefinite SEQUENCE: a node of 56
    // bytes for each was 450 MB (in a child: this process's peak is every
    // earlier test's)
    EXPECT_LT(child_peak_rise("ChildAsn1BerRewrite"), size_t(200) << 20) << "SIZE_MAX: the child printed no rise (a wrong parse)";
}

// Run by Asn1BerRewriteKeepsNoNodePerElement in a child process
TEST(BinaryRepairs, ChildAsn1BerRewrite) {
    if (!measuring()) {
        return;
    }
    const size_t m = size_t(8) << 20;
    std::string ber = "\x30\x80";
    ber.reserve(2 * m + 4);
    for (size_t i = 0; i < m; ++i) {
        ber += '\x04';
        ber += '\0';
    }
    ber += std::string(2, '\0');
    const size_t before = own_peak();
    auto big = asn1::parse(bytes_view(ber), asn1::ber);
    const size_t rise = own_peak() - before;
    if (big && big->size() == m) {
        std::printf("rise=%zu\n", rise);
        std::fflush(stdout);
    }
}

// ---------------------------------------------------------------- uuid

TEST(BinaryRepairs, UuidUrnPrefixInAnyCase) {
    auto a = uuid::parse(sgcl::string("Urn:UUID:f81d4fae-7dec-11d0-a765-00a0c91e6bf6"));
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(*a, *uuid::parse(sgcl::string("f81d4fae-7dec-11d0-a765-00a0c91e6bf6")));
    EXPECT_TRUE(uuid::parse(sgcl::string("uRn:uUiD:f81d4fae-7dec-11d0-a765-00a0c91e6bf6")).has_value());
    EXPECT_FALSE(uuid::parse(sgcl::string("urn:uuix:f81d4fae-7dec-11d0-a765-00a0c91e6bf6")).has_value());
    EXPECT_FALSE(uuid::parse(sgcl::string("urn-uuid:f81d4fae-7dec-11d0-a765-00a0c91e6bf6")).has_value());
}

// ---------------------------------------------------------------- deep_equal

namespace {
    struct rnode {
        int32_t v = 0;
        sgcl::tracked_ptr<rnode> next;
        int32_t rank = 0;   // the order of a set, not a field

        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };

    struct by_rank {
        bool operator()(const sgcl::tracked_ptr<rnode>& a, const sgcl::tracked_ptr<rnode>& b) const noexcept {
            return a->rank < b->rank;
        }
    };

    struct rbag {
        sgcl::sorted_set<sgcl::tracked_ptr<rnode>, by_rank> items;

        void describe(field_list& f) {
            f.add("items", items);
        }
    };

    sgcl::tracked_ptr<rnode> rmake(int32_t v, sgcl::tracked_ptr<rnode> next, int32_t rank) {
        sgcl::tracked_ptr n = make_tracked<rnode>();
        n->v = v;
        n->next = next;
        n->rank = rank;
        return n;
    }
}

TEST(BinaryRepairs, DeepEqualTakesBackFailedTentativeMatches) {
    // a = {P, R}, b = {Q, S}: P and R both lead to Pn (1); Q to Qn (2), S to
    // Sn (1). P against Q assumed (Pn, Qn) and failed; R against Q found the
    // pair assumed and matched: b's Q, whose next holds 2, has no equal in a
    auto pn = rmake(1, nullptr, 0);
    auto qn = rmake(2, nullptr, 0);
    auto sn = rmake(1, nullptr, 0);
    rbag a, b;
    a.items.insert(rmake(5, pn, 1));
    a.items.insert(rmake(5, pn, 2));
    b.items.insert(rmake(5, qn, 1));
    b.items.insert(rmake(5, sn, 2));
    EXPECT_FALSE(deep_equal(a, b));
    EXPECT_FALSE(deep_equal(b, a));
    // and an equal pair still equal
    rbag c;
    c.items.insert(rmake(5, rmake(1, nullptr, 0), 1));
    c.items.insert(rmake(5, rmake(2, nullptr, 0), 2));
    rbag d;
    d.items.insert(rmake(5, rmake(2, nullptr, 0), 1));
    d.items.insert(rmake(5, rmake(1, nullptr, 0), 2));
    EXPECT_TRUE(deep_equal(c, d));
}

namespace {
    // Two roots of the graphs a deep_equal compares, made in one call
    template<class N>
    struct node_pair {
        sgcl::tracked_ptr<N> a, b;
        node_pair(sgcl::tracked_ptr<N> x, sgcl::tracked_ptr<N> y) : a(x), b(y) {}
    };

    struct dnode;

    struct by_drank {
        bool operator()(const sgcl::tracked_ptr<dnode>& a, const sgcl::tracked_ptr<dnode>& b) const noexcept;
    };

    struct dnode {
        int32_t v = 0;
        sgcl::sorted_set<sgcl::tracked_ptr<dnode>, by_drank> s;
        int32_t rank = 0;   // the order of a set, not a field

        void describe(field_list& f) {
            f.add("v", v);
            f.add("s", s);
        }
    };

    bool by_drank::operator()(const sgcl::tracked_ptr<dnode>& a, const sgcl::tracked_ptr<dnode>& b) const noexcept {
        return a->rank < b->rank;
    }

    sgcl::tracked_ptr<dnode> dmake(int32_t v, int32_t rank) {
        sgcl::tracked_ptr n = make_tracked<dnode>();
        n->v = v;
        n->rank = rank;
        return n;
    }
}

TEST(BinaryRepairs, DeepEqualRemembersRefutedPairs) {
    // a: P_i = {P_i+1, F_i+1}; b: Q_i and R_i both {Q_i+1, R_i+1}; the
    // leaves P 1, F 2, Q 1, R 3. P_i against Q_i tries P_i+1 against Q_i+1
    // and then R_i+1, each failing only at the bottom: 2^depth once the
    // failed tentative matches were taken back with nothing remembered
    const int depth = 22;
    auto chains = [](size_t levels) {
        sgcl::tracked_ptr<dnode> p = dmake(1, 1), f = dmake(2, 2);
        sgcl::tracked_ptr<dnode> q = dmake(1, 1), r = dmake(3, 2);
        for (size_t i = 0; i < levels; ++i) {
            sgcl::tracked_ptr<dnode> p2 = dmake(0, 1), f2 = dmake(2, 2);
            p2->s.insert(p);
            p2->s.insert(f);
            sgcl::tracked_ptr<dnode> q2 = dmake(0, 1), r2 = dmake(0, 2);
            q2->s.insert(q);
            q2->s.insert(r);
            r2->s.insert(q);
            r2->s.insert(r);
            p = p2;
            f = f2;
            q = q2;
            r = r2;
        }
        return make_tracked<node_pair<dnode>>(p, q);   // managed: handles never in a std::pair
    };
    const auto pq = chains(depth);
    EXPECT_FALSE(deep_equal(*pq->a, *pq->b));
    // as growth, not against the clock (RULES, tests under load):
    // twice the depth, about twice the time; 2^11 times before (2^11 ->
    // 2^22 tentative matches). Times under 0.1 ms count as 0.1 ms
    EXPECT_LINEAR(chains, [](const auto& c) { return deep_equal(*c->a, *c->b); },
                  linearity::Options{.n = 11, .factor = 2, .max_ratio = 4, .max_n = 22, .resolution = 1e-4});
    // with R's leaf 2, every level equal: an equal pair stays equal
    sgcl::tracked_ptr<dnode> q1 = dmake(1, 1), r1 = dmake(2, 2);
    sgcl::tracked_ptr<dnode> p1 = dmake(1, 1), f1 = dmake(2, 2);
    for (int i = 0; i < depth; ++i) {
        sgcl::tracked_ptr<dnode> q2 = dmake(0, 1), r2 = dmake(0, 2);
        q2->s.insert(q1);
        q2->s.insert(r1);
        r2->s.insert(q1);
        r2->s.insert(r1);
        sgcl::tracked_ptr<dnode> p2 = dmake(0, 1), f2 = dmake(0, 2);
        p2->s.insert(p1);
        p2->s.insert(f1);
        f2->s.insert(p1);
        f2->s.insert(f1);
        q1 = q2;
        r1 = r2;
        p1 = p2;
        f1 = f2;
    }
    EXPECT_TRUE(deep_equal(*p1, *q1));
}

namespace {
    struct cnode;

    struct by_crank {
        bool operator()(const sgcl::tracked_ptr<cnode>& a, const sgcl::tracked_ptr<cnode>& b) const noexcept;
    };

    struct cnode {
        sgcl::tracked_ptr<cnode> next;
        sgcl::sorted_set<sgcl::tracked_ptr<cnode>, by_crank> s;
        int32_t v = 0;
        int32_t rank = 0;   // the order of a set, not a field

        void describe(field_list& f) {
            f.add("next", next);
            f.add("s", s);
            f.add("v", v);
        }
    };

    bool by_crank::operator()(const sgcl::tracked_ptr<cnode>& a, const sgcl::tracked_ptr<cnode>& b) const noexcept {
        return a->rank < b->rank;
    }

    sgcl::tracked_ptr<cnode> cmake(sgcl::tracked_ptr<cnode> next, int32_t v, int32_t rank) {
        sgcl::tracked_ptr n = make_tracked<cnode>();
        n->next = next;
        n->v = v;
        n->rank = rank;
        return n;
    }
}

TEST(BinaryRepairs, DeepEqualRefutesNothingThatLeanedOnAnAssumption) {
    // A = {p, x, q'}, B = {q, y, p'}. p against q assumes (p, q) and
    // compares x with y: e takes y0 through that assumption, e' then finds
    // only y1 and fails, so x against y fails while (p, q) is assumed. p and
    // q differ (v 1 and 2); remembered as unequal, x against y answered no
    // later too, though e matches y1 and e' y0 on their own
    sgcl::tracked_ptr<cnode> x = cmake(nullptr, 0, 2), y = cmake(nullptr, 0, 2);
    sgcl::tracked_ptr<cnode> p = cmake(x, 1, 1), q = cmake(y, 2, 1);
    x->s.insert(cmake(p, 0, 1));    // e
    x->s.insert(cmake(q, 0, 2));    // e'
    y->s.insert(cmake(q, 0, 1));    // y0
    y->s.insert(cmake(p, 0, 2));    // y1
    sgcl::tracked_ptr<cnode> a = cmake(nullptr, 0, 0), b = cmake(nullptr, 0, 0);
    a->s.insert(p);
    a->s.insert(x);
    a->s.insert(cmake(y, 2, 3));    // q'
    b->s.insert(q);
    b->s.insert(y);
    b->s.insert(cmake(x, 1, 3));    // p'
    EXPECT_TRUE(deep_equal(*a, *b));
    EXPECT_TRUE(deep_equal(*b, *a));
    EXPECT_TRUE(deep_equal(*x, *y));
    EXPECT_FALSE(deep_equal(*p, *q));
}


TEST(BinaryRepairs, DeepEqualSharedEqualValuesLeanOnNothing) {
    // the DAG of DeepEqualRemembersRefutedPairs, each node also pointing to
    // one shared value of its side (Ca, Cb: equal, distinct). That pair,
    // found equal first, was noted as an assumption every later comparison
    // leaned on: no failure was remembered, 2^depth again
    const int depth = 22;
    auto chains = [](size_t levels) {
        sgcl::tracked_ptr<cnode> ca = cmake(nullptr, 5, 0), cb = cmake(nullptr, 5, 0);
        sgcl::tracked_ptr<cnode> p = cmake(ca, 1, 1), f = cmake(ca, 2, 2);
        sgcl::tracked_ptr<cnode> q = cmake(cb, 1, 1), r = cmake(cb, 3, 2);
        for (size_t i = 0; i < levels; ++i) {
            sgcl::tracked_ptr<cnode> p2 = cmake(ca, 0, 1), f2 = cmake(ca, 2, 2);
            p2->s.insert(p);
            p2->s.insert(f);
            sgcl::tracked_ptr<cnode> q2 = cmake(cb, 0, 1), r2 = cmake(cb, 0, 2);
            q2->s.insert(q);
            q2->s.insert(r);
            r2->s.insert(q);
            r2->s.insert(r);
            p = p2;
            f = f2;
            q = q2;
            r = r2;
        }
        return make_tracked<node_pair<cnode>>(p, q);   // managed: handles never in a std::pair
    };
    const auto pq = chains(depth);
    EXPECT_FALSE(deep_equal(*pq->a, *pq->b));
    // as growth (RULES, tests under load): twice the depth, about
    // twice the time; 2^11 times before. Times under 0.1 ms count as 0.1 ms
    EXPECT_LINEAR(chains, [](const auto& c) { return deep_equal(*c->a, *c->b); },
                  linearity::Options{.n = 11, .factor = 2, .max_ratio = 4, .max_n = 22, .resolution = 1e-4});
}
