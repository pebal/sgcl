//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions of net::sftp shown
// on the code as it is, each test stating the bound the fixed code must
// meet. B7: the server's per-session input buffer (256 KiB zeroed at the
// start, doubled past the declared length of a large packet, never cut back
// from exactly 512 KiB); B8: the client's read_file reserving the size a
// server's STAT declares before any byte of the file came; B19: the test
// tree in memory (MemoryFs) making 16 MiB from a request of a few bytes,
// which the sftp_server fuzz replay flags. The server's session is run on
// the test thread (serve_session over a channel of an ssh connection fed
// from a string, as tests/net/ssh/audit_fixes.cpp drives one), so that the
// thread's meter sees its buffers; the client's buffer is read as its
// capacity. Disabled until the fix; the coordinator runs them by name.
#include <tests/net/ssh/audit_helpers.h>
#include <src/txt/tab_writer_state.h>
#include <src/net/sftp/detail/server_core.h>
#include <src/net/sftp/server_state.h>
#include <src/net/sftp/detail/protocol.h>
#include <tests/net/sftp/tree_helpers.h>
#include <src/io/fs_file_state.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/net/sftp.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>
#include <src/net/ssh/server_state.h>

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

using namespace sgcl;
using namespace sgcl_ssh_test;
using namespace sgcl_ssh_audit;

namespace {
    namespace sd = sgcl::net::sftp::detail;
    namespace shd = sgcl::net::ssh::detail;

    // A file of the survey's tree: its writes taken and dropped when asked
    // (nothing stored, so that a file's bytes do not count as the
    // session's), a call after each write, the size "big" is said to have
    struct SftpSurveyFile final : io::detail::FsFileState {
    public:
        using families = sgcl::families<io::family::closer>;

        SftpSurveyFile(io::fs_file f, const string& n, uint64_t claimed, bool drop, tracked_ptr<function<void()>> after) noexcept
        : FsFileState(n)
        , in(std::move(f))
        , claimed(claimed)
        , drop_writes(drop)
        , after_write(std::move(after)) {
        }

        expected<size_t, io::error> read_at(span<byte> b, uint64_t off) override {
            return in.read_at(b, off);
        }
        expected<size_t, io::error> write_at(span<const byte> d, uint64_t off) override {
            auto r = drop_writes ? expected<size_t, io::error>(d.size()) : in.write_at(d, off);
            if (*after_write) {
                (*after_write)();
            }
            return r;
        }
        expected<io::file_info, io::error> stat() override {
            auto s = in.stat();
            if (s && claimed) {
                s->size = claimed;
            }
            return s;
        }
        expected<void, io::error> set_info(const io::info_change& c) override {
            return in.set_info(c);
        }
        expected<void, io::error> sync() override {
            return in.sync();
        }
        expected<void, io::error> close() override {
            return in.close();
        }

        io::fs_file in;
        uint64_t claimed;
        bool drop_writes;
        tracked_ptr<function<void()>> after_write;   // the survey's, shared
    };

    // A tree in memory behind calls the survey watches (an io::fs of the
    // test's: DESIGN 625): a size claimed for "big" past its bytes, writes
    // taken and dropped, a call after each write, and the thread's
    // unmanaged bytes held (the meter's counters, memory_meter_internal.h)
    // noted at the first lstat of "/probe1" and of "/probe2" (the resolve's
    // walk looks at each component with lstat)
    struct SftpSurveyFs {
    public:
        using families = sgcl::families<io::family::file_system>;

        io::fs in = sftp_test::memory_tree();
        uint64_t claimed = 0;   // the size lstat and fstat say "big" has; 0: its own
        bool drop_writes = false;
        tracked_ptr<function<void()>> after_write = make_tracked<function<void()>>();   // shared with the files it opens: a managed object
        struct Probes {
            int64_t live[2] = {};
            bool probed[2] = {false, false};
        };
        tracked_ptr<Probes> probes = make_tracked<Probes>();   // shared with the copies of the tree the server keeps

