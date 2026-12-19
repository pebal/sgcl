//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::audit_file and verify_audit (DESIGN 625): the chain's fields on a
// fixed fixture (the hashes derived by Python's hashlib, the checkpoint's
// signature checked by openssl pkeyutl when it is there), checkpoints by
// count and by time, a file continued and the ways a continuation is
// refused, rotation keeping the chain across files, a buffered logger's
// batches, a line in parts, a line past 1 MiB, close twice; every kind of
// tampering verify_audit finds, and the cut tail it reports as unsigned; the
// memory of a verification (one line at a time).
#include <tests/slog/common.h>
#include <tests/common/let_go_plain.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <sgcl/slog/audit.h>

#include <algorithm>
#include <csignal>
#include <dirent.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <sys/resource.h>
#include <unistd.h>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
namespace fsys = std::filesystem;

namespace {
    crypto::ed25519::private_key test_key(uint8_t fill = 7) {
        std::vector<uint8_t> seed(32, fill);
        return crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), seed.size())).value();
    }

    std::string read(const fsys::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }

    void write_file(const fsys::path& p, const std::string& s) {
        std::ofstream(p, std::ios::binary | std::ios::trunc) << s;
    }

    std::vector<std::string> lines_of(const std::string& s) {
        std::vector<std::string> out;
        size_t from = 0;
        while (from < s.size()) {
            const size_t nl = s.find('\n', from);
            out.push_back(s.substr(from, nl - from));
            from = nl == std::string::npos ? s.size() : nl + 1;
        }
        return out;
    }

    std::string joined(const std::vector<std::string>& lines) {
        std::string s;
        for (auto& l : lines) {
            s += l + "\n";
        }
        return s;
    }

    expected<size_t, io::error> put(const slog::audit_file& a, const std::string& text) {
        return a.write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    }

    // A file-size limit of the process (RLIMIT_FSIZE, SIGXFSZ ignored): a
    // write past it goes short, then EFBIG — a medium that refuses a write
    // half way. Restored when it goes (nothing else here writes files)
    struct FileSizeLimit {
        rlimit old{};
        void (*old_handler)(int) = SIG_DFL;

        explicit FileSizeLimit(uint64_t bytes) {
            ::getrlimit(RLIMIT_FSIZE, &old);
            old_handler = std::signal(SIGXFSZ, SIG_IGN);
            rlimit l = old;
            l.rlim_cur = rlim_t(bytes);
            ::setrlimit(RLIMIT_FSIZE, &l);
        }

        ~FileSizeLimit() {
            ::setrlimit(RLIMIT_FSIZE, &old);
            std::signal(SIGXFSZ, old_handler);
        }
    };

    slog::audit_report verify(const fsys::path& p, uint8_t key = 7) {
        return slog::verify_audit(string(p.string()), test_key(key).public_key()).value();
    }

    std::string reason(const slog::audit_report& r) {
        return r.broken ? r.broken->reason.str() : "whole";
    }
}

// The fields on a fixture: the hashes as Python's hashlib computes them
// (sha256 of the line's bytes, base64url without padding), the first line's
// prev the hash of the empty text
TEST(SlogAudit_Tests, TheChainsFields) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    slog_test::FixedTime fixed(int64_t(1767225600) * 1000000000);   // 2026-01-01T00:00:00Z
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = duration::zero()}).value();
    ASSERT_TRUE(put(a, "{\"a\":1}\n{}\n"));
    EXPECT_EQ(a.sequence(), 2u);
    ASSERT_TRUE(a.close());
    auto lines = lines_of(read(p));
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], "{\"a\":1,\"audit_seq\":1,\"audit_prev\":\"47DEQpj8HBSa-_TImW-5JCeuQeRkm5NMpJWZG3hSuFU\"}");
    EXPECT_EQ(lines[1], "{\"audit_seq\":2,\"audit_prev\":\"Ija6tRAVJJ8QPycdbZDMvPEKbP_sjyULyWLMAr1nhCA\"}");
    const std::string cp_head = "{\"time\":\"2026-01-01T00:00:00Z\",\"level\":\"INFO\",\"msg\":\"audit checkpoint\",\"audit_seq\":3,\"audit_prev\":\"1tNhWoLEkHgd-4Tb_FGTpv5DZDRBacVbljhXJ38r3qY\",\"audit_sig\":\"";
    ASSERT_EQ(lines[2].substr(0, cp_head.size()), cp_head);
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, 3u);
    EXPECT_EQ(r.signed_through, 3u);
    EXPECT_FALSE(r.tail_unsigned);
    // the signature as OpenSSL reads it: Ed25519 over the text the format names
    const char* openssl = "/opt/homebrew/bin/openssl";
    if (::access(openssl, X_OK) == 0) {
        const std::string sig_text = lines[2].substr(cp_head.size(), 86);
        std::string b64 = sig_text;
        std::replace(b64.begin(), b64.end(), '-', '+');
        std::replace(b64.begin(), b64.end(), '_', '/');
        b64 += "==";
        write_file(dir.path() / "sig.b64", b64 + "\n");
        write_file(dir.path() / "msg", "sgcl-audit-v1\n3\n1tNhWoLEkHgd-4Tb_FGTpv5DZDRBacVbljhXJ38r3qY");
        auto der = test_key().public_key().to_pkix_der();
        std::ofstream(dir.path() / "pub.der", std::ios::binary).write(reinterpret_cast<const char*>(der.data()), std::streamsize(der.size()));
        const std::string d = dir.path().string();
        const std::string cmd = std::string(openssl) + " base64 -d -A -in '" + d + "/sig.b64' -out '" + d + "/sig' && " + openssl + " pkeyutl -verify -pubin -keyform DER -inkey '" + d +
                                "/pub.der' -rawin -in '" + d + "/msg' -sigfile '" + d + "/sig' > /dev/null 2>&1";
        EXPECT_EQ(std::system(cmd.c_str()), 0) << cmd;
    }
}

