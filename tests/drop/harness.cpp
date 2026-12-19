//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness (tests/drop/row.h): every row of the table in its three
// cases, a test each, DropUnclosed_<type>.<case>, registered at the start of
// the program from the table.
//
// A case runs on a thread of its own, a thread of the program:
//
//   1. the row's setup() (its partners), then the case once as a warm-up,
//      so that what the runtime and the row's partners make once for the
//      process (the reactor's queue, the timers' thread, a pool's threads,
//      a listener's first accepted connection) is in the count before;
//   2. the counts before: the descriptors, the threads less the blocking
//      pool's idle ones, the timers in the heaps, the live objects of every
//      type (a full cycle, collector::get_type_statistics);
//   3. the case: the object made, kept as row.h says, dropped;
//   4. collector::force_collect(true) and the counts again, every few
//      milliseconds, until each is at or below its count before (the
//      descriptors and timers first, the types once those are: each look at
//      the types is a full cycle) or the hang net passes (test_wait::
//      hang_net(), 30 s times the sanitizer's slowdown): a leak, reported
//      with every count left and the types whose live objects grew;
//   5. the row's teardown.
//
// The test's own thread waits for the case with the hang net and a minute
// more (each phase's name published as it starts): a phase that has not
// returned by then is a hang, named with its phase on stderr, and the
// program ends with abort(), since the stuck thread may hold what every
// later case needs (the collector, if a sweep destructor waits).
//
// A case marked (row.known: a defect found and not fixed here; row.alive:
// left by the library's model; row.undecided: left where the page says
// nothing, for the coordinator; DESIGN 1275) carries what it
// leaves, row.left, in the form the harness prints ("descriptors +2;
// timers +2; net::mqtt::detail::X +1"). Its counts, before and after, are
// the steady ones (steady_counts: each name's most frequent value over a
// window of looks, so that a task going round its loop is seen parked);
// after, they are taken until they equal the mark's or the net passes, and
// the case passes only when they lie within the mark's ranges. A marked
// case runs in a process of its own (this program filtered to it, with
// SGCL_DROP_IN_CHILD set), so that what earlier marked rows left, which
// stays for the process's life and goes round its loops, moves none of its
// counts. More is a new leak; less fails too, saying to
// take the mark off or lower its count, so that a fix is seen. A marked
// case without its counts fails, printing what it leaves. A known hang is
// not run at all (it would leave a stuck thread), but skipped naming the
// defect. Every case prints its time and the time its counts took to come
// back, so that one near the net is seen.
#include <tests/drop/left.h>
#include <tests/drop/row.h>
#include <tests/common/eventually.h>
#include <tests/common/runtime_warm.h>
#include <tests/common/temp_dir.h>
#include <tests/types.h>

#include <sgcl/async/blocking.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/socket.h>
#include <src/async/timer_state.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cxxabi.h>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <thread>

#include <dirent.h>
#include <spawn.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#if defined(__APPLE__)
#include <libproc.h>
#include <unistd.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

extern char** environ;