        static bool ends_with(std::string_view v, const char* tail) {
            const size_t n = std::char_traits<char>::length(tail);
            return v.size() >= n && v.compare(v.size() - n, n, tail) == 0;
        }

        expected<io::file_info, io::error> stat(string_view n) const {
            auto s = in.stat(n);
            if (s && claimed && ends_with(n, "big")) {
                s->size = claimed;
            }
            return s;
        }
        expected<vector<io::directory_entry>, io::error> read_dir(string_view n) const {
            return in.read_dir(n);
        }
        expected<vector<byte>, io::error> read_file(string_view n) const {
            return in.read_file(n);
        }
        expected<io::file_info, io::error> lstat(string_view n) const {
            for (int i = 0; i < 2; ++i) {
                if (!probes->probed[i] && ends_with(n, i == 0 ? "probe1" : "probe2")) {
                    auto* k = memory_meter_detail::thread_counters();
                    probes->live[i] = k ? k->live.load(std::memory_order_relaxed) : 0;
                    probes->probed[i] = true;
                }
            }
            auto s = in.lstat(n);
            if (s && claimed && ends_with(n, "big")) {
                s->size = claimed;
            }
            return s;
        }
        expected<string, io::error> read_link(string_view n) const {
            return in.read_link(n);
        }
        expected<io::fs_file, io::error> open_file(const string& n, const io::open_mode& m) const {
            auto f = in.open_file(n, m);
            if (!f) {
                return f;
            }
            return io::detail::FsFileAccess::make(tracked_ptr<io::detail::FsFileState>(
                make_tracked<SftpSurveyFile>(*f, n, ends_with(n, "big") ? claimed : 0, drop_writes, after_write)));
        }
        expected<void, io::error> write_file(string_view n, const slice<const byte>& d) const {
            return in.write_file(n, d);
        }
        expected<void, io::error> mkdir(string_view n) const {
            return in.mkdir(n);
        }
        expected<void, io::error> mkdir(string_view n, io::permissions p) const {
            return in.mkdir(n, p);
        }
        expected<void, io::error> remove(string_view n) const {
            return in.remove(n);
        }
        expected<void, io::error> rename(string_view a, string_view b) const {
            return in.rename(a, b);
        }
        expected<void, io::error> rename(string_view a, string_view b, bool replace) const {
            return in.rename(a, b, replace);
        }
        expected<void, io::error> symlink(const string& t, string_view n) const {
            return in.symlink(t, n);
        }
        expected<void, io::error> link(string_view a, string_view n) const {
            return in.link(a, n);
        }
        expected<void, io::error> set_info(string_view n, const io::info_change& c, bool follow) const {
            return in.set_info(n, c, follow);
        }
        expected<io::disk_space, io::error> space(string_view n) const {
            return in.space(n);
        }
    };

    // A request's packet framed as the client sends it: its length, then it
    std::string sftp_survey_frame(const sd::Bytes& p) {
        std::string s;
        const uint32_t n = uint32_t(p.size());
        s.push_back(char(n >> 24));
        s.push_back(char(n >> 16));
        s.push_back(char(n >> 8));
        s.push_back(char(n));
        s.append(reinterpret_cast<const char*>(p.data()), p.size());
        return s;
    }

    std::string sftp_survey_init() {
        sd::Bytes b;
        sd::Writer w(b);
        w.u8(sd::FxpInit).u32(3);
        return sftp_survey_frame(b);
    }

    std::string sftp_survey_stat(uint32_t id, std::string_view path) {
        sd::Bytes b;
        sd::Writer w(b);
        w.u8(sd::FxpStat).u32(id).string(path);
        return sftp_survey_frame(b);
    }

    std::string sftp_survey_open(uint32_t id, std::string_view path) {
        sd::Bytes b;
        sd::Writer w(b);
        w.u8(sd::FxpOpen).u32(id).string(path).u32(sd::FxfWrite | sd::FxfCreat);
        sd::write_attrs(w, sd::Attrs{});
        return sftp_survey_frame(b);
    }