TEST(SlogAudit_Tests, CheckpointsByCountAndByTime) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    async::manual_clock c;
    c.install();
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 3, .checkpoint_after = duration::zero()}).value();
    for (int i = 0; i < 7; ++i) {
        ASSERT_TRUE(put(a, "{\"i\":" + std::to_string(i) + "}\n"));
    }
    EXPECT_EQ(a.sequence(), 9u);   // 7 records, checkpoints after the 3rd and the 6th
    ASSERT_TRUE(a.close());
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, 10u);     // and the close's
    EXPECT_EQ(r.signed_through, 10u);
    // by time: the first record after checkpoint_after
    const auto q = dir.path() / "timed.log";
    auto t = slog::audit_file::open(string(q.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = minute}).value();
    ASSERT_TRUE(put(t, "{\"a\":1}\n"));
    EXPECT_EQ(t.sequence(), 1u);
    c.advance(61s);
    ASSERT_TRUE(put(t, "{\"a\":2}\n"));
    EXPECT_EQ(t.sequence(), 3u);   // the record and a checkpoint
    ASSERT_TRUE(t.checkpoint());   // one asked for
    EXPECT_EQ(t.sequence(), 4u);
    ASSERT_TRUE(t.close());
    ASSERT_TRUE(t.close());        // twice: nothing more
    EXPECT_EQ(lines_of(read(q)).size(), 4u);   // the last line a checkpoint: none more at close
    EXPECT_FALSE(put(t, "{}\n"));  // closed
}

TEST(SlogAudit_Tests, ContinuedAndRefused) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    {
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        ASSERT_TRUE(put(a, "{\"run\":1}\n"));
        ASSERT_TRUE(a.close());
    }
    {
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        EXPECT_EQ(a.sequence(), 2u);
        ASSERT_TRUE(put(a, "{\"run\":2}\n"));
        ASSERT_TRUE(a.close());
    }
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, 4u);
    const std::string whole = read(p);
    // a last record cut short (a crash in a write): said as such, apart from a change
    write_file(p, whole + "{\"half\":");
    auto cut = slog::audit_file::open(string(p.string()), test_key());
    ASSERT_FALSE(cut);
    EXPECT_EQ(cut.error().code(), io::errc::unexpected_eof);
    // a last line that is no audit line
    write_file(p, whole + "{\"forged\":true}\n");
    EXPECT_FALSE(slog::audit_file::open(string(p.string()), test_key()));
    // a checkpoint forged (a byte of its signature changed), or another key
    std::string forged = whole;
    forged[forged.size() - 5] = forged[forged.size() - 5] == 'A' ? 'B' : 'A';
    write_file(p, forged);
    EXPECT_FALSE(slog::audit_file::open(string(p.string()), test_key()));
    write_file(p, whole);
    EXPECT_FALSE(slog::audit_file::open(string(p.string()), test_key(9)));
    EXPECT_TRUE(slog::audit_file::open(string(p.string()), test_key()));
}

namespace {
    // The descriptors the process holds: the entries of /dev/fd (the
    // listing's own among them, the same in every count)
    int descriptors() {
        int n = 0;
        DIR* d = ::opendir("/dev/fd");
        if (!d) {
            return -1;
        }
        while (::readdir(d)) {
            ++n;
        }
        ::closedir(d);
        return n;
    }
}