namespace {
    // The process's open descriptors (/dev/fd, the directory's own included)
    int open_descriptors() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }

    // The process's threads (macOS: proc_pidinfo's count; Linux: the entries
    // of /proc/self/task; UNTESTED there)
    int process_threads() {
#if defined(__APPLE__)
        proc_taskinfo info{};
        if (::proc_pidinfo(::getpid(), PROC_PIDTASKINFO, 0, &info, sizeof(info)) != int(sizeof(info))) {
            return -1;
        }
        return info.pti_threadnum;
#elif defined(__linux__)
        int n = 0;
        DIR* dir = ::opendir("/proc/self/task");
        if (!dir) {
            return -1;
        }
        while (auto e = ::readdir(dir)) {
            if (e->d_name[0] != '.') {
                ++n;
            }
        }
        ::closedir(dir);
        return n;
#else
        return 0;
#endif
    }

    std::string demangled(const char* name) {
        int status = 0;
        char* d = abi::__cxa_demangle(name, nullptr, nullptr, &status);
        std::string out = status == 0 && d ? d : name;
        std::free(d);
        return out;
    }

    struct cheap_counts {
        int descriptors = 0;
        int threads = 0;          // the process's less the blocking pool's idle ones and the collector's helpers
        size_t timers = 0;        // armed: neither cancelled nor weak on an object gone (Timers::armed)
        int process_threads = 0;  // for a leak's lines: the process's, the pool's and its idle ones
        int pool_threads = 0;
        int pool_idle = 0;
        int helpers = 0;          // the collector's helper threads: started once the heap grows, and kept

        bool at_most(const cheap_counts& o) const {
            return descriptors <= o.descriptors && threads <= o.threads && timers <= o.timers;
        }
    };

    cheap_counts cheap_now() {
        cheap_counts c;
        c.descriptors = open_descriptors();
        const auto pool = async::blocking_pool::get_statistics();
        c.process_threads = process_threads();
        c.pool_threads = int(pool.threads);
        c.pool_idle = int(pool.idle);
        c.helpers = int(collector::get_statistics().helper_threads);
        c.threads = c.process_threads - c.pool_idle - c.helpers;
        c.timers = async::detail::timers_instance().armed();
        return c;
    }

    // The live objects by type (a buffer by its element type, apart), and
    // beside them, under names no type has, what the timers in the heaps
    // hold (Timers::held): taken in the same look, so that a case is
    // allowed what the timers it left hold, and no more
    using type_counts = std::map<std::string, size_t>;

    constexpr const char* HeldCellsName = "#held weak cells";
    constexpr const char* HeldChannelsName = "#held closed channels";

    SGCL_NOINLINE type_counts types_now() {
        type_counts t;
        for (auto& s : collector::get_type_statistics()) {
            t[demangled(s.type->name()) + (s.buffers ? "[]" : "")] += s.live_objects;
        }
        const auto held = async::detail::timers_instance().held();
        t[HeldCellsName] = held.weak_cells;
        t[HeldChannelsName] = held.closed_channels;
        return t;
    }

    // The runtime's own nodes whose count follows the scheduling, not the
    // object: the queues of frames (the scheduler's, an executor's) let
    // their head pass a taken node at their next take, so a node the case's
    // task went through stays linked, holding no frame, until the queue is
    // used again (sgcl/concurrent/queue.h: _update_head). A frame still
    // queued shows as its FrameWord and its frame's own types, which are
    // counted.
    // The runtime's own objects whose number moves without a leak: the
    // nodes of the scheduler's and the stop sources' lock-free queues
    // (passed on lazily), a block of root cells (made once, kept for the
    // next roots), and a timer its owner
    // cancelled with the weak cell it holds of its owner, which stay in
    // their heap until the heap's next sweep (src/async/timer_state.h,
    // _push: amortized, bounded by twice the live timers); a timer still
    // armed is counted by Timers::armed() instead
    bool runtime_noise(const std::string& name) {
        return name.starts_with('#')   // the counts beside the types (types_now)
               || name == "sgcl::v1::concurrent::queue<sgcl::v1::tracked_ptr<sgcl::v1::detail::FrameWord>>::Node"
               || name == "sgcl::v1::concurrent::queue<sgcl::v1::tracked_ptr<sgcl::v1::async::detail::StopEntry>>::Node"
               // a long-lived stop source's entry of a child gone, popped
               // at the source's next child (src/async/stop_token.cpp,
               // StopState::add_child): bounded by the live children
               || name == "sgcl::v1::async::detail::StopEntry"
               || name == "sgcl::v1::async::detail::Timer"
               || name == "sgcl::v1::detail::CellBlock"
               // http's body blocks kept for the next body on the same
               // worker (src/net/http/detail/chunks.h, ChunkPool: at most 16
               // a worker; per-worker pools are by design, RULES 5)
               || name == "sgcl::v1::net::http::detail::ByteChunk"
               // the harness's own closures a maker gave the teardown
               // during the case (they hold no resource of the row's)
               || name.starts_with("sgcl::v1::detail::ValueNode<drop_makers::");
    }

    constexpr const char* WeakCellName = "sgcl::v1::detail::WeakCell";

    // What a timer left in its heap holds, as Timers::held counts it in the
    // heaps: the weak cell of its owner (a weak timer), or a select's
    // timeout channel closed when its select ended before the time, with
    // the node its one waiter left in the channel's queue
    // (net::mdns::responder's timer task: until the time of its next
    // refresh, past the net). The name of the count beside the types, or
    // nullptr for a type no timer holds
    const char* held_count_of(const std::string& name) {
        if (name == WeakCellName) {
            return HeldCellsName;
        }
        if (name == "sgcl::v1::async::detail::ChannelState<void>"
            || name == "sgcl::v1::concurrent::queue<sgcl::v1::tracked_ptr<sgcl::v1::async::detail::ChannelState<"
                       "sgcl::v1::async::detail::ChannelState<void>::Signal>::Waiter>>::Node") {
            return HeldChannelsName;
        }
        return nullptr;
    }

    size_t count_of(const type_counts& t, const std::string& name) {
        auto it = t.find(name);
        return it == t.end() ? 0 : it->second;
    }

    // The types whose live objects are more than before, with how many
    // more, less what is the runtime's: the noise above; one object of a
    // type per entry of the partner's list (a partner keeps one per
    // connection the case made); and what the timers in the heaps hold, as
    // many more as they hold more than before (held_count_of), never more:
    // a type passes while after - held after <= before - held before.
    // But for the weak cells, never fewer than before either: a weak timer
    // counts its owner's cell whether the owner lives or not, and the cell
    // of an owner that lives on (a partner's connection, whose descriptor
    // keeps its cell for its timers) stays when its timer leaves the heap
    // (fired at its time, or swept after a cancel), so that fewer held than
    // before freed no cell, and the case would be charged one it never made
    // (DESIGN 1516: net::imap::client's one WeakCell +1 in a whole run;
    // DropHarness.AWeakTimerOfALiveOwnerLeavingTheHeapIsNoLeak)
    type_counts grown_by(const type_counts& before, const type_counts& after, const std::vector<std::string>& partner) {
        type_counts out;
        for (auto& [name, n] : after) {
            if (runtime_noise(name)) {
                continue;
            }
            long allowed = long(count_of(before, name)) + long(std::count(partner.begin(), partner.end(), name));
            if (const char* held = held_count_of(name)) {
                const long more = long(count_of(after, held)) - long(count_of(before, held));
                allowed += held == HeldCellsName ? std::max(more, 0L) : more;
            }
            if (long(n) > allowed) {
                out[name] = size_t(long(n) - std::max(allowed, 0L));
            }
        }
        return out;
    }

    // A type's name without the library's namespace (sgcl::v1::) and
    // libc++'s inline one (std::__1:: is std::), as the marks spell it; a
    // string's block without its size (detail::StringSlot<96ul> is
    // detail::StringSlot<>), which follows the text's length (a path under
    // a temporary directory of a random name), not the object's kind
    std::string short_name(std::string s) {
        for (const std::string ns : {"sgcl::v1::", "__1::"}) {
            for (size_t at; (at = s.find(ns)) != std::string::npos;) {
                s.erase(at, ns.size());
            }
        }
        static const std::string slot = "StringSlot<";
        for (size_t at = 0; (at = s.find(slot, at)) != std::string::npos;) {
            at += slot.size();
            const size_t end = s.find('>', at);
            if (end != std::string::npos) {
                s.erase(at, end - at);
            }
        }
        return s;
    }

    // "name +n" each, a line each
    std::string grown(const type_counts& before, const type_counts& after, const std::vector<std::string>& partner) {
        std::string out;
        for (auto& [name, n] : grown_by(before, after, partner)) {
            out += "\n    " + name + " +" + std::to_string(n);
        }
        return out;
    }

    // What a case leaves, by name: "descriptors", "threads", "timers" (each
    // above its count before) and every type grown, its name short
    using left_counts = std::map<std::string, long>;

    left_counts left_of(const cheap_counts& before, const cheap_counts& after, const type_counts& types_before,
                        const type_counts& types_after, const std::vector<std::string>& partner) {
        left_counts out;
        auto add = [&](const char* name, long n) {
            if (n > 0) {
                out[name] = n;
            }
        };
        add("descriptors", long(after.descriptors) - long(before.descriptors));
        add("threads", long(after.threads) - long(before.threads));
        add("timers", long(after.timers) - long(before.timers));
        for (auto& [name, n] : grown_by(types_before, types_after, partner)) {
            out[short_name(name)] = long(n);
        }
        return out;
    }


    // The form of a mark: "descriptors +2; timers +2; net::x::State +1",
    // the three counts first, then the types in their order
    std::string format_left(const left_counts& l) {
        std::string out;
        auto add = [&](const std::string& name, long n) {
            out += (out.empty() ? "" : "; ") + name + " +" + std::to_string(n);
        };
        for (const char* k : {"descriptors", "threads", "timers"}) {
            if (auto it = l.find(k); it != l.end()) {
                add(k, it->second);
            }
        }
        for (auto& [name, n] : l) {
            if (name != "descriptors" && name != "threads" && name != "timers") {
                add(name, n);
            }
        }
        return out.empty() ? "nothing" : out;
    }

    // The steady counts of a marked case: the value each count and each
    // type had most often over the last Looks looks, each look after a
    // collection and at least Spacing after the one before, so that the
    // window spans 2 s and more. The tasks of what a marked row leaves go
    // round their loops, a keep-alive timer fires and is armed again, a select's waiters come and go: one
    // look sees a phase of that, the most frequent value over a window of
    // them the parked state
    class steady_counts {
    public:
        static constexpr size_t Looks = 20;
        static constexpr std::chrono::milliseconds Spacing{100};

        void look() {
            const auto now = std::chrono::steady_clock::now();
            if (!_looks.empty() && now < _last + Spacing) {
                std::this_thread::sleep_for(_last + Spacing - now);
            }
            _last = std::chrono::steady_clock::now();
            collector::clear_stack();
            collector::force_collect(true);
            const cheap_counts c = cheap_now();
            type_counts t = types_now();
            // the three counts beside the types, under names no type has
            t["#descriptors"] = size_t(c.descriptors);
            t["#threads"] = size_t(c.threads);
            t["#timers"] = c.timers;
            _looks.push_back(std::move(t));
            if (_looks.size() > Looks) {
                _looks.erase(_looks.begin());
            }
        }

        bool full() const {
            return _looks.size() == Looks;
        }

        // The most frequent value of every name over the window (0 where a
        // look lacks it; the larger on a tie), split back into the counts
        // and the types
        std::pair<cheap_counts, type_counts> modes() const {
            std::map<std::string, std::map<size_t, int>> seen;
            for (auto& l : _looks) {
                for (auto& [name, n] : l) {
                    (void)n;
                    seen[name];
                }
            }
            for (auto& [name, values] : seen) {
                for (auto& l : _looks) {
                    auto it = l.find(name);
                    ++values[it == l.end() ? 0 : it->second];
                }
            }
            cheap_counts c;
            type_counts t;
            for (auto& [name, values] : seen) {
                size_t best = 0;
                int times = -1;
                for (auto& [v, k] : values) {
                    if (k >= times) {
                        best = v;
                        times = k;
                    }
                }
                if (name == "#descriptors") {
                    c.descriptors = int(best);
                } else if (name == "#threads") {
                    c.threads = int(best);
                } else if (name == "#timers") {
                    c.timers = best;
                } else if (best) {
                    t[name] = best;
                }
            }
            return {c, t};
        }

    private:
        std::vector<type_counts> _looks;
        std::chrono::steady_clock::time_point _last;
    };

    // A mark's counts read back from its form ("nothing" for none): each
    // name with the range the recordings saw, "name +n" or "name +lo..hi";
    // an item without " +" is a mistake of the table's, the range -1..-1
    using mark_counts = std::map<std::string, std::pair<long, long>>;

    mark_counts parse_left(const char* text) {
        mark_counts out;
        std::string s = text;
        if (s == "nothing") {
            return out;
        }
        for (size_t at = 0; at <= s.size();) {
            size_t end = s.find("; ", at);
            if (end == std::string::npos) {
                end = s.size();
            }
            const std::string item = s.substr(at, end - at);
            const size_t plus = item.rfind(" +");
            if (plus == std::string::npos) {
                out[item] = {-1, -1};
            } else {
                char* rest = nullptr;
                const long lo = std::strtol(item.c_str() + plus + 2, &rest, 10);
                const long hi = rest[0] == '.' && rest[1] == '.' ? std::strtol(rest + 2, nullptr, 10) : lo;
                out[item.substr(0, plus)] = {lo, hi};
            }
            at = end + 2;
        }
        return out;
    }

    // A thread's JSON scratch (encoding::detail::JsonScratch, json.h): made
    // at the first parse on a thread and held by that thread's root, so
    // whether a case's parse made it follows which worker ran the parse
    // (two recordings of the nats client agreed on 1, a whole run left 0);
    // the scratch is machinery, and its three vectors' arrays may differ
    // from the mark by as many as the scratches did, no more
    constexpr const char* JsonScratchName = "encoding::detail::JsonScratch";

    bool scratch_array(const std::string& name) {
        return name == "encoding::json [][]" || name == "encoding::json::member [][]" || name == "string [][]";
    }

    // The runtime's own machinery a task's loop goes through, by name: a
    // select's state, a channel's waiters and slot buffers, a signal
    // channel's state (ChannelState<void>: a select's case, a wake), the
    // lock-free queues' nodes, a frame's words, a weak pointer's cell, a
    // string's block, a thread's JSON scratch. Its number follows the phase
    // of the loops and the load, not what the row keeps (two recordings of
    // the same tree, each case in a process of its own, differed in these on
    // 17 of 94 cases), so a mark lists it and the verdict leaves it out.
    // Every other type is the row's own state and is held both ways, those
    // of async::detail too (a signal wait, an I/O wait, the state of a
    // channel the row hands out, a mutex's or a stop source's). The threads
    // and the timers move with the loops (a keep-alive fired and armed
    // again, a blocking job's thread): a mark holds them only from above,
    // but for a row whose resource is a timer (row.timers_are_its_resource),
    // whose timers are held both ways
    bool machinery(const std::string& name) {
        if (name.starts_with("async::detail::ChannelState<")) {
            return name == "async::detail::ChannelState<void>" || name.ends_with("::Waiter")
                   || name.ends_with("::Slot [][]");
        }
        return name == "async::detail::SelectState" || name.starts_with("concurrent::queue<")
               || name.starts_with("detail::StringSlot<") || name == "detail::WeakCell" || name == JsonScratchName
               || name.starts_with("detail::FrameWord") || name.starts_with("basic_string<");
    }

    bool held_from_above(const std::string& name, bool timers_both_ways) {
        return name == "threads" || (name == "timers" && !timers_both_ways);
    }

    // Whether a mark holds at least one of its names both ways: one that
    // holds none (every name machinery, or threads and timers held from
    // above) can fail on neither a new leak nor a fix, a mistake of the
    // table ("nothing" too: a marked row that leaves nothing is no finding)
    bool judges_both_ways(const mark_counts& mark, bool timers_both_ways) {
        for (auto& [name, range] : mark) {
            (void)range;
            if (!machinery(name) && !held_from_above(name, timers_both_ways)) {
                return true;
            }
        }
        return false;
    }

    // A mark against what its case left: the names left more than the
    // mark's range ("a new leak") and those left less, "name: n, mark m"
    // each (a name the mark does not have: its range 0..0), as machinery()
    // and held_from_above() say
    struct judgement {
        std::string more;
        std::string less;

        bool equal() const {
            return more.empty() && less.empty();
        }
    };

    judgement judge(const mark_counts& mark, const left_counts& left, bool timers_both_ways = false) {
        judgement j;
        std::map<std::string, bool> names;
        for (auto& [name, range] : mark) {
            (void)range;
            names[name];
        }
        for (auto& [name, n] : left) {
            (void)n;
            names[name];
        }
        long scratches = 0;   // how far the scratches left lie outside the mark's range
        {
            auto m = mark.find(JsonScratchName);
            auto l = left.find(JsonScratchName);
            const std::pair<long, long> range = m == mark.end() ? std::pair<long, long>{0, 0} : m->second;
            const long n = l == left.end() ? 0 : l->second;
            scratches = n < range.first ? range.first - n : n > range.second ? n - range.second : 0;
        }
        for (auto& [name, unused] : names) {
            (void)unused;
            auto m = mark.find(name);
            auto l = left.find(name);
            const std::pair<long, long> range = m == mark.end() ? std::pair<long, long>{0, 0} : m->second;
            const long n = l == left.end() ? 0 : l->second;
            if (machinery(name) || (n >= range.first && n <= range.second)
                || (held_from_above(name, timers_both_ways) && n < range.first)
                || (scratch_array(name) && n >= range.first - scratches && n <= range.second + scratches)) {
                continue;
            }
            std::string& to = n > range.second ? j.more : j.less;
            to += (to.empty() ? "" : "; ") + name + ": " + std::to_string(n) + ", mark " + std::to_string(range.first)
                  + (range.first == range.second ? "" : ".." + std::to_string(range.second));
        }
        return j;
    }

    const char* mode_name(drop::mode m) {
        switch (m) {
        case drop::dropped:
            return "Dropped";
        case drop::garbage:
            return "Garbage";
        default:
            return "Cycle";
        }
    }

    // The phase the case's thread is in, for a hang's line
    std::atomic<const char*> phase{"start"};

    // The case once: the object made in a frame of its own, kept as the
    // mode says, dropped as this frame returns (the dropped case's local,
    // the holder of the others); whether the maker made the path back
    SGCL_NOINLINE bool one_case(const drop::row& r, drop::mode m, drop::fixture& f) {
        tracked_ptr<drop::holder> h;
        if (m != drop::dropped) {
            h = make_tracked<drop::holder>();
        }
        drop::ctx c(m, f, h);
        phase = "make";
        r.make(c);
        phase = "drop";
        return c.cycled();
    }

    struct verdict {
        bool leaked = false;        // an unmarked case's counts not back; a marked one's not its mark's
        bool no_cycle = false;      // the cycle case and the maker made no path back
        std::string detail;
        left_counts left;           // what the case left when the wait ended
        long long wait_ms = 0;      // how long the counts took (to come back, or to equal the mark)
    };

    // How long a case without counts waits before it prints what it
    // leaves: 5 s, or SGCL_DROP_RECORD_WAIT's seconds (1 to 600). A
    // recording past a net (35 s past the plain build's 30; a sanitizer's,
    // up to 300 s, takes more) shows whether what the row leaves changes
    // inside it: a mark holds only a state that stays (DESIGN 1516)
    std::chrono::steady_clock::duration record_wait() {
        static const long seconds = [] {
            const char* v = std::getenv("SGCL_DROP_RECORD_WAIT");
            const long n = v ? std::strtol(v, nullptr, 10) : 0;
            return n >= 1 && n <= 600 ? n : 5L;
        }();
        return std::chrono::seconds(seconds);
    }

    // What a case waits for: its counts back (unmarked), equal to its
    // mark's (marked), or, for a mark without counts, record_wait(), to
    // print what it leaves
    struct expectation {
        bool marked = false;
        const mark_counts* mark = nullptr;
        bool timers_both_ways = false;   // row.timers_are_its_resource
        std::chrono::steady_clock::duration net = test_wait::hang_net();
    };

    // The settle before the count: the counts unchanged for SettleQuiet,
    // within SettleCap. The warm-up's object ends after the warm-up (an
    // idle connection's expiry at 300 ms, a dial's deadline at 1 s): two
    // looks a millisecond apart agreeing took the count before in the
    // middle of it
    constexpr auto SettleQuiet = std::chrono::milliseconds(1500);
    constexpr auto SettleCap = std::chrono::seconds(5);

    // The case on the calling thread (the case's own): warm-up, counts,
    // the case, the counts again until they are back (or equal the mark's)
    // or the net passes
    SGCL_NOINLINE verdict run_case(const drop::row& r, drop::mode m, const expectation& e) {
        verdict v;
        sgcl_test::TempDir dir("sgcl-drop");
        drop::fixture f;
        f.dir = dir.path().string();
        phase = "setup";
        if (r.setup) {
            off_frame([&] { r.setup(f); });
        }
        phase = "warm-up";
        bool cycled = false;
        cheap_counts last{-1, -1, 0};
        off_frame([&] { cycled = one_case(r, m, f); });
        if (m == drop::cycle && !cycled) {
            v.no_cycle = true;
        }
        phase = "settle";
        // the warm-up's leftovers gone as far as they go, so that the count
        // before is the steady one (a slow end of the warm-up's object
        // counted before stays below it after)
        auto same_since = std::chrono::steady_clock::now();
        test_wait::eventually([&] {
            collector::force_collect(true);
            const cheap_counts now = cheap_now();
            const bool same = now.descriptors == last.descriptors && now.threads == last.threads && now.timers == last.timers;
            last = now;
            if (!same) {
                same_since = std::chrono::steady_clock::now();
            }
            return std::chrono::steady_clock::now() - same_since >= SettleQuiet;
        }, SettleCap);
        collector::clear_stack();
        phase = "count before";
        type_counts types_before;
        cheap_counts before;
        if (e.marked) {
            // the steady counts, as the marked case's look after is
            steady_counts window;
            while (!window.full()) {
                window.look();
            }
            std::tie(before, types_before) = window.modes();
        } else {
            types_before = types_now();
            before = cheap_now();
        }
        const int partners_before = f.partner_fds;
        phase = "case";
        off_frame([&] { (void)one_case(r, m, f); });
        // the descriptors a partner opened for the case (a peer's socket,
        // closed by the teardown) are the partner's
        before.descriptors += f.partner_fds - partners_before;
        phase = "collect and count";
        cheap_counts after;
        type_counts types_after;
        const auto collect_start = std::chrono::steady_clock::now();
        bool back = false;
        if (!e.marked) {
            back = test_wait::eventually([&] {
                collector::clear_stack();
                collector::force_collect(true);
                after = cheap_now();
                if (!after.at_most(before)) {
                    return false;
                }
                types_after = types_now();
                return grown_by(types_before, types_after, f.partner_keeps).empty();
            }, e.net);
        } else {
            // a marked case: the steady counts over a window of looks, the
            // types too, since the mark names them
            steady_counts window;
            back = test_wait::eventually([&] {
                window.look();
                if (!window.full()) {
                    return false;
                }
                std::tie(after, types_after) = window.modes();
                v.left = left_of(before, after, types_before, types_after, f.partner_keeps);
                return e.mark && judge(*e.mark, v.left, e.timers_both_ways).equal();
            }, e.mark ? e.net : record_wait());
        }
        v.wait_ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()
                                                                                     - collect_start).count();
        if (!back) {
            v.leaked = true;
            std::ostringstream s;
            s << "descriptors " << after.descriptors << " (before " << before.descriptors << "), threads "
              << after.threads << " (before " << before.threads << "), timers " << after.timers << " (before "
              << before.timers << ")";
            if (after.threads > before.threads) {
                s << " [threads: the process's " << after.process_threads << " (before " << before.process_threads
                  << "), the blocking pool's " << after.pool_threads << " (before " << before.pool_threads << "), idle "
                  << after.pool_idle << " (before " << before.pool_idle << "), the collector's helpers " << after.helpers
                  << " (before " << before.helpers << ")]";
            }
            if (after.at_most(before)) {
                s << ", live objects grown:" << grown(types_before, types_after, f.partner_keeps);
            }
            v.detail = s.str();
        }
        phase = "teardown";
        off_frame([&] {
            for (size_t i = f.teardown.size(); i-- > 0;) {
                f.teardown[i]();
            }
            f.teardown.clear();
            for (size_t i = f.owned.size(); i-- > 0;) {
                f.owned[i].reset();
            }
            f.owned.clear();
            f.keep.clear();
            f.extra = nullptr;
        });
        phase = "done";
        return v;
    }

    // The case on a thread of its own, waited for with the hang net and a
    // minute more; a hang ends the program (see the head)
    verdict run_on_thread(const drop::row& r, drop::mode m, const expectation& e) {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        verdict v;
        phase = "start";
        std::thread t([&] {
            verdict out = run_case(r, m, e);
            collector::clear_stack();
            std::lock_guard<std::mutex> lock(mu);
            v = std::move(out);
            done = true;
            cv.notify_all();
        });
        {
            std::unique_lock<std::mutex> lock(mu);
            const auto net = e.net + std::chrono::minutes(1);
            if (!cv.wait_for(lock, net, [&] { return done; })) {
                std::fprintf(stderr, "[drop] HANG: %s, case %s, phase \"%s\" has not returned within %lld s: aborting\n",
                             r.type, mode_name(m), phase.load(),
                             (long long)std::chrono::duration_cast<std::chrono::seconds>(net).count());
                std::fflush(stderr);
                std::abort();
            }
        }
        t.join();
        return v;
    }

    // The runtime's threads and queues made once, before the first case
    void warm_once() {
        static bool warm = [] {
            sgcl_test::warm_the_runtime();
            return true;
        }();
        (void)warm;
    }

    // A mark's counts for a case: row.left by the case's index
    const char* mark_of(const drop::row& r, drop::mode m) {
        return r.left[m == drop::dropped ? 0 : m == drop::garbage ? 1 : 2];
    }

    // How a case runs: marked or not, with the mark's counts read. With
    // SGCL_DROP_RECORD_LEFT set in the environment, a marked case is run as
    // one without counts: it waits 5 s (record_wait) and fails printing what it leaves,
    // the way tests/drop/left.h is written
    expectation expect_of(const drop::row& r, drop::mode m, mark_counts& storage) {
        expectation e;
        e.marked = (r.known && (r.known_modes & m)) || (r.alive && (r.alive_modes & m))
                   || (r.undecided && (r.undecided_modes & m));
        static const bool record = std::getenv("SGCL_DROP_RECORD_LEFT") != nullptr;
        if (e.marked && mark_of(r, m) && !record) {
            storage = parse_left(mark_of(r, m));
            e.mark = &storage;
        }
        e.timers_both_ways = r.timers_are_its_resource;
        return e;
    }

    // A marked case's verdict: empty when it left what its mark says, else
    // the failure's text
    std::string marked_failure(const drop::row& r, drop::mode m, const verdict& v) {
        const char* mark = mark_of(r, m);
        const std::string left = format_left(v.left);
        if (!mark || std::getenv("SGCL_DROP_RECORD_LEFT")) {
            return std::string(r.type) + " " + mode_name(m) + ": the mark gives no counts for this case (row.left); "
                   + "it leaves: \"" + left + "\"";
        }
        const mark_counts counts = parse_left(mark);
        if (!judges_both_ways(counts, r.timers_are_its_resource)) {
            return std::string(r.type) + " " + mode_name(m) + ": its mark holds no name both ways (\"" + mark
                   + "\": every name machinery, or threads and timers held from above), so it fails on neither a "
                   + "new leak nor a fix: a mistake of the table (row.left, row.timers_are_its_resource)";
        }
        const judgement j = judge(counts, v.left, r.timers_are_its_resource);
        std::string out;
        if (!j.more.empty()) {
            out += std::string(r.type) + " " + mode_name(m) + " leaves more than its mark, a new leak: " + j.more + "\n";
        }
        if (!j.less.empty()) {
            out += std::string(r.type) + " " + mode_name(m) + " leaves less than its mark: take the mark off, or "
                   + "lower its count: " + j.less + "\n";
        }
        if (!out.empty()) {
            out += "  it leaves: \"" + left + "\"\n  its mark:   \"" + mark + "\"";
        }
        return out;
    }

    class DropCase : public ::testing::Test {
    public:
        DropCase(const drop::row* r, drop::mode m)
        : _row(r), _mode(m) {
        }

        void TestBody() override {
            const drop::row& r = *_row;
            const bool known = r.known && (r.known_modes & _mode);
            const bool alive = r.alive && (r.alive_modes & _mode);
            const bool undecided = r.undecided && (r.undecided_modes & _mode);
            if (known && r.known_hang) {
                GTEST_SKIP() << "known hang, not run: " << r.known;
            }
            if ((known || alive || undecided) && !std::getenv("SGCL_DROP_IN_CHILD")) {
                run_in_child();
                return;
            }
            if (const char* ran = std::getenv("SGCL_DROP_RAN")) {
                // the parent's check that this process ran its case
                const int fd = ::open(ran, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
                if (fd >= 0) {
                    ::close(fd);
                }
            }
            warm_once();
            mark_counts storage;
            const auto start = std::chrono::steady_clock::now();
            const verdict v = run_on_thread(r, _mode, expect_of(r, _mode, storage));
            const long long ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(
                                     std::chrono::steady_clock::now() - start)
                                     .count();
            std::printf("[drop] %s %s: %lld ms, counts waited %lld ms\n", r.type, mode_name(_mode), ms, v.wait_ms);
            if (v.no_cycle) {
                if (!r.no_cycle) {
                    ADD_FAILURE() << r.type << ": the cycle case made no path back to the program's object, and the row "
                                  << "gives no reason (row.no_cycle)";
                } else {
                    std::printf("[drop] %s: no cycle: %s (the case ran as garbage)\n", r.type, r.no_cycle);
                }
            }
            if (known || alive || undecided) {
                const std::string failure = marked_failure(r, _mode, v);
                EXPECT_TRUE(failure.empty()) << failure;
                if (failure.empty()) {
                    std::printf("[drop] %s %s: %s: %s\n    leaves %s\n", r.type, mode_name(_mode),
                                known ? "known" : alive ? "alive" : "undecided",
                                known ? r.known : alive ? r.alive : r.undecided, format_left(v.left).c_str());
                }
                return;
            }
            EXPECT_FALSE(v.leaked) << r.type << " dropped without close() (" << mode_name(_mode)
                                   << "), collected, left: " << v.detail;
        }

    private:
        // A marked case in a process of its own (this program, filtered to
        // the case, SGCL_DROP_IN_CHILD set): what the marked rows before it
        // left (a connection, its reader's loop, a keep-alive timer) is not
        // in its process, whose counts it would move as it goes; the child
        // prints its lines, and its status is the case's
        void run_in_child() {
            const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
            const std::string self = ::testing::internal::GetArgvs()[0];
            const std::string filter = std::string("--gtest_filter=") + info->test_suite_name() + "." + info->name();
            std::vector<std::string> args = {self, filter, "--gtest_brief=1"};
            std::vector<char*> argv;
            for (auto& a : args) {
                argv.push_back(a.data());
            }
            argv.push_back(nullptr);
            // the child runs its one case whatever this run's sharding or
            // output file (as tests/core/keyed_hash.cpp's child does), and
            // says that it ran it: a file the case writes, so that a child
            // whose filter selected nothing fails
            sgcl_test::TempDir dir("sgcl-drop-child");
            const std::string ran = dir.path().string() + "/ran";
            std::vector<std::string> env_strings = {"SGCL_DROP_IN_CHILD=1", "SGCL_DROP_RAN=" + ran};
            for (char** e = environ; *e; ++e) {
                const std::string_view v(*e);
                if (!v.starts_with("GTEST_SHARD_INDEX=") && !v.starts_with("GTEST_TOTAL_SHARDS=")
                    && !v.starts_with("GTEST_OUTPUT=") && !v.starts_with("SGCL_DROP_IN_CHILD=")
                    && !v.starts_with("SGCL_DROP_RAN=")) {
                    env_strings.push_back(*e);
                }
            }
            std::vector<char*> envp;
            for (auto& e : env_strings) {
                envp.push_back(e.data());
            }
            envp.push_back(nullptr);
            std::fflush(stdout);
            std::fflush(stderr);
            pid_t pid = 0;
            const int started = ::posix_spawn(&pid, self.c_str(), nullptr, nullptr, argv.data(), envp.data());
            ASSERT_EQ(started, 0) << "posix_spawn of " << self << ": " << std::strerror(started);
            int status = 0;
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
                << _row->type << " " << mode_name(_mode) << ": the marked case failed in its own process (its lines "
                << "above), status " << status;
            EXPECT_EQ(::access(ran.c_str(), F_OK), 0)
                << _row->type << " " << mode_name(_mode) << ": its own process ran no case (" << filter << ")";
        }

        const drop::row* _row;
        drop::mode _mode;
    };

    // The test's name from the type's: letters, digits and '_' ("net::http::server" -> net_http_server)
    std::string test_name(const char* type) {
        std::string out;
        for (const char* p = type; *p; ++p) {
            if (std::isalnum((unsigned char)*p)) {
                out += *p;
            } else if (out.empty() || out.back() != '_') {
                out += '_';
            }
        }
        return out;
    }

    const bool registered = [] {
        for (const drop::row& r : drop::table()) {
            const std::string suite = "DropUnclosed_" + test_name(r.type);
            if (r.no_row) {
                ::testing::RegisterTest(suite.c_str(), "NoRow", nullptr, nullptr, __FILE__, __LINE__,
                                        [&r]() -> ::testing::Test* {
                                            struct skip : ::testing::Test {
                                                const drop::row* row;
                                                explicit skip(const drop::row* x) : row(x) {}
                                                void TestBody() override {
                                                    GTEST_SKIP() << "no row: " << row->no_row;
                                                }
                                            };
                                            return new skip(&r);
                                        });
                continue;
            }
            for (drop::mode m : {drop::dropped, drop::garbage, drop::cycle}) {
                ::testing::RegisterTest(suite.c_str(), mode_name(m), nullptr, nullptr, __FILE__, __LINE__,
                                        [&r, m]() -> ::testing::Test* { return new DropCase(&r, m); });
            }
        }
        return true;
    }();

    // The harness's own check of a mark (DESIGN 1275), both ways: a row
    // that opens N descriptors, each closed by the teardown, so kept past
    // the count, marked "descriptors +1"
    template<int N>
    void open_kept(drop::ctx& c) {
        for (int i = 0; i < N; ++i) {
            const int fd = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
            ASSERT_GE(fd, 0);
            c.fix().teardown.push_back([fd] { ::close(fd); });
        }
    }

    constexpr const char* one_descriptor = "descriptors +1";

    std::string self_check(void (*make)(drop::ctx&)) {
        const drop::row r = DROP_ROW("drop::self_check", .make = make, .known = "the harness's own check",
                                     .known_modes = drop::all_modes, .left = {one_descriptor, one_descriptor, one_descriptor});
        warm_once();
        mark_counts storage;
        expectation e = expect_of(r, drop::dropped, storage);
        // a case that never equals its mark waits the whole net: 5 s here,
        // past the 2 s window of its steady counts
        e.net = std::chrono::seconds(5);
        return marked_failure(r, drop::dropped, run_on_thread(r, drop::dropped, e));
    }

    TEST(DropHarness, MarkEqualPasses) {
        EXPECT_EQ(self_check(open_kept<1>), "");
    }

    TEST(DropHarness, MarkMoreIsANewLeak) {
        const std::string failure = self_check(open_kept<2>);
        EXPECT_NE(failure.find("leaves more than its mark, a new leak: descriptors: 2, mark 1"), std::string::npos)
            << failure;
        EXPECT_EQ(failure.find("take the mark off"), std::string::npos) << failure;
    }

    TEST(DropHarness, MarkLessTakesTheMarkOff) {
        const std::string failure = self_check(open_kept<0>);
        EXPECT_NE(failure.find("leaves less than its mark: take the mark off, or lower its count: descriptors: 0, mark 1"),
                  std::string::npos)
            << failure;
        EXPECT_EQ(failure.find("a new leak"), std::string::npos) << failure;
    }

    // The form of a mark read back as written
    TEST(DropHarness, MarkForm) {
        const mark_counts l = parse_left("descriptors +2; timers +1..3; net::x::State<a, b> +1");
        EXPECT_EQ(l.at("descriptors"), (std::pair<long, long>{2, 2}));
        EXPECT_EQ(l.at("timers"), (std::pair<long, long>{1, 3}));
        EXPECT_EQ(l.at("net::x::State<a, b>"), (std::pair<long, long>{1, 1}));
        EXPECT_TRUE(parse_left("nothing").empty());
        EXPECT_EQ(parse_left("timers").at("timers"), (std::pair<long, long>{-1, -1}));
        EXPECT_EQ(format_left({{"timers", 2}, {"descriptors", 1}, {"a::B", 3}}), "descriptors +1; timers +2; a::B +3");
        EXPECT_EQ(format_left({}), "nothing");
        // a range: within passes, above is more, below less; a name the mark lacks is 0..0
        EXPECT_TRUE(judge(l, {{"descriptors", 2}, {"timers", 3}, {"net::x::State<a, b>", 1}}).equal());
        EXPECT_EQ(judge(l, {{"descriptors", 2}, {"timers", 4}, {"net::x::State<a, b>", 1}}).more, "timers: 4, mark 1..3");
        EXPECT_EQ(judge(l, {{"descriptors", 1}, {"timers", 2}, {"net::x::State<a, b>", 1}}).less, "descriptors: 1, mark 2");
        // the threads and timers held from above only, the runtime's machinery not at all
        EXPECT_TRUE(judge(l, {{"descriptors", 2}, {"net::x::State<a, b>", 1}}).equal());
        EXPECT_TRUE(judge(l, {{"descriptors", 2}, {"timers", 2}, {"net::x::State<a, b>", 1},
                              {"async::detail::SelectState", 9}}).equal());
        EXPECT_EQ(judge(l, {{"descriptors", 2}, {"timers", 1}, {"net::x::State<a, b>", 1}, {"y::Z", 1}}).more,
                  "y::Z: 1, mark 0");
        // machinery by name, not by the async::detail prefix: a row's own
        // state of async::detail (a signal wait, its channel's state) is held
        // both ways, so a second registration is a new leak
        EXPECT_EQ(judge(parse_left(drop::left::async_signals_dropped),
                        {{"async::detail::SignalWait", 2}, {"async::detail::ChannelState<int>", 1}})
                      .more,
                  "async::detail::SignalWait: 2, mark 1");
        EXPECT_EQ(judge(parse_left(drop::left::async_signals_dropped), {}).less,
                  "async::detail::ChannelState<int>: 0, mark 1; async::detail::SignalWait: 0, mark 1");
        EXPECT_TRUE(judge(parse_left("async::detail::SignalWait +1"),
                          {{"async::detail::SignalWait", 1}, {"async::detail::ChannelState<int>::Waiter", 3},
                           {"async::detail::ChannelState<int>::Slot [][]", 2}, {"async::detail::ChannelState<void>", 4}})
                        .equal());
        // timers held both ways for a row whose resource is a timer
        EXPECT_TRUE(judge(parse_left("timers +1"), {}).equal());
        EXPECT_EQ(judge(parse_left("timers +1"), {}, true).less, "timers: 0, mark 1");
        // a mark that holds no name both ways
        EXPECT_FALSE(judges_both_ways(parse_left("timers +1; async::detail::SelectState +1"), false));
        EXPECT_TRUE(judges_both_ways(parse_left("timers +1; async::detail::SelectState +1"), true));
        EXPECT_FALSE(judges_both_ways(parse_left("nothing"), false));
        EXPECT_TRUE(judges_both_ways(parse_left("descriptors +1"), false));
    }

    // Every mark of the table holds a name both ways, so that each marked
    // case fails on a new leak of the row's own and on its fix
    TEST(DropHarness, TableMarksJudgeBothWays) {
        size_t marks = 0;
        for (const drop::row& r : drop::table()) {
            for (drop::mode m : {drop::dropped, drop::garbage, drop::cycle}) {
                const bool marked = (r.known && (r.known_modes & m)) || (r.alive && (r.alive_modes & m))
                                    || (r.undecided && (r.undecided_modes & m));
                if (!marked) {
                    continue;
                }
                ++marks;
                const char* mark = mark_of(r, m);
                ASSERT_NE(mark, nullptr) << r.type << " " << mode_name(m) << ": a marked case without row.left";
                EXPECT_TRUE(judges_both_ways(parse_left(mark), r.timers_are_its_resource))
                    << r.type << " " << mode_name(m) << ": its mark \"" << mark << "\" holds no name both ways";
            }
        }
        EXPECT_GT(marks, 0u);
    }

    // A marked case whose mark holds no name both ways fails as a mistake
    // of the table, whatever it leaves
    TEST(DropHarness, MarkJudgingNothingFails) {
        const drop::row r = DROP_ROW("drop::self_check", .make = open_kept<0>, .known = "the harness's own check",
                                     .known_modes = drop::all_modes,
                                     .left = {"timers +1", "timers +1", "timers +1"});
        verdict v;
        const std::string failure = marked_failure(r, drop::dropped, v);
        EXPECT_NE(failure.find("holds no name both ways"), std::string::npos) << failure;
        EXPECT_NE(failure.find("a mistake of the table"), std::string::npos) << failure;
    }

    // A timer alive in the process does not let a case leave what a timer
    // could hold: the setup keeps an armed timer (an event set after an
    // hour), the maker one signal channel of its own in the fixture's list,
    // past the count; that channel is a leak, not a timer's
    void armed_timer_setup(drop::fixture& f) {
        f.hold(async::after(std::chrono::hours(1)));
    }

    void one_channel_kept(drop::ctx& c) {
        c.fix().hold(async::channel<void>());
    }

    TEST(DropHarness, TimerHeldObjectsCountedFromTheHeaps) {
        const drop::row r = DROP_ROW("drop::self_check", .make = one_channel_kept, .setup = armed_timer_setup);
        warm_once();
        mark_counts storage;
        expectation e = expect_of(r, drop::dropped, storage);
        e.net = std::chrono::seconds(5);
        const verdict v = run_on_thread(r, drop::dropped, e);
        EXPECT_TRUE(v.leaked) << "a signal channel kept past the count passed beside an armed timer";
        EXPECT_NE(v.detail.find("ChannelState<void> +1"), std::string::npos) << v.detail;
    }

    // A partner's connection that lives through the count with its read
    // deadline's weak timer in a heap at the count before: armed by a read
    // under an hour's deadline that waited until the peer's byte came, the
    // deadline then cleared (the timer stays until its time). The case's
    // maker, at its second run (the first is the warm-up), moves the
    // deadline to now and reads, so that the timer is moved earlier, fires
    // and leaves its heap during the case, while the connection, and the
    // weak cell its descriptor keeps for its timers, live on. The case
    // makes and leaves nothing (DESIGN 1516)
    struct live_timer_partner {
        net::listener l;
        net::connection near;   // the side whose read deadline arms the timer
        int far = -1;           // the peer's plain socket, which writes the byte
        int runs = 0;
    };

    void live_timer_setup(drop::fixture& f) {
        tracked_ptr p = make_tracked<live_timer_partner>();
        p->l = net::tcp::listen("127.0.0.1:0").value();
        p->far = ::socket(AF_INET, SOCK_STREAM, 0);
        ASSERT_GE(p->far, 0);
        f.extra = tracked_ptr<void>(p);
        f.teardown.push_back([p] {
            (void)p->near.close();
            (void)p->l.close();
            ::close(p->far);
        });
        sockaddr_in to{};
        to.sin_family = AF_INET;
        to.sin_port = htons(uint16_t(p->l.local_endpoint().port()));
        to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ASSERT_EQ(::connect(p->far, reinterpret_cast<const sockaddr*>(&to), sizeof(to)), 0) << std::strerror(errno);
        p->near = p->l.accept().value();
        // the read waits for a byte the peer's thread writes a moment
        // later; one that came first was read without a wait and armed
        // nothing, and the next one is waited for (a look at the heaps
        // decides, not a time)
        const size_t held_before = async::detail::timers_instance().held().weak_cells;
        p->near.set_read_deadline(sgcl::clock::now() + std::chrono::hours(1));
        for (int i = 0; i < 100 && async::detail::timers_instance().held().weak_cells == held_before; ++i) {
            const int far = p->far;
            std::thread writer([far] {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                (void)::write(far, "x", 1);
            });
            byte got{};
            const bool read = bool(p->near.read(span<byte>(&got, 1)));
            writer.join();
            ASSERT_TRUE(read);
        }
        p->near.set_read_deadline(time_point());
        ASSERT_EQ(async::detail::timers_instance().held().weak_cells, held_before + 1)
            << "the partner's read never waited under its deadline: no timer stands for the count before";
    }

    void live_timer_fires(drop::ctx& c) {
        const tracked_ptr<live_timer_partner> p = static_pointer_cast<live_timer_partner>(c.fix().extra);
        if (++p->runs < 2) {
            return;   // the warm-up: the timer stays for the count before
        }
        p->near.set_read_deadline(sgcl::clock::now() + std::chrono::milliseconds(1));
        byte got{};
        EXPECT_FALSE(p->near.read(span<byte>(&got, 1)));   // the timer fired: its wait ended, past its deadline
    }

    TEST(DropHarness, AWeakTimerOfALiveOwnerLeavingTheHeapIsNoLeak) {
        const drop::row r = DROP_ROW("drop::self_check", .make = live_timer_fires, .setup = live_timer_setup);
        warm_once();
        mark_counts storage;
        expectation e = expect_of(r, drop::dropped, storage);
        e.net = std::chrono::seconds(5);
        const verdict v = run_on_thread(r, drop::dropped, e);
        EXPECT_FALSE(v.leaked) << "a partner's weak timer leaving its heap charged the case: " << v.detail;
    }
}
