//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The master files net::dns writes (dns::zone::to_string, RFC 1035 §5) and
// the presentation form of its records (dns::record::to_string) read by two
// independent implementations, run, never read: BIND's named-checkzone and
// named-compilezone, and Knot's kzonecheck (Homebrew's bind and knot). The
// zone is testdata/every_type.zone, every record type the module writes in
// the forms of the types' RFCs that break a reader: names with escapes (a
// dot, a space, a quote and the other specials in a label, a decimal
// escape), TXT strings of 255 bytes, with quotes, backslashes and bytes
// past ASCII, the generic form of RFC 3597 (an unknown type, a known type
// written in it, an empty one), TTLs with units, relative and absolute
// names, the origin, long data. Each reader takes what the library wrote,
// and reads it as the same records as the hand-written file: the
// canonical text named-compilezone prints of the library's file equals the
// one it prints of the hand-written file, and so does kzonecheck's. Every
// program runs under the time cap of tests/common/capped_run.h; skipped
// where the programs are absent.
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace ns_test;

namespace {
    std::string tool(const char* name) {
        for (const std::string dir : {"/opt/homebrew/bin/", "/usr/local/bin/", "/usr/bin/"}) {
            if (std::filesystem::exists(dir + name)) {
                return dir + name;
            }
        }
        return {};
    }

    std::string slurp(const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    void write(const std::filesystem::path& p, const std::string& text) {
        std::ofstream(p, std::ios::binary) << text;
    }

    // A reader's canonical text: its comment lines (BIND's "; resign=")
    // left out
    std::string records_only(const std::string& text) {
        std::istringstream in(text);
        std::string line, out;
        while (std::getline(in, line)) {
            if (!line.empty() && line[0] != ';') {
                out += line + "\n";
            }
        }
        return out;
    }

    struct Readers {
        std::string checkzone = tool("named-checkzone");
        std::string compilezone = tool("named-compilezone");
        std::string kzonecheck = tool("kzonecheck");
        int dropped = 0;

        explicit operator bool() const {
            return !checkzone.empty() && !compilezone.empty() && !kzonecheck.empty();
        }

        sgcl_test::capped_run run(const std::string& command) {
            auto r = sgcl_test::run_capped(command, 60);
            if (r.capped) {
                ++dropped;
            }
            return r;
        }

        // named-checkzone's verdict: "OK" and status 0 when it takes the file
        // (-i none: no integrity checks of a zone's delegations and glue;
        // -k ignore: names of hosts not checked, the owners with escapes are none)
        sgcl_test::capped_run check_bind(const std::filesystem::path& file) {
            return run("'" + checkzone + "' -i none -k ignore example.com '" + file.string() + "'");
        }

        // kzonecheck's verdict (-d off: the DNSSEC records' signatures not
        // validated, they sign nothing here)
        sgcl_test::capped_run check_knot(const std::filesystem::path& file) {
            return run("'" + kzonecheck + "' -o example.com -d off '" + file.string() + "'");
        }

        // The records as each reader prints them, canonical
        std::string bind_text(const std::filesystem::path& file) {
            auto r = run("'" + compilezone + "' -i none -k ignore -s full -o - example.com '" + file.string() + "'");
            EXPECT_EQ(r.status, 0) << r.err;
            return records_only(r.out);
        }

        std::string knot_text(const std::filesystem::path& file) {
            auto r = run("'" + kzonecheck + "' -o example.com -d off -p '" + file.string() + "'");
            EXPECT_EQ(r.status, 0) << r.err;
            return records_only(r.out);
        }
    };
}

// The library's master file of the zone: taken by both readers, read as
// the records of the hand-written file
TEST(DnsZoneOracles_Tests, BindAndKnotReadTheMasterFileWritten) {
    Readers rd;
    if (!rd) {
        GTEST_SKIP() << "the oracles are Homebrew's bind (named-checkzone, named-compilezone) and knot (kzonecheck)";
    }
    const auto hand = source_root() / "tests/net/dns_server/testdata/every_type.zone";
    auto z = dns::zone::parse(slurp(hand));
    ASSERT_TRUE(z) << str(z.error().message());
    const std::filesystem::path dir = sgcl_test::scratch_dir("zone_oracles");
    const std::string written = str(z->to_string());
    write(dir / "written.zone", written);
    // each reader takes it
    auto b = rd.check_bind(dir / "written.zone");
    EXPECT_EQ(b.status, 0) << b.out << b.err << "\n" << written;
    EXPECT_NE(b.out.find("OK"), std::string::npos) << b.out;
    auto k = rd.check_knot(dir / "written.zone");
    EXPECT_EQ(k.status, 0) << k.out << k.err << "\n" << written;
    // and reads the records of the hand-written file
    const std::string bind_hand = rd.bind_text(hand);
    const std::string bind_written = rd.bind_text(dir / "written.zone");
    EXPECT_FALSE(bind_hand.empty());
    EXPECT_EQ(bind_written, bind_hand) << written;
    const std::string knot_hand = rd.knot_text(hand);
    const std::string knot_written = rd.knot_text(dir / "written.zone");
    EXPECT_FALSE(knot_hand.empty());
    EXPECT_EQ(knot_written, knot_hand) << written;
    // the records the library holds: the 51 named-compilezone prints of the
    // hand-written file
    EXPECT_EQ(z->size(), 51u);
    std::printf("[ zone oracles ] %zu records; dropped queries: %d\n", z->size(), rd.dropped);
    EXPECT_EQ(rd.dropped, 0) << "a dropped query: a reader past its cap of 60 s";
}

// Each record's line of the presentation form (record::to_string, names
// absolute), gathered into a file: read by both as the same records
TEST(DnsZoneOracles_Tests, BindAndKnotReadEveryRecordsLine) {
    Readers rd;
    if (!rd) {
        GTEST_SKIP() << "the oracles are Homebrew's bind (named-checkzone, named-compilezone) and knot (kzonecheck)";
    }
    const auto hand = source_root() / "tests/net/dns_server/testdata/every_type.zone";
    auto z = dns::zone::parse(slurp(hand));
    ASSERT_TRUE(z) << str(z.error().message());
    std::string lines;
    for (const auto& r : z->records()) {
        lines += str(r.to_string()) + "\n";
        // and each line read back by the library as the record
        const std::string line = str(r.to_string());
        auto again = dns::record::parse(line);
        ASSERT_TRUE(again) << str(r.to_string());
        EXPECT_EQ(str(again->to_string()), str(r.to_string()));
    }
    const std::filesystem::path dir = sgcl_test::scratch_dir("zone_oracles_lines");
    write(dir / "lines.zone", lines);
    auto b = rd.check_bind(dir / "lines.zone");
    EXPECT_EQ(b.status, 0) << b.out << b.err << "\n" << lines;
    auto k = rd.check_knot(dir / "lines.zone");
    EXPECT_EQ(k.status, 0) << k.out << k.err << "\n" << lines;
    EXPECT_EQ(rd.bind_text(dir / "lines.zone"), rd.bind_text(hand)) << lines;
    EXPECT_EQ(rd.knot_text(dir / "lines.zone"), rd.knot_text(hand)) << lines;
    std::printf("[ zone oracles ] %zu lines; dropped queries: %d\n", z->size(), rd.dropped);
    EXPECT_EQ(rd.dropped, 0) << "a dropped query: a reader past its cap of 60 s";
}