// The private key goes at close() (module review C2, DESIGN 1005; RULES
// 3.17): let go of (zeroed) after the last checkpoint, not left in the state
// until the sweep; a checkpoint and a write after it refuse before they reach
// the key, and add no line. Before: the key stayed (the hook did not move)
TEST(SlogAudit_Tests, TheKeyGoesAtClose) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key()).value();
    ASSERT_TRUE(put(a, "{\"n\":1}\n"));
    const uint64_t before = slog::detail::audit_keys_let_go.load();
    ASSERT_TRUE(a.close());
    EXPECT_EQ(slog::detail::audit_keys_let_go.load() - before, 1u);
    const std::string closed = read(p);
    auto c = a.checkpoint();
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), io::errc::closed);
    auto w = put(a, "{\"n\":2}\n");
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), io::errc::closed);
    ASSERT_TRUE(a.close());   // twice: nothing more
    EXPECT_EQ(slog::detail::audit_keys_let_go.load() - before, 1u);
    EXPECT_EQ(read(p), closed);   // no signed line after the close
    // a close whose last line is a checkpoint already (none written) lets go of it too
    auto b = slog::audit_file::open(string(p.string()), test_key()).value();
    ASSERT_TRUE(b.close());
    EXPECT_EQ(slog::detail::audit_keys_let_go.load() - before, 2u);
}

// Dropped without close(), the file's descriptor goes with its state at a
// collection (the collector as the net, RULES §7, DESIGN 1040); the key is
// then zeroed by the sweep, which is what close() is there to avoid
TEST(SlogAudit_Tests, ADroppedFileIsCollectedWithItsDescriptor) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    collector::force_collect(true);
    const int fds = descriptors();
    off_frame([&] {
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        ASSERT_TRUE(put(a, "{\"run\":1}\n"));
        EXPECT_EQ(descriptors(), fds + 1);
    });
    collector::clear_stack();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(descriptors(), fds);
}