    // A WRITE of the first handle a session gives out (ServerCore numbers
    // them from 1, as 4 bytes big-endian: units.cpp reads 4-byte handles)
    std::string sftp_survey_write(uint32_t id, uint64_t offset, size_t n) {
        const uint8_t handle[4] = {0, 0, 0, 1};
        sd::Bytes b;
        sd::Writer w(b);
        w.u8(sd::FxpWrite).u32(id).string(handle, 4).u64(offset).string(std::string(n, 'w'));
        return sftp_survey_frame(b);
    }

    // The server's end of an SFTP session without a socket: a connection
    // whose writes are kept (FeedConn), a session channel of it whose input
    // is what the test delivers, its peer's window wide open so that the
    // replies never wait
    struct SftpSurveyChannel {
        tracked_ptr<FeedConn> f = feed();
        tracked_ptr<shd::ServerConn> c = make_tracked<shd::ServerConn>(as_connection(f), server_settings());
        tracked_ptr<shd::ServerSessionChannel> ch;

        SftpSurveyChannel() {
            c->authenticated.store(true);
            // a window of 64 MiB: no WINDOW_ADJUST goes out while the session reads (one at half of it)
            ch = make_tracked<shd::ServerSessionChannel>(tracked_ptr<shd::SshConn>(c), 0u, "session", uint32_t(64) << 20, 32768u);
            ch->kind = net::ssh::session_kind::subsystem;
            ch->command = "sftp";
            ch->opened = true;
            ch->remote_window = uint64_t(1) << 40;
            ch->remote_max_packet = 32768;
        }

        SftpSurveyChannel(const SftpSurveyChannel&) = delete;

        ~SftpSurveyChannel() {
            c->fail_with(io::error(io::errc::closed, "test"));
        }

