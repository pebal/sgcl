//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/slog/rotating_file.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/blocking.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/os.h>
#include <sgcl/io/path.h>
#include <sgcl/slog/rotating_file.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace sgcl::inline v1::slog {
    namespace detail {
        struct RotatingState {
            // The stream's primitives on the state, what a value made of the
            // handle calls: the handle's forms over this state
            expected<size_t, io::error> write(span<const byte> data);
            expected<void, io::error> close();

            string path;
            string stem;                 // the name without its extension, the directory before it
            string ext;                  // ".log", or empty
            rotation r;
            atomic<io::file> current;
            std::atomic<uint64_t> size{0};
            std::atomic<int64_t> next{std::numeric_limits<int64_t>::max()};   // the cron's next time, ns since 1970
            std::atomic<bool> rotating{false};
            std::atomic<bool> closed{false};
            std::atomic<bool> maintaining{false};   // a job of maintain() queued or running
            std::atomic<bool> dirty{false};         // a rotation since the job last looked
            std::atomic<bool> failing{false};       // a rotation failed and none succeeded since: said on stderr once
            // rules-lint: ok X3: failing and unstarted change only at a rotation's or a start's outcome, read first and written
            // only when they change (say_once, rotate, start_maintenance), so no write per record shares the line
            std::atomic<bool> unstarted{false};     // a start of maintain() refused and none made since: said on stderr once
            bool renamed = false;                   // the file renamed and the path not opened again (the rotation's winner only)
            std::mutex retired_lock;
            vector<RetiredFile> retired;            // the descriptors rotations closed, until their writes in flight end
            string pending;                         // the base name a rotation renames the file to, set before the rename, until its descriptor is retired
            async::stop_source watch;   // the SIGHUP watch's stop
            optional<async::channel<int>> sighup;   // reopen_on_sighup's registration: forgotten at close and at the watch's end, never left to the process (DESIGN 1139)

            // The rotated files of this log in the directory, oldest first:
            // stem-<23 characters of time>[-n]ext[.gz], nothing else (the
            // files of another log in the directory, app.log beside app,
            // are not this one's: audit io-slog 15). A file whose gzip has
            // not finished (name and name.gz both there) is listed once,
            // under its plain name
            vector<string> rotated() const noexcept {
                vector<string> out;
                string dir = io::path::dir(path);
                string prefix = io::path::base(stem) + string("-");
                auto entries = io::read_dir(dir);
                if (!entries) {
                    return out;
                }
                std::string_view p(prefix.data(), prefix.size());
                std::string_view x(ext.data(), ext.size());
                std::vector<std::string> plain;      // the names listed without .gz, to drop their .gz
                for (auto& e : *entries) {
                    std::string_view n(e.name.data(), e.name.size());
                    if (n.size() < p.size() + 23 || n.substr(0, p.size()) != p) {
                        continue;
                    }
                    std::string_view rest = n.substr(p.size());
                    const bool gz = rest.size() >= 3 && rest.substr(rest.size() - 3) == ".gz";
                    if (gz) {
                        rest.remove_suffix(3);
                    }
                    if (rest.size() < x.size() || rest.substr(rest.size() - x.size()) != x) {
                        continue;
                    }
                    rest.remove_suffix(x.size());
                    if (!rotated_rest(rest)) {
                        continue;
                    }
                    if (!gz) {
                        plain.emplace_back(n);
                    }
                    out.push_back(e.path);
                }
                if (!plain.empty()) {
                    std::sort(plain.begin(), plain.end());
                    vector<string> kept;
                    for (auto& f : out) {
                        string b = io::path::base(f);
                        std::string_view n(b.data(), b.size());
                        if (n.size() > 3 && n.substr(n.size() - 3) == ".gz" && std::binary_search(plain.begin(), plain.end(), std::string(n.substr(0, n.size() - 3)))) {
                            continue;
                        }
                        kept.push_back(f);
                    }
                    out = std::move(kept);
                }
                // by the time, then by the number after it ("-1" after none,
                // "-10" after "-9"): a name taken in one millisecond
                const size_t at = prefix.size();   // in the name, past stem-
                auto key = [at](const string& f) {
                    string base = io::path::base(f);
                    std::string_view n(base.data(), base.size());
                    std::string_view stamp = n.substr(at, 23);
                    uint64_t k = 0;
                    if (n.size() > at + 23 && n[at + 23] == '-') {
                        for (size_t i = at + 24; i < n.size() && n[i] >= '0' && n[i] <= '9'; ++i) {
                            k = k * 10 + uint64_t(n[i] - '0');
                        }
                    }
                    return pair<std::string, uint64_t>(std::string(stamp), k);
                };
                std::sort(out.begin(), out.end(), [&](const string& a, const string& b) {
                    return key(a) < key(b);
                });
                return out;
            }

            // The descriptors the rotations closed, waited for until the
            // writes in flight on them have ended (each a write(2) to a
            // file, so the wait is short; ten seconds at most in all)
            void settle() noexcept {
                for (int i = 0; i < 10000; ++i) {
                    bool all = true;
                    {
                        std::lock_guard<std::mutex> g(retired_lock);
                        for (auto& e : retired) {
                            all = all && io::detail::FileAccess::released(e.file);
                        }
                    }
                    if (all) {
                        return;
                    }
                    sgcl::detail::parked([&] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); });
                }
            }

            // The base names of the rotated files that may still take
            // writes, looked at after the directory was listed: the name a
            // rotation is renaming the file to (set before its rename, so a
            // file the listing found renamed is here, retired, or released)
            // and the names of the retired descriptors not released yet;
            // the released ones let go of
            std::vector<std::string> busy() noexcept {
                std::vector<std::string> out;
                std::lock_guard<std::mutex> g(retired_lock);
                if (!pending.empty()) {
                    out.emplace_back(pending.as_string_view());
                }
                vector<RetiredFile> held;
                for (auto& e : retired) {
                    if (!io::detail::FileAccess::released(e.file)) {
                        out.emplace_back(e.name.as_string_view());
                        held.push_back(e);
                    }
                }
                retired = std::move(held);
                return out;
            }

            // A rotated file gzipped: name.gz written (a temporary renamed
            // into place: a reader of *.gz never sees half of one), synced
            // with its directory, and only then the plain file removed, so
            // that a power cut leaves one of the two whole
            static void compress_one(const string& f) noexcept {
                if (!compress::gzip::compress_file(f, {.keep = true})) {
                    return;
                }
                if (!sync_path(f + string(".gz")) || !sync_path(io::path::dir(f))) {
                    return;   // both kept: the next job tries again
                }
                (void)io::remove(f);
            }

            // The work after rotations, off the logging thread, one job at a
            // time: every rotated file not yet gzipped compressed (when the
            // rotation asks for it), then those past `keep` removed; again
            // while rotations came meanwhile. A file is gzipped only when no
            // write can reach it any more: the directory listed first, then
            // the names still busy taken (busy()), and a plain file of the
            // listing among them left for a later job. A rotation of
            // another thread renaming a file after the job's snapshot of
            // the descriptors no longer has its file gzipped and removed
            // under its writes (final review of P27, finding 1)
            void maintain() noexcept {
                for (;;) {
                    dirty.store(false, std::memory_order_release);
                    if (r.compress) {
                        settle();
                        vector<string> files = rotated();
                        const std::vector<std::string> held = busy();
                        for (auto& f : files) {
                            std::string_view n(f.data(), f.size());
                            if (n.size() >= 3 && n.substr(n.size() - 3) == ".gz") {
                                continue;
                            }
                            string base = io::path::base(f);
                            if (std::find(held.begin(), held.end(), std::string(base.as_string_view())) != held.end()) {
                                continue;
                            }
                            compress_one(f);
                        }
                    }
                    prune();
                    if (dirty.load(std::memory_order_acquire)) {
                        continue;
                    }
                    // The flag given back, then the look at `dirty`: a
                    // store and a load that must see the other side's
                    // store, start_maintenance's `dirty` then its exchange
                    // of the flag (pitfall 23). All four sequentially
                    // consistent, so that one of the two sides sees the
                    // other: the rotation's exchange finds the flag given
                    // back and queues a job, or this look finds `dirty` and
                    // takes the flag again. With release and acquire both
                    // could miss (the store's buffer passed by the load on
                    // x86; arm64's release-then-acquire order hides it):
                    // the rotation's work waited for the next rotation
                    // (DESIGN 1500, the review of package 1495, L3)
                    maintaining.store(false, std::memory_order_seq_cst);
                    if (!dirty.load(std::memory_order_seq_cst) || maintaining.exchange(true, std::memory_order_seq_cst)) {
                        return;
                    }
                }
            }

            // The rotated files past `keep` removed, oldest first (a file
            // with its gzip half done: both of its names)
            void prune() const noexcept {
                if (r.keep == 0) {
                    return;
                }
                vector<string> files = rotated();
                for (size_t i = 0; i + r.keep < files.size(); ++i) {
                    (void)io::remove(files[i]);
                    std::string_view n(files[i].data(), files[i].size());
                    if (n.size() < 3 || n.substr(n.size() - 3) != ".gz") {
                        (void)io::remove(files[i] + string(".gz"));
                    }
                }
            }

            int64_t next_time(int64_t now_ns) const noexcept {
                if (!r.at) {
                    return std::numeric_limits<int64_t>::max();
                }
                auto t = r.at->next(time::datetime::from_unix_nano(now_ns, r.at->zone()));
                return t ? t->unix_nano() : std::numeric_limits<int64_t>::max();
            }

            static expected<io::file, io::error> open_file(const string& path) noexcept {
                return io::open(path, io::open_flags::write | io::open_flags::create | io::open_flags::append, io::permissions(0644));
            }

            // A rotation that failed, said on stderr once until one succeeds.
            // stderr's write throws std::system_error where it waits on the
            // reactor (a descriptor 2 that is non-blocking and full) and the
            // reactor's thread cannot be made: the line is dropped, the flag
            // let go of for the next failure to say it, the record written
            // all the same (DESIGN 1151; the throw ended the program from
            // this noexcept function)
            void rotation_failed(const io::error& e) noexcept {
                say_once(failing, "a rotation failed (the writes go on in the file they had): ", e);
            }

            // A start of the work after rotations that the blocking pool
            // refused, said on stderr once until a start succeeds, as a
            // failed rotation is (DESIGN 1495)
            void maintenance_refused(const io::error& e) noexcept {
                say_once(unstarted, "the gzip and the removal of the rotated files could not be started (the next rotation starts them): ", e);
            }

            // One line on stderr while `said` is clear, `said` then set; a
            // line stderr's write refuses lets go of it again (DESIGN 1151).
            // Read before the exchange: while rotations fail every write
            // comes here, and a flag already set is not written again
            // (the line it shares with `size`, DESIGN 1500)
            static void say_once(std::atomic<bool>& said, std::string_view what, const io::error& e) noexcept {
                if (!said.load(std::memory_order_relaxed) && !said.exchange(true, std::memory_order_relaxed)) {
                    std::string text = "sgcl::slog: rotating_file: ";
                    text += what;
                    string m = e.message();
                    text.append(m.data(), m.size());
                    text += '\n';
                    try {
                        (void)io::stderr.write(string_view(text));
                    } catch (const std::system_error&) {
                        said.store(false, std::memory_order_relaxed);
                    }
                }
            }

            // The rotation, by the one thread that wins the flag, of the
            // file it saw (another rotation may have done it meanwhile)
            expected<void, io::error> rotate(const io::file& seen, bool forced) {
                if (rotating.exchange(true, std::memory_order_acquire)) {
                    return {};
                }
                struct Release {
                    std::atomic<bool>& flag;
                    ~Release() {
                        flag.store(false, std::memory_order_release);
                    }
                } release{rotating};
                io::file old = current.load();
                if (closed.load(std::memory_order_acquire) || (!forced && old != seen)) {
                    return {};
                }
                time::datetime now = time::now();
                if (!renamed) {   // a rename that went through before an open that did not: the path is only opened
                    time::datetime utc = now.in(time::zone::utc());
                    char buf[40];
                    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d-%02d-%02d.%03d", utc.year(), int(utc.month()), utc.day(), utc.hour(), utc.minute(), utc.second(), utc.nanosecond() / 1000000);
                    string stamp(buf);
                    string target = stem + string("-") + stamp + ext;
                    for (int n = 1; io::exists(target) || io::exists(target + string(".gz")); ++n) {
                        target = stem + string("-") + stamp + string("-") + string(std::to_string(n)) + ext;
                    }
                    {
                        std::lock_guard<std::mutex> g(retired_lock);   // busy before the rename: a job's listing never sees it free
                        pending = io::path::base(target);
                    }
                    if (auto e = io::rename(path, target); !e) {
                        std::lock_guard<std::mutex> g(retired_lock);
                        pending = string();
                        return unexpected(e.error());
                    }
                    renamed = true;
                }
                auto f = open_file(path);
                if (!f) {
                    return unexpected(f.error());   // the writes go on in the renamed file: its name stays pending
                }
                renamed = false;
                current.store(*f);
                size.store(0, std::memory_order_relaxed);
                next.store(next_time(now.unix_nano()), std::memory_order_relaxed);
                if (failing.load(std::memory_order_relaxed)) {
                    failing.store(false, std::memory_order_relaxed);   // written only when it changes (say_once)
                }
                retire(old);
                if (closed.load(std::memory_order_acquire)) {
                    (void)f->close();   // a close() meanwhile closed the old one
                }
                start_maintenance();
                return {};
            }

            // The descriptor a rotation took the writes from, with the name
            // its file was renamed to: busy until released, then free for
            // the gzip; closed (the ::close by the last write still on it,
            // a write that comes later made again on the new file)
            void retire(io::file& old) noexcept {
                {
                    std::lock_guard<std::mutex> g(retired_lock);
                    if (r.compress && !pending.empty()) {
                        retired.push_back(RetiredFile{old, pending});
                    }
                    pending = string();
                }
                (void)old.close();
            }

            // A job of maintain() queued unless one is (one job at a time:
            // a gzip never races a removal); none for a rotation that asks
            // for no work (no gzip and keep 0: the job would list the
            // directory and change nothing). go_blocking throws where the
            // pool has no thread and cannot start one (std::system_error, the
            // job dropped and never run; a std container's bad_alloc on the
            // way): the flag is given back and `dirty` left set, so the next
            // rotation or reopen starts the job, which takes every rotated
            // file the directory holds; the refusal is said once on stderr
            // until a start succeeds. Never thrown from here: a write is
            // neither failed nor ended for the work after its rotation, and
            // before this the throw ended the program from this noexcept
            // function, the flag left set for good (DESIGN 1495)
            void start_maintenance() noexcept {
                if (!r.compress && r.keep == 0) {
                    return;
                }
                dirty.store(true, std::memory_order_seq_cst);   // seq_cst both: against maintain()'s end (its comment)
                if (maintaining.exchange(true, std::memory_order_seq_cst)) {
                    return;
                }
                try {
                    async::go_blocking([self = tracked_ptr<RotatingState>(this)] { self->maintain(); });
                    if (unstarted.load(std::memory_order_relaxed)) {
                        unstarted.store(false, std::memory_order_relaxed);   // written only when it changes (say_once)
                    }
                } catch (const std::system_error& e) {
                    maintaining.store(false, std::memory_order_release);
                    maintenance_refused(io::error(e.code(), "maintain", path));
                } catch (const std::bad_alloc&) {
                    maintaining.store(false, std::memory_order_release);
                    maintenance_refused(io::error(std::make_error_code(std::errc::not_enough_memory), "maintain", path));
                }
            }

            // The path opened again: the file an outside tool moved away
            // is let go of, the writes go to the new one. Under the
            // rotation's flag (a rotation of another thread finishes
            // first); after a rename of ours whose open failed, the renamed
            // file is retired as a rotation retires it and `renamed`
            // cleared, so that the next rotation renames the reopened file
            // again (it only opened the path before, and the file grew past
            // max_size for a cycle: final review of P27)
            expected<void, io::error> reopen() {
                if (closed.load(std::memory_order_acquire)) {
                    return unexpected(io::error(io::errc::closed, "reopen", path));
                }
                while (rotating.exchange(true, std::memory_order_acquire)) {
                    std::this_thread::yield();   // a rotation: a rename and an open
                }
                struct Release {
                    std::atomic<bool>& flag;
                    ~Release() {
                        flag.store(false, std::memory_order_release);
                    }
                } release{rotating};
                auto f = open_file(path);
                if (!f) {
                    return unexpected(f.error());
                }
                auto info = io::stat(path);
                io::file old = current.load();
                current.store(*f);
                size.store(info ? info->size : 0, std::memory_order_relaxed);
                if (renamed) {
                    renamed = false;
                    retire(old);
                    start_maintenance();
                }
                return {};
            }
        };
    }
}