// A file let go of unclosed in the middle of a line: the part line (64 KiB
// here, at most MaxLine, 1 MiB) waits for the file's sweep in counted plain
// memory (DESIGN 1419), so that a loop of such files brings the
// collector's cycle by its own growth. Against a control loop of files
// given the same whole line and no part line: the counted bytes a file more
// are, to the byte, what the part line's buffer asked for (its twin: a
// std::string given the same text in one append, the same basic_string),
// and the held bytes a file more are at most what that block takes of the
// heap (tests/common/let_go_plain.h: counted_block, the counted
// allocator's head of 16 bytes included in a library with assertions) and
// the engine's slack. The lines' buffer of a
// write is checked the same way, the whole-line loop against one of files
// only opened: counted, at least the line it wrote (the bytes the write
// added to the file, as out held them before it wrote them) and at most
// twice that and a size step (the string's doubling), so that the buffer
// left on the ordinary allocator shows (the review's mutant of out: 0
// counted bytes, its block of a few hundred bytes uncounted). Before DESIGN
// 1419 the line was on the ordinary allocator: 0 counted bytes a file
TEST(SlogAudit_Tests, AFileLetGoOfMidLineIsCounted) {
    sgcl_test::TempDir dir("sgcl-audit");
    const std::string head = "{\"run\":1}\n";
    const std::string rest = "{\"part\":\"" + std::string(size_t(64) << 10, 'p');
    std::string twin;
    twin.append(rest);
    const size_t block = twin.capacity() + 1;   // what the part line's buffer asks for
    size_t file = 0;
    auto parted = [&](size_t) {
        const auto p = dir.path() / ("audit-" + std::to_string(file++) + ".log");
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        ASSERT_TRUE(put(a, head + rest));
    };
    std::uintmax_t line = 0;   // the bytes the whole line's write added to its file
    auto whole = [&](size_t) {
        const auto p = dir.path() / ("audit-" + std::to_string(file++) + ".log");
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        const std::uintmax_t at_open = fsys::file_size(p);
        const std::string same = head + rest;
        ASSERT_TRUE(put(a, same.substr(0, head.size())));
        line = fsys::file_size(p) - at_open;
    };
    auto opened = [&](size_t) {
        const auto p = dir.path() / ("audit-" + std::to_string(file++) + ".log");
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("audit_part_line", n, parted);
        LetGoPlain c = let_go_plain("audit_whole_line", n, whole);
        LetGoPlain o = let_go_plain("audit_opened", n, opened);
        EXPECT_NEAR(r.counted - c.counted, double(block), 1.0) << "n=" << n;
        EXPECT_LE(r.held - c.held, allocated({block}) + engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
        ASSERT_GT(line, 0u);
        const double lines = c.counted - o.counted;   // the write's buffer, kept for the next write
        EXPECT_GE(lines, double(line)) << "n=" << n;
        EXPECT_LE(lines, 2.0 * double(line) + 32.0) << "n=" << n;
        EXPECT_LE(c.held - o.held, counted_block(size_t(lines)) + engine_slack(c, o)) << "n=" << n << " slack " << engine_slack(c, o);
    }
}

// A file left failed gives both buffers back at once (RULES 3.6 e: freed at
// every end of the work; RULES 4 "Errors"): a part line of 64 KiB held,
// then a checkpoint the medium refuses with the cut refused too (the test
// hook, as when ftruncate is refused), which leaves the file failed. Its
// part line is let go of with it: against a control loop of files failed
// the same way with no part line, the held bytes a file more are at most
// the engine's slack, and the whole held figure a file stays under 4 KiB
// (the file's own small state: its descriptor's records, its path; 432 B
// measured open). Before this test (the review's mutant with
// let_go_of_buffers taken out of the failure paths) a failed file kept its
// part line until its sweep: 80 KiB a file here
TEST(SlogAudit_Tests, AFailedFileHoldsNoBuffer) {
    sgcl_test::TempDir dir("sgcl-audit");
    const std::string head = "{\"run\":1}\n";
    const std::string rest = "{\"part\":\"" + std::string(size_t(64) << 10, 'p');
    size_t file = 0;
    auto failed = [&](bool parted) {
        const auto p = dir.path() / ("failed-" + std::to_string(file++) + ".log");
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        const std::string text = head + rest;
        ASSERT_TRUE(put(a, parted ? text : text.substr(0, head.size())));
        slog::detail::audit_refuse_cut = true;
        {
            FileSizeLimit limit(fsys::file_size(p));   // the checkpoint's line goes no further
            EXPECT_FALSE(a.checkpoint());
        }
        slog::detail::audit_refuse_cut = false;
        EXPECT_FALSE(put(a, "{\"after\":1}\n"));   // failed: every later call returns the failure
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("audit_failed_part_line", n, [&](size_t) { failed(true); });
        LetGoPlain c = let_go_plain("audit_failed_whole_line", n, [&](size_t) { failed(false); });
        EXPECT_LE(r.held - c.held, engine_slack(r, c)) << "n=" << n << " slack " << engine_slack(r, c);
        EXPECT_LT(r.held, 4096.0) << "n=" << n;
        EXPECT_LT(r.counted, 64.0) << "n=" << n;
    }
}

// A line past BufferKeep (64 KiB) gives its room back where it ends: a file
// that wrote one line of 512 KiB and goes on holds no 512 KiB for the rest of
// its work and, let go of, for its sweep. Held a file, counted or not: under
// 32 KiB (the file's own small state and a write's lines). Before DESIGN 1419
// both buffers kept the room of the longest line until the file's sweep (512
// KiB and more a file here)
TEST(SlogAudit_Tests, ALongLineGivesItsRoomBack) {
    sgcl_test::TempDir dir("sgcl-audit");
    const std::string line = "{\"long\":\"" + std::string(size_t(512) << 10, 'l') + "\"}\n";
    size_t file = 0;
    auto one = [&](size_t) {
        const auto p = dir.path() / ("long-" + std::to_string(file++) + ".log");
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        ASSERT_TRUE(put(a, line.substr(0, 1000)));   // a part line, then its rest: the part line's buffer grows
        ASSERT_TRUE(put(a, line.substr(1000)));
        ASSERT_TRUE(put(a, "{\"short\":1}\n"));
    };
    for (size_t n : {size_t(50), size_t(200)}) {
        LetGoPlain r = let_go_plain("audit_after_a_long_line", n, one);
        EXPECT_LT(r.held, double(32 << 10)) << "n=" << n;
    }
}

// A closed file keeps neither buffer: close() gives both back whole (RULES
// 3.6 e: freed at every end of the work), so a loop of closed files let go
// of holds next to nothing for their sweep, counted or not. Before DESIGN
// 1419 a closed file kept its part line until its sweep (64 KiB a file
// here)
TEST(SlogAudit_Tests, AClosedFileHoldsNoBuffer) {
    sgcl_test::TempDir dir("sgcl-audit");
    const std::string part(size_t(64) << 10, 'p');
    size_t file = 0;
    auto one = [&](size_t) {
        const auto p = dir.path() / ("closed-" + std::to_string(file++) + ".log");
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        ASSERT_TRUE(put(a, "{\"run\":1}\n{\"part\":\"" + part));
        ASSERT_TRUE(a.close());
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("audit_closed", n, one);
        EXPECT_LT(r.held, 4096.0) << "n=" << n;
        EXPECT_LT(r.counted, 1024.0) << "n=" << n;
    }
}

// A refused open lets go of what it took, on every error return (module
// review C2 and D2, DESIGN 1005; RULES 3.13, 3.17): the descriptor it opened
// is closed before it returns, the key zeroed — counted with no collection
// between (a collection would close the descriptor late, and hides
// nothing here: 200 refused opens with none). Before: one descriptor and
// one key per refused open, held until a collection
TEST(SlogAudit_Tests, ARefusedOpenLetsGoOfTheFileAndTheKey) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    {
        auto a = slog::audit_file::open(string(p.string()), test_key()).value();
        ASSERT_TRUE(put(a, "{\"run\":1}\n"));
        ASSERT_TRUE(a.close());
    }
    const std::string whole = read(p);
    std::string forged = whole;
    forged[forged.size() - 5] = forged[forged.size() - 5] == 'A' ? 'B' : 'A';
    struct Case {
        const char* what;
        std::string text;
        bool other_key;
    };
    const Case cases[] = {
        {"a record cut short", whole + "{\"half\":", false},
        {"a last line that is no audit line", whole + "{\"forged\":true}\n", false},
        {"a checkpoint forged", forged, false},
        {"a checkpoint of another key", whole, true},
    };
    constexpr int Tries = 50;
    for (const Case& k : cases) {
        write_file(p, k.text);
        collector::force_collect(true);
        const int fds = descriptors();
        const uint64_t keys = slog::detail::audit_keys_let_go.load();
        {
            collector::stepper parked(true);   // no collection between the counts
            parked.advance_to(collector::stepper::phase::start);
            for (int i = 0; i < Tries; ++i) {
                ASSERT_FALSE(slog::audit_file::open(string(p.string()), test_key(k.other_key ? 9 : 7))) << k.what;
            }
            EXPECT_EQ(descriptors(), fds) << k.what;
            EXPECT_EQ(slog::detail::audit_keys_let_go.load() - keys, uint64_t(Tries)) << k.what;
            parked.finish_cycle();
        }
    }
    // a path that does not open: nothing opened, the key let go of all the same
    const uint64_t keys = slog::detail::audit_keys_let_go.load();
    EXPECT_FALSE(slog::audit_file::open(string((dir.path() / "no-such-dir" / "audit.log").string()), test_key()));
    EXPECT_EQ(slog::detail::audit_keys_let_go.load() - keys, 1u);
}