        void deliver(const std::string& bytes) {
            EXPECT_TRUE(ch->deliver(0, reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
        }

        // The client's EOF: the session's read gives 0 once the input is read
        void end_input() {
            {
                std::lock_guard<std::mutex> g(ch->m);
                ch->eof_in = true;
            }
            ch->wake();
        }

        net::ssh::server_session session() const {
            return shd::ServerSessionAccess::make(ch);
        }
    };

    int64_t sftp_survey_live() {
        auto* k = memory_meter_detail::thread_counters();
        return k ? k->live.load(std::memory_order_relaxed) : 0;
    }

    // A server of the module's on the loopback whose sessions serve a
    // SftpSurveyFs where "big" holds 10 bytes and is said to hold `claimed`
    struct SftpSurveyLyingServer {
        net::ssh::server srv;
        uint16_t port = 0;

        explicit SftpSurveyLyingServer(uint64_t claimed, std::string content = "0123456789") {
            srv.host_keys = {key("ed25519")};
            srv.no_client_auth = true;
            srv.handle([claimed, content](net::ssh::server_session s) {
                if (s.subsystem() == "sftp") {
                    tracked_ptr<SftpSurveyFs> fs = make_tracked<SftpSurveyFs>();
                    sftp_test::put(fs->in, "big", content);
                    sftp_test::put(fs->in, "same", content);   // the same bytes, its own size told (B8's control)
                    fs->claimed = claimed;
                    (void)sd::serve_session(s, io::fs(fs), net::sftp::server_options{}, sgcl::string("/survey"));
                }
            });
            auto l = *net::tcp::listen("127.0.0.1:0");
            port = l.local_endpoint().port();
            async::go(serve_task(srv, l));
        }

        SftpSurveyLyingServer(const SftpSurveyLyingServer&) = delete;

        ~SftpSurveyLyingServer() {
            srv.close();
        }
    };
}

// memory survey B7: measured 575 KB held by an idle session beyond a bare ServerCore (the 256 KiB zeroed input among it) on 675b0e0e2; fixed by fix-mem-pb: 64 KiB input (Release)
// A session that only says INIT and asks one STAT, then ends: the session's
// unmanaged bytes held at that STAT (the thread's live bytes at the tree's
// lstat of "/probe1" minus those when the meter began, on the test thread
// where serve_session runs) are the session's state: the ServerCore with
// its reply buffer, and the input buffer serve_session makes, 256 KiB
// zeroed today (Bytes(1 << 18)). The same two requests through a bare
// ServerCore with its own reply buffer (core_held) measure everything but
// that input buffer. The fix starts the input at 64 KiB at most (part 1:
// "32-64 KiB, or IngressReserve growth"), so held - core_held <= 64 KiB;
// today it is 262144 (+ the allocator's rounding, none at 256 KiB).
// (fix-mem-pb: one session served before the measures, unmeasured: the
// first serve_session and ServerCore of a thread make state of the
// thread's own once, about 150 KB and 380 KB counted otherwise when this
// test runs first in its process; measured 65 536 with the warm-up.)
TEST(SftpMemorySurvey, B7_AnIdleSessionHoldsAQuarterMegabyte) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this program";
    }
    {
        SftpSurveyChannel warm;
        warm.deliver(sftp_survey_init() + sftp_survey_stat(1, "/probe1"));
        warm.end_input();
        tracked_ptr<SftpSurveyFs> fs = make_tracked<SftpSurveyFs>();
        ASSERT_TRUE(sd::serve_session(warm.session(), io::fs(fs), net::sftp::server_options{}, sgcl::string("/survey")));
    }
    // the bare core's share
    int64_t core_held = 0;
    {
        tracked_ptr<SftpSurveyFs> fs = make_tracked<SftpSurveyFs>();
        auto probes = fs->probes;
        memory_meter m;
        const int64_t base = sftp_survey_live();
        {
            sd::ServerCore core(io::fs(fs), net::sftp::server_options{});
            sd::Bytes reply;
            const std::string init = sftp_survey_init();
            const std::string stat = sftp_survey_stat(1, "/probe1");
            EXPECT_TRUE(core.handle(reinterpret_cast<const uint8_t*>(init.data()) + 4, init.size() - 4, reply));
            EXPECT_TRUE(core.handle(reinterpret_cast<const uint8_t*>(stat.data()) + 4, stat.size() - 4, reply));
            ASSERT_TRUE(probes->probed[0]);
            core_held = probes->live[0] - base;
        }
    }
    // the session's
    SftpSurveyChannel s;
    s.deliver(sftp_survey_init() + sftp_survey_stat(1, "/probe1"));
    s.end_input();
    tracked_ptr<SftpSurveyFs> fs = make_tracked<SftpSurveyFs>();
    auto probes = fs->probes;
    auto session = s.session();
    memory_meter m;
    const int64_t base = sftp_survey_live();
    auto r = sd::serve_session(session, io::fs(fs), net::sftp::server_options{}, sgcl::string("/survey"));
    m.stop();
    ASSERT_TRUE(r) << std::string(r.error().message().as_string_view());
    ASSERT_TRUE(probes->probed[0]);
    const int64_t held = probes->live[0] - base;
    const int64_t input_buffer = held - core_held;
    std::printf("memory-survey B7: input=%zu held=%lld core_held=%lld input_buffer=%lld peak=%zu allocated=%zu bound=%d\n", sftp_survey_init().size() + sftp_survey_stat(1, "/probe1").size(),
                (long long)held, (long long)core_held, (long long)input_buffer, m.unmanaged().peak_bytes, m.unmanaged().allocated_bytes, 65536);
    EXPECT_LE(input_buffer, 65536);
}