TEST(SlogAudit_Tests, RotationKeepsTheChain) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = duration::zero(), .rotation = {.max_size = 700, .keep = 0}}).value();
    for (int i = 0; i < 12; ++i) {
        ASSERT_TRUE(put(a, "{\"record\":" + std::to_string(i) + ",\"padding\":\"" + std::string(40, 'x') + "\"}\n"));
    }
    ASSERT_TRUE(a.close());
    std::vector<std::string> rotated;
    for (auto& e : fsys::directory_iterator(dir.path())) {
        const std::string n = e.path().filename().string();
        if (n.rfind("audit.log.", 0) == 0) {
            rotated.push_back(e.path().string());
        }
    }
    std::sort(rotated.begin(), rotated.end());
    ASSERT_GE(rotated.size(), 2u);
    vector<string> files;
    for (auto& f : rotated) {
        files.push_back(string(f));
    }
    files.push_back(string(p.string()));
    auto r = slog::verify_audit(files, test_key().public_key()).value();
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_FALSE(r.tail_unsigned);
    EXPECT_GE(r.records, 12u + 2 * rotated.size());
    // a file missing from the list, the files out of order
    vector<string> missing = files;
    missing.erase(missing.begin() + 1);
    auto m = slog::verify_audit(missing, test_key().public_key()).value();
    ASSERT_TRUE(m.broken);
    EXPECT_NE(m.broken->reason.str().find("does not continue"), std::string::npos) << reason(m);
    vector<string> swapped = files;
    std::swap(swapped[0], swapped[1]);
    auto s = slog::verify_audit(swapped, test_key().public_key()).value();
    ASSERT_TRUE(s.broken);
    EXPECT_NE(s.broken->reason.str().find("starts in an earlier file"), std::string::npos) << reason(s);
}

TEST(SlogAudit_Tests, ThroughABufferedLogger) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 10}).value();
    {
        slog::logger log(slog::options{.out = a, .json = true, .buffered = true});
        for (int i = 0; i < 25; ++i) {
            log.info("request", "id", i, "token", "secret-value");
        }
        log.flush();
    }
    ASSERT_TRUE(a.close());
    const std::string text = read(p);
    EXPECT_EQ(text.find("secret-value"), std::string::npos);   // the default redaction on the way
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, 25u + 2 + 1);
}

TEST(SlogAudit_Tests, PartLinesAndLongLines) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key()).value();
    ASSERT_TRUE(put(a, "{\"a\":"));
    EXPECT_EQ(a.sequence(), 0u);   // held until its newline
    ASSERT_TRUE(put(a, "1}\n"));
    EXPECT_EQ(a.sequence(), 1u);
    const std::string big = "{\"x\":\"" + std::string((size_t(1) << 20) - 7, 'y') + "\"}\n";   // 1 MiB + 1 with its newline
    ASSERT_EQ(big.size(), (size_t(1) << 20) + 2);
    auto refused = put(a, big);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), io::errc::line_too_long);
    EXPECT_EQ(a.sequence(), 1u);
    auto no_object = put(a, "plain text\n");
    ASSERT_FALSE(no_object);
    EXPECT_EQ(no_object.error().code(), std::errc::invalid_argument);
    ASSERT_TRUE(put(a, "{\"b\":2}\n"));
    ASSERT_TRUE(a.close());
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, 3u);
}

namespace {
    // The async forms in a task: each record its own form
    async::task<bool> async_forms(slog::audit_file a) {
        bool ok = true;
        ok &= bool(co_await a.async_write(string("{\"form\":\"async string\"}\n")));
        ok &= bool(co_await a.async_write("{\"form\":\"async literal\"}\n"));
        for (char c : std::string_view("{\"form\":\"async byte\"}\n")) {
            ok &= bool(co_await a.async_write(byte(c)));
        }
        const string raw("{\"form\":\"async bytes\"}\n");   // bytes with their owner: the slice holds it
        ok &= bool(co_await a.async_write(slice<const byte>(raw)));
        const std::string two = "{\"form\":\"async copy 1\"}\n{\"form\":\"async copy 2\"}\n";
        auto copied = co_await a.async_copy_from(io::buffer(string(two)));
        ok &= copied && *copied == two.size();
        co_return ok;
    }
}

// Every write form of the mixin reaches the chain (docs agent of c1-g1: the
// class's write hid the mixin's text and byte forms, and no async_write was
// there, so only copy_from compiled): a string, a literal, a C string, a
// string_view, a text slice, one byte at a time, the bytes, copy_from, and
// their async forms (the bytes written on the blocking pool); each record
// hashed into the chain in its order whatever form wrote it, the file
// verifying whole. On the old code this test does not compile
TEST(SlogAudit_Tests, EveryWriteFormKeepsTheChain) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = duration::zero()}).value();
    std::vector<std::string> forms;
    auto expect_written = [&](const char* form, const expected<size_t, io::error>& w, size_t size) {
        forms.push_back(form);
        ASSERT_TRUE(w) << form;
        EXPECT_EQ(*w, size) << form;
    };
    const auto line = [](const char* form) {
        return "{\"form\":\"" + std::string(form) + "\"}\n";
    };
    expect_written("string", a.write(string(line("string"))), line("string").size());
    expect_written("literal", a.write("{\"form\":\"literal\"}\n"), line("literal").size());
    const char* c_string = "{\"form\":\"c string\"}\n";
    expect_written("c string", a.write(c_string), line("c string").size());
    const std::string view_text = line("string_view");
    expect_written("string_view", a.write(std::string_view(view_text)), view_text.size());
    const std::string slice_text = line("text slice");
    const string slice_owner(slice_text);
    expect_written("text slice", a.write(slice_owner.as_slice()), slice_text.size());
    for (char c : line("byte")) {
        auto w = a.write(byte(c));
        ASSERT_TRUE(w);
        EXPECT_EQ(*w, 1u);
    }
    forms.push_back("byte");
    EXPECT_EQ(a.sequence(), forms.size());   // each line chained when its newline came
    const std::string raw = line("bytes");
    expect_written("bytes", a.write(span<const byte>(reinterpret_cast<const byte*>(raw.data()), raw.size())), raw.size());
    expect_written("copy 1", a.copy_from(io::buffer(string(line("copy 1") + line("copy 2")))), 2 * line("copy 1").size());
    forms.push_back("copy 2");
    EXPECT_EQ(a.sequence(), forms.size());
    ASSERT_TRUE(async::spawn(async_forms(a)).wait());
    for (const char* f : {"async string", "async literal", "async byte", "async bytes", "async copy 1", "async copy 2"}) {
        forms.push_back(f);
    }
    EXPECT_EQ(a.sequence(), forms.size());
    ASSERT_TRUE(a.close());
    auto lines = lines_of(read(p));
    ASSERT_EQ(lines.size(), forms.size() + 1);   // and the close's checkpoint
    for (size_t i = 0; i < forms.size(); ++i) {
        const std::string head = "{\"form\":\"" + forms[i] + "\",\"audit_seq\":" + std::to_string(i + 1) + ",";
        EXPECT_EQ(lines[i].substr(0, head.size()), head) << i;
    }
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, forms.size() + 1);
    EXPECT_EQ(r.signed_through, forms.size() + 1);
}