// memory survey B7: measured 262 KB kept after one 256 KiB WRITE; peak 787 KB on 675b0e0e2; fixed by fix-mem-pb: 352 B kept, peak 329 KB (Release)
// INIT, OPEN, a STAT of "/probe1", one WRITE of the largest packet the server
// takes (MaxPacket = 256 KiB: 25 bytes of fields and 262119 of data), and,
// once the WRITE was served (delivered from the tree's write, so that it
// comes in a read of its own, after the input was emptied), a second STAT
// of "/probe2", then the end. Today the input (262144) is resized to
// max(4 + 262144, 2 x 262144) = 524288 for the WRITE (pitfall 14: the
// doubling not capped at the declared size), and the cut back to 256 KiB
// needs a size above 512 KiB, so all 524288 stay: the second STAT finds the
// session holding 262144 bytes more than the first (retained). The fix
// shrinks the emptied input to its usual size (<= 64 KiB), so retained is
// only what the replies' buffer may have grown by: at most 4 KiB (the
// replies here are a STATUS of 28 bytes and an ATTRS of 37; the VERSION's
// came before the first STAT). And the growth is capped at MaxPacket + 4:
// the peak of the session then holds the first STAT's state (held_first,
// the input included) plus the grown buffer of MaxPacket + 4 at the copy,
// + 4 KiB as above; today the new buffer is 524288.
TEST(SftpMemorySurvey, B7_ALargeWriteLeavesHalfAMegabyte) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this program";
    }
    const size_t data = sd::MaxPacket - 25 - 4;   // the WRITE's payload is MaxPacket bytes
    const std::string first = sftp_survey_init() + sftp_survey_open(1, "/f") + sftp_survey_stat(2, "/probe1") + sftp_survey_write(3, 0, data);
    const std::string second = sftp_survey_stat(4, "/probe2");
    SftpSurveyChannel s;
    s.deliver(first);
    tracked_ptr<SftpSurveyFs> fs = make_tracked<SftpSurveyFs>();
    auto probes = fs->probes;
    fs->drop_writes = true;
    bool delivered = false;
    *fs->after_write = [&] {
        if (!delivered) {
            delivered = true;
            s.deliver(second);
            s.end_input();
        }
    };
    auto session = s.session();
    memory_meter m;
    const int64_t base = sftp_survey_live();
    auto r = sd::serve_session(session, io::fs(fs), net::sftp::server_options{}, sgcl::string("/survey"));
    m.stop();
    ASSERT_TRUE(r) << std::string(r.error().message().as_string_view());
    ASSERT_TRUE(delivered);
    ASSERT_TRUE(probes->probed[0] && probes->probed[1]);
    const int64_t held_first = probes->live[0] - base;
    const int64_t held_second = probes->live[1] - base;
    const int64_t retained = held_second - held_first;
    const size_t peak = m.unmanaged().peak_bytes;
    const int64_t peak_bound = held_first + int64_t(sd::MaxPacket) + 4 + 4096;
    std::printf("memory-survey B7: input=%zu held_first=%lld held_second=%lld retained=%lld peak=%zu allocated=%zu retained_bound=%d peak_bound=%lld\n",
                first.size() + second.size(), (long long)held_first, (long long)held_second, (long long)retained, peak, m.unmanaged().allocated_bytes, 4096,
                (long long)peak_bound);
    EXPECT_LE(retained, 4096);
    EXPECT_LE(int64_t(peak), peak_bound);
}

// memory survey B8: measured 40-byte ATTRS of 256 MiB -> 269-270 MB managed taken for a 10-byte file on 675b0e0e2; fixed by fix-mem-pa; bound re-derived by close-net2
// A server whose STAT says "big" holds 256 MiB (as a ~40-byte ATTRS reply)
// while the file has 10 bytes. read_file reserved the declared size before
// any byte arrived (buf.reserve(st->size) for any size < 4 GiB): 256 MiB of
// managed memory claimed, 4 GiB for a size of 0xFFFFFFFF (a managed
// allocation the system refuses terminates the process). The fix reserves
// IngressReserve{.declared = size, .arrived = 0}.initial() = min(size, 64
// KiB) and grows by doubling, capped at the declared size, as bytes come.
// Counted: the managed pages every thread takes from the heap during one
// read_file, the collector parked (as tests/types.h managed_bytes_of counts
// them: the client's buffer is made on a scheduler thread, the server's
// session runs in this process too). That count is the pages' granularity
// more than the call's bytes: each thread whose page of a size class is
// full takes a new 64 KiB page, so a read of the same 10 bytes from a file
// whose STAT tells the truth ("same") took 0.26-1.5 MB a call on close-net2
// (the first bound, 1 MiB for the lie's read alone, failed at 1.18 MB and,
// alone in its process, 1.64 MB: the bound, not the client). So the lie is
// measured against that control: k pairs of reads, the truthful file's and
// the lying one's in turn after a warm-up, their means compared. The lie's
// own share is the 64 KiB reserve, which as a vector's buffer (its header
// past 64 KiB) takes two pages; the truthful read reserves 10 bytes.
// Measured on close-net2: the means' difference +123 to +221 KB in the
// suite's runs, -139 to +188 KB in a diagnostic of two runs (one pair's
// -786 to +459 KB). Bound: the lie's mean at most the control's + 128 KiB
// (the reserve's two pages) + 512 KiB (the means' noise); the old reserve
// added 256 MiB to every read.
TEST(SftpMemorySurvey, B8_ReadFileReservesTheDeclaredSize) {
    const uint64_t claimed = uint64_t(256) << 20;
    SftpSurveyLyingServer s(claimed);
    auto opts = client_options();
    opts.keys = {};
    auto c = net::sftp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port)), opts);
    ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
    auto st = c->stat(sgcl::string("/big"));
    ASSERT_TRUE(st);
    EXPECT_EQ(st->size, claimed);   // the lie reaches the client
    auto same = c->stat(sgcl::string("/same"));
    ASSERT_TRUE(same);
    EXPECT_EQ(same->size, 10u);
    // the managed pages every thread takes from the heap during one read_file, the collector parked
    auto taken_by = [&](const char* path) -> long long {
        collector::force_collect(true);
        collector::stepper parked(true);
        parked.advance_to(collector::stepper::phase::start);
        const auto before = sgcl::detail::MemoryCounters::alloc_since_cycle();
        auto r = c->read_file(sgcl::string(path));
        const size_t taken = (sgcl::detail::MemoryCounters::alloc_since_cycle() - before) * config::page_size;
        parked.finish_cycle();
        EXPECT_TRUE(r) << path << ": " << std::string(r.error().message().as_string_view());
        EXPECT_EQ(r ? r->size() : 0, 10u) << path;
        return (long long)taken;
    };
    (void)taken_by("/same");   // the threads' first pages
    const int k = 8;
    long long control = 0, lie = 0;
    for (int i = 0; i < k; ++i) {
        control += taken_by("/same");
        lie += taken_by("/big");
    }
    control /= k;
    lie /= k;
    const long long bound = control + (128 << 10) + (512 << 10);
    std::printf("memory-survey B8: declared=%llu arrived=10 pairs=%d managed_taken_mean=%lld control_mean=%lld bound=%lld\n", (unsigned long long)claimed, k, lie,
                control, bound);
    (void)c->close();
    EXPECT_LE(lie, bound);
}

// The fix of B8 on files that are there (fix-mem-pa): a file of 300 000
// bytes whose STAT says its size, 1000 bytes (less: the buffer grows past
// it by doubling) or 4 GiB - 1 (more: grown with the bytes, never to the
// claim) is read whole, every byte as it is
TEST(SftpMemorySurvey, B8_ReadFileGrowsWithTheBytesWhateverTheSizeSays) {
    std::string content(300000, '\0');
    for (size_t i = 0; i < content.size(); ++i) {
        content[i] = char(i * 31 + (i >> 11));
    }
    for (uint64_t claimed : {uint64_t(1000), uint64_t(300000), uint64_t(0xFFFFFFFF)}) {
        SftpSurveyLyingServer s(claimed, content);
        auto opts = client_options();
        opts.keys = {};
        auto c = net::sftp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port)), opts);
        ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
        auto r = c->read_file(sgcl::string("/big"));
        ASSERT_TRUE(r) << claimed << ": " << std::string(r.error().message().as_string_view());
        ASSERT_EQ(r->size(), content.size()) << claimed;
        EXPECT_EQ(std::memcmp(r->data(), content.data(), content.size()), 0) << claimed;
        (void)c->close();
    }
}