// A moved-from key is refused when open starts, with the logic_error of a
// moved-from key, before the file is touched: an empty or missing file too
// (fix-g1-small; old: the key was taken and the logic_error came from the
// first checkpoint's signature, inside a write, the file made)
TEST(SlogAudit_Tests, AMovedFromKeyIsRefusedAtOpen) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto key = test_key();
    auto taken = std::move(key);
    EXPECT_THROW((void)slog::audit_file::open(string(p.string()), std::move(key), {.checkpoint_every = 1}), std::logic_error);
    EXPECT_FALSE(fsys::exists(p));   // nothing made
    write_file(p, "");
    EXPECT_THROW((void)slog::audit_file::open(string(p.string()), std::move(key), {.checkpoint_every = 1}), std::logic_error);
    EXPECT_EQ(fsys::file_size(p), 0u);
    // the key that was moved into works as ever
    auto a = slog::audit_file::open(string(p.string()), std::move(taken), {.checkpoint_every = 1}).value();
    ASSERT_TRUE(put(a, "{\"a\":1}\n"));
    ASSERT_TRUE(a.close());
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
}

// A write the medium refuses half way (review of fix-g1-small, C1): the
// error, the part of the record cut back off the file and the chain's state
// back to the last whole line, so the next record is chained on what the file
// holds and the file verifies whole (old: the cut bytes stayed, the sequence
// and hash went on past the lost line, the next write said ok and the file
// broke at "line 4 has the sequence 5, 4 expected"). A checkpoint refused the
// same way
TEST(SlogAudit_Tests, AFailedWriteIsCutBackAndTheChainGoesOn) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = duration::zero()}).value();
    ASSERT_TRUE(put(a, "{\"n\":1}\n{\"n\":2}\n{\"n\":3}\n"));
    const uint64_t whole = fsys::file_size(p);
    {
        FileSizeLimit limit(whole + 40);
        auto w = put(a, "{\"big\":\"" + std::string(100, 'b') + "\"}\n");
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().code(), std::errc::file_too_large);
        EXPECT_EQ(fsys::file_size(p), whole);   // the 40 bytes that went in, cut back
        EXPECT_EQ(a.sequence(), 3u);
        EXPECT_FALSE(a.checkpoint());            // a checkpoint line does not fit either
        EXPECT_EQ(fsys::file_size(p), whole);
        EXPECT_EQ(a.sequence(), 3u);
    }
    ASSERT_TRUE(put(a, "{\"after\":1}\n"));
    EXPECT_EQ(a.sequence(), 4u);
    ASSERT_TRUE(a.close());
    auto lines = lines_of(read(p));
    ASSERT_EQ(lines.size(), 5u);
    const std::string head = "{\"after\":1,\"audit_seq\":4,";
    EXPECT_EQ(lines[3].substr(0, head.size()), head);
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_EQ(r.records, 5u);
    EXPECT_EQ(r.signed_through, 5u);
}

// A cut that fails (the test hook: as when ftruncate is refused) leaves the
// file failed: the error from every later write, checkpoint and close, never
// a record chained after a part line; the part line is the tail_cut of
// verify_audit (the whole lines verified), and open says so
// (unexpected_eof) until the program cuts the file back to its last newline
TEST(SlogAudit_Tests, ACutThatFailsLeavesTheFileFailed) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = duration::zero()}).value();
    ASSERT_TRUE(put(a, "{\"n\":1}\n{\"n\":2}\n{\"n\":3}\n"));
    const uint64_t whole = fsys::file_size(p);
    slog::detail::audit_refuse_cut = true;
    {
        FileSizeLimit limit(whole + 40);
        EXPECT_FALSE(put(a, "{\"big\":\"" + std::string(100, 'b') + "\"}\n"));
    }
    slog::detail::audit_refuse_cut = false;
    EXPECT_EQ(fsys::file_size(p), whole + 40);
    auto later = put(a, "{\"after\":1}\n");
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), std::errc::file_too_large);   // the first error, kept
    EXPECT_FALSE(a.checkpoint());
    EXPECT_FALSE(a.close());
    EXPECT_EQ(fsys::file_size(p), whole + 40);   // nothing after the part line
    auto r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_TRUE(r.tail_cut);
    EXPECT_EQ(r.records, 3u);
    EXPECT_TRUE(r.tail_unsigned);
    auto again = slog::audit_file::open(string(p.string()), test_key());
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), io::errc::unexpected_eof);
    fsys::resize_file(p, whole);   // the program's call: cut back to the last newline
    auto b = slog::audit_file::open(string(p.string()), test_key()).value();
    EXPECT_EQ(b.sequence(), 3u);
    ASSERT_TRUE(put(b, "{\"after\":2}\n"));
    ASSERT_TRUE(b.close());
    r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_FALSE(r.tail_cut);
    EXPECT_EQ(r.records, 5u);
}