// memory survey B19: measured 16 MiB peak from a 31-byte SETSTAT and a 55-byte WRITE; fuzz replay 16.8 MB, over the bound on 675b0e0e2; fixed by close-net
// The test tree in memory (MemoryFs, used by the sftp_server and webdav fuzz
// harnesses): a SETSTAT of a file's size to MaxFile (16 MiB) and a WRITE of
// one byte at offset MaxFile - 1 each made a zeroed 16 MiB vector from a
// request of 28 and 26 bytes. The fuzz harnesses' default bound (a parser's
// row, tests/fuzz/memory_bounds.txt: peak <= 64 x the input + 1 MB, neither
// harness listed) is the bound here: 64 x 31 + 1 MiB for the SETSTAT seed
// (the harness's input: a flag byte, a 2-byte length, the 28-byte packet;
// tests/net/sftp/fuzz/seeds/sftp_server/memory-survey-B19) and 64 x 55 +
// 1 MiB for the WRITE seed (OPEN of 24 bytes and the WRITE, each after its
// 2-byte length: memory-survey-B19-write). The fix (DESIGN 564 pt 4): the
// tree's files have a byte budget together, the harnesses' FuzzBudget (256
// KiB); a growth past it is ENOSPC, FX_FAILURE (4) to the client, nothing
// made. Counted: this thread's unmanaged peak (ServerCore over MemoryFs here).
TEST(SftpMemorySurvey, B19_TheTestTreeMakes16MiBFromAFewBytes) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "operator new is not counted in this program";
    }
    std::vector<int> statuses;   // each request's FX status, -1 for a handle
    auto run = [&statuses](const std::vector<std::string>& packets, size_t& peak) {
        statuses.clear();
        io::fs m = sftp_test::memory_tree(sftp_test::FuzzBudget);
        sftp_test::put(m, "home/f", "hello");
        sd::ServerCore core(m, net::sftp::server_options{});
        sd::Bytes out;
        const std::string init = sftp_survey_init();
        EXPECT_TRUE(core.handle(reinterpret_cast<const uint8_t*>(init.data()) + 4, init.size() - 4, out));
        memory_meter meter;
        for (const auto& p : packets) {
            out.clear();
            EXPECT_TRUE(core.handle(reinterpret_cast<const uint8_t*>(p.data()) + 4, p.size() - 4, out));
            EXPECT_GE(out.size(), 9u);
            EXPECT_TRUE(out.size() > 4 && (out[4] == sd::FxpStatus || out[4] == sd::FxpHandle));
            statuses.push_back(out.size() >= 13 && out[4] == sd::FxpStatus ? int(sd::load32(out.data() + 9)) : -1);
        }
        meter.stop();
        peak = meter.unmanaged().peak_bytes;
    };
    // SETSTAT "/home/f" size MaxFile
    sd::Bytes setstat;
    sd::Writer sw(setstat);
    sw.u8(sd::FxpSetstat).u32(1).string("/home/f").u32(sd::AttrSize).u64(sftp_test::MaxFile);
    ASSERT_EQ(setstat.size(), 28u);
    size_t peak_setstat = 0;
    run({sftp_survey_frame(setstat)}, peak_setstat);
    EXPECT_EQ(statuses, std::vector<int>{int(sd::FxFailure)});   // past the budget: refused
    const size_t input_setstat = 1 + 2 + setstat.size();
    // OPEN "/home/f" for writing, WRITE one byte at MaxFile - 1
    sd::Bytes open;
    sd::Writer ow(open);
    ow.u8(sd::FxpOpen).u32(1).string("/home/f").u32(sd::FxfWrite);
    sd::write_attrs(ow, sd::Attrs{});
    ASSERT_EQ(open.size(), 24u);
    const std::string write = sftp_survey_write(2, sftp_test::MaxFile - 1, 1);
    ASSERT_EQ(write.size() - 4, 26u);
    size_t peak_write = 0;
    run({sftp_survey_frame(open), write}, peak_write);
    EXPECT_EQ(statuses, (std::vector<int>{-1, int(sd::FxFailure)}));   // the OPEN's handle, the WRITE refused
    const size_t input_write = 1 + 2 + open.size() + 2 + (write.size() - 4);
    const size_t bound_setstat = 64 * input_setstat + (size_t(1) << 20);
    const size_t bound_write = 64 * input_write + (size_t(1) << 20);
    std::printf("memory-survey B19: input_setstat=%zu peak_setstat=%zu bound_setstat=%zu input_write=%zu peak_write=%zu bound_write=%zu\n", input_setstat, peak_setstat,
                bound_setstat, input_write, peak_write, bound_write);
    EXPECT_LE(peak_setstat, bound_setstat);
    EXPECT_LE(peak_write, bound_write);
}

// The tree's budget at its edges: files that fill it exactly are taken, a
// byte more is ENOSPC with nothing changed (a WRITE, a size set, a
// truncation's growth); a file removed, truncated or shrunk gives its bytes
// back, so the budget is the tree's bytes now, not ever; a hard link's
// bytes count once and leave with the last name
TEST(SftpMemorySurvey, B19_TheTreesBudgetIsItsBytesNow) {
    constexpr size_t B = 4096;
    sd::Tree fs(sftp_test::memory_tree(B));
    auto bytes = [&] { return fs.fs().space(sgcl::string(".")).value().used; };
    EXPECT_EQ(bytes(), 0u);
    int h = 0;
    ASSERT_EQ(fs.open("a", sd::FxfWrite | sd::FxfCreat, 0644, h), 0);
    const std::vector<uint8_t> k(1000, 7);
    EXPECT_EQ(fs.write(h, 0, k.data(), 1000), 0);
    EXPECT_EQ(fs.write(h, B - 1, k.data(), 1), 0);          // the file at the budget exactly
    EXPECT_EQ(bytes(), B);
    EXPECT_EQ(fs.write(h, B, k.data(), 1), ENOSPC);         // a byte past it
    sd::Attrs a;
    ASSERT_EQ(fs.fstat(h, a), 0);
    EXPECT_EQ(a.size, B);                                   // nothing changed
    sd::Attrs grow;
    grow.flags = sd::AttrSize;
    grow.size = B + 1;
    EXPECT_EQ(fs.fsetstat(h, grow), ENOSPC);
    grow.size = 10;
    EXPECT_EQ(fs.fsetstat(h, grow), 0);                     // shrunk: its bytes back
    EXPECT_EQ(bytes(), 10u);
    ASSERT_EQ(fs.link("a", "b"), 0);
    EXPECT_EQ(bytes(), 10u);                                // one file, two names
    fs.close(h);
    EXPECT_EQ(fs.remove("a"), 0);
    EXPECT_EQ(bytes(), 10u);                                // "b" holds it
    EXPECT_EQ(fs.remove("b"), 0);
    EXPECT_EQ(bytes(), 0u);
    ASSERT_EQ(fs.open("c", sd::FxfWrite | sd::FxfCreat, 0644, h), 0);
    EXPECT_EQ(fs.write(h, 0, k.data(), 1000), 0);
    fs.close(h);
    ASSERT_EQ(fs.open("c", sd::FxfWrite | sd::FxfTrunc, 0644, h), 0);   // a truncation gives the bytes back
    EXPECT_EQ(bytes(), 0u);
    fs.close(h);
    // a removed file still open keeps its bytes until its handle closes (POSIX's unlinked file)
    ASSERT_EQ(fs.open("d", sd::FxfWrite | sd::FxfCreat, 0644, h), 0);
    EXPECT_EQ(fs.write(h, 0, k.data(), 1000), 0);
    EXPECT_EQ(fs.remove("d"), 0);
    EXPECT_EQ(bytes(), 1000u);
    EXPECT_EQ(fs.write(h, 1000, k.data(), 1000), 0);        // written on, counted
    EXPECT_EQ(bytes(), 2000u);
    fs.close(h);
    EXPECT_EQ(bytes(), 0u);
    sd::Tree plenty(sftp_test::memory_tree());              // the default budget: a test's files
    EXPECT_EQ(plenty.setstat("", grow, true), EISDIR);      // the root is no file
}