// A record cut short at the end of an earlier file is a break (a rotated
// file ends whole, in its checkpoint); at the end of the last one, tail_cut
TEST(SlogAudit_Tests, ACutTailOnlyAtTheEnd) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 0, .checkpoint_after = duration::zero()}).value();
    ASSERT_TRUE(put(a, "{\"n\":1}\n"));
    ASSERT_TRUE(a.close());
    const std::string first = read(p);
    const auto q = dir.path() / "second.log";
    write_file(q, "{\"n\":");
    write_file(p, first + "{\"cut\":");
    auto r = slog::verify_audit(vector<string>{string(p.string()), string(q.string())}, test_key().public_key()).value();
    ASSERT_TRUE(r.broken);
    EXPECT_NE(reason(r).find("cut short"), std::string::npos);
    EXPECT_FALSE(r.tail_cut);
    r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_TRUE(r.tail_cut);
    EXPECT_EQ(r.records, 2u);
}

// Every kind of change found, at or before the line changed
TEST(SlogAudit_Tests, Tampering) {
    sgcl_test::TempDir dir("sgcl-audit");
    const auto p = dir.path() / "audit.log";
    auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 4}).value();
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(put(a, "{\"i\":" + std::to_string(i) + "}\n"));
    }
    ASSERT_TRUE(a.close());
    const auto lines = lines_of(read(p));   // 10 records, checkpoints after 4 and 8, the close's: 13
    ASSERT_EQ(lines.size(), 13u);
    auto with = [&](std::vector<std::string> l) {
        write_file(p, joined(l));
        return verify(p);
    };
    // a byte of a record
    auto l = lines;
    l[1][5] = '7';
    auto r = with(l);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 3u) << reason(r);   // the next line's audit_prev
    // a byte of audit_prev
    l = lines;
    l[2][l[2].size() - 5] = l[2][l[2].size() - 5] == 'A' ? 'B' : 'A';
    r = with(l);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 3u) << reason(r);
    // a byte of a signature (line 5 is the first checkpoint)
    l = lines;
    l[4][l[4].size() - 10] = l[4][l[4].size() - 10] == 'A' ? 'B' : 'A';
    r = with(l);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 5u) << reason(r);
    EXPECT_NE(reason(r).find("signature"), std::string::npos);
    // a line deleted, one inserted, two swapped
    l = lines;
    l.erase(l.begin() + 2);
    r = with(l);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 3u) << reason(r);
    l = lines;
    l.insert(l.begin() + 2, l[1]);
    r = with(l);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 3u) << reason(r);
    l = lines;
    std::swap(l[1], l[2]);
    r = with(l);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 2u) << reason(r);
    // the tail cut after a checkpoint: whole, the records after it unsigned
    l = lines;
    l.resize(11);   // through the record after the second checkpoint
    r = with(l);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_TRUE(r.tail_unsigned);
    EXPECT_EQ(r.signed_through, 10u);
    EXPECT_EQ(r.records, 11u);
    // a line cut short at the end: the tail cut (a crash in a write), not a
    // break; the whole lines before it verified, the cut one not counted
    write_file(p, joined(lines).substr(0, joined(lines).size() - 3));
    r = verify(p);
    EXPECT_FALSE(r.broken) << reason(r);
    EXPECT_TRUE(r.tail_cut);
    EXPECT_EQ(r.records, lines.size() - 1);
    // another key
    write_file(p, joined(lines));
    r = verify(p, 9);
    ASSERT_TRUE(r.broken);
    EXPECT_EQ(r.broken->line, 5u) << reason(r);
    // a line past 1 MiB: a break, never held whole
    write_file(p, joined(lines) + std::string((size_t(1) << 20) + 10, 'z') + "\n");
    r = verify(p);
    ASSERT_TRUE(r.broken);
    EXPECT_NE(reason(r).find("past 1 MiB"), std::string::npos);
    // a file that cannot be read: an error
    EXPECT_FALSE(slog::verify_audit(string((dir.path() / "none").string()), test_key().public_key()));
}

// A verification holds one line at a time: its peak does not grow with the
// file, and nothing is allocated per line (the hash on the stack). Managed
// memory is counted in Debug only
TEST(SlogAudit_Tests, VerifyMemoryPerLine) {
    sgcl_test::TempDir dir("sgcl-audit");
    auto make = [&](size_t n) {
        const auto p = dir.path() / ("v" + std::to_string(n) + ".log");
        if (!fsys::exists(p)) {
            auto a = slog::audit_file::open(string(p.string()), test_key(), {.checkpoint_every = 100, .sync = false}).value();
            std::string batch;
            for (size_t i = 0; i < n; ++i) {
                batch += "{\"i\":" + std::to_string(i) + ",\"text\":\"a record of a typical length\"}\n";
            }
            (void)put(a, batch);
            (void)a.close();
        }
        return string(p.string());
    };
    EXPECT_MEMORY_LINEAR(make,
                         [](const string& p) { return slog::verify_audit(p, test_key().public_key()).value().records; },
                         // per line: nothing (a checkpoint's signed text every 100 lines, ~40 bytes); the bound
                         // as the sketch states it, the peak a constant (the buffers of one line and one read)
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 1, .allocated_per_unit = 64});
}
