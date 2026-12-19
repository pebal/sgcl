//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The io module: what a child process costs. One case per run; prints one
// line, ns per operation, for compare.sh (CASES=io).
//
//   io run sgcl [n]         command("true").run(): posix_spawn and a wait, from a thread
//   io output sgcl [n]      command("echo", "hello").output(): a pipe, a copying task, the text
//   io asyncrun sgcl [n]    run() from a task: the exit waited for on the reactor
//   io parallel sgcl [n]    n run() of "true" at once, 32 in flight
//   io read sgcl [n]        read(4 KB) of a file of 1 MB, from the start again at its end (Go: *os.File.Read)
//   io readvalue sgcl [n]   the same read through an io::reader value of the file (Go: the io.Reader interface)
//   io readbuf sgcl [n]     read(64 bytes) of an io::buffer of 1 MB, from the start again at its end, the refill not timed (Go: bytes.Reader)
//   io readbufvalue sgcl [n] the same through an io::reader value of the buffer (Go: io.Reader, in a function the compiler cannot see through)
//   io readall sgcl [n]     read_all of an io::buffer of 1 MB through an io::reader (Go: io.ReadAll)
//   io copybuf sgcl [n]     io::copy of an io::buffer of 1 MB into io::discard (Go: io.Copy into io.Discard)
//   io copyfile sgcl [n]    io::copy of a file of 1 MB into /dev/null (Go: io.Copy)
//   io writetext sgcl [n]   write of a 24-byte literal to an io::buffer through an io::writer, cleared every 64 KB (Go: io.WriteString)
//   io write sgcl [n]       write(4 KB) to a file, from the start again every 1 MB
//   io nullwrite64k sgcl [n] write(64 KB) to /dev/null: a call, its count capped (DESIGN 840) (Go: *os.File.Write)
//   io nullwrite64 sgcl [n]  write(64 bytes) to /dev/null (Go: *os.File.Write)
//   io copy sgcl [n]        io::copy of a file of 1 MB into another
//   io readfile sgcl [n]    io::read_file of a file of 4 KB: the open, the read, the close (Go: os.ReadFile)
//   io lines sgcl [n]       the lines of a file (100 k of ~40 bytes) through a buffered_reader, per line
//   io byte sgcl [n]        read_byte() of a buffered_reader over a file of 1 MB
//   io buf sgcl [n]         write(1 byte) to an io::buffer, cleared every 4 KB
//   io bufw sgcl [n]        write(16 bytes) to a buffered_writer over io::discard
//   io bufwnew sgcl [n]     a buffered_writer over io::discard made, given 64 writes of 16 bytes and closed, per writer (no Go side)
//   io bufwletgo sgcl [n]   a buffered_writer over io::discard made, given 4 writes of 16 bytes and let go of unclosed: its block waits for its sweep (DESIGN 1419), per writer (no Go side);
//                           both: with SGCL_BENCH_GC=1 a line of the collector's cycles follows
//   io globmatch sgcl [n]   glob_pattern("*/[a-m]*_test.go").match of 1000 paths in turn (Go: filepath.Match)
//   io globwalk sgcl [n]    io::glob("<tree>/*/*/*.txt") over 20 x 20 directories of 15 files, 4000 found (Go: filepath.Glob)
//   io globstar sgcl [n]    io::glob("<tree>/**/*.txt") over the same tree (Go has no `**`: Python's glob is the reference)
//   io globmatchstar sgcl [n] glob_pattern("**/[a-m]*_test.go").match of globmatch's paths in turn (the search over `**`)
//   io walkdir sgcl [n]     walk_dir over globwalk's tree, every entry counted: 6420 (Go: filepath.WalkDir)
//   io pathglob sgcl [n]    path::glob("<tree>/*/*/*.txt") over the same tree, 4000 found (Go: filepath.Glob)
//   io watch sgcl [n]       io::watch of a directory, coalescing off: from a file written to its event received (no Go side: none in its standard library)
//   io watchrate sgcl [n]   io::watch of a directory of 1000 files, coalescing off: the 1000 written in turn and every one's event received, per event (no Go side)
//   io textwake sgcl [n]    watch_text_files of a directory of 10 files: a file saved (written beside, renamed over it) to the version holding it, per save; the wakes by a kqueue note and FSEvents' batches printed (no Go side)
//   io textwake1000 sgcl [n] the same over a directory of 1000 files: the reading and the notes' refresh of 1000 entries in each save (no Go side)
//   io watchstart sgcl [n]  io::watch of a directory of 50 000 files started, stopped, its channel's end received (the start's listing; no Go side)
//   io followstart sgcl [n] io::follow of a log among 50 000 files started and closed (its watch keeps no listing; no Go side)
//   io followwake sgcl [n]  a follower's blocking read waiting at the end of its file: from an append of one byte (200 us after the previous read, the reader in its wait) to the read returning it, per append; the reads past 500 ms printed (a wake left to the 1 s poll; no Go side)
//   io lookupuid sgcl [n]   lookup_user(uid()) (Go: user.LookupId)
//   io lookupname sgcl [n]  lookup_user(name) (Go: user.Lookup)
//   io groupids sgcl [n]    group_ids(user) (Go: User.GroupIds)
//   io atomicwrite sgcl [n] write_file(4 KB, {.atomic = true}) (Go: CreateTemp, Write, Sync, Rename, the directory's Sync)
//   io plainwrite sgcl [n]  write_file(4 KB) (Go: os.WriteFile)
//   io tempfile sgcl [n]    temp_file(dir, "t-*.tmp"), closed and removed (Go: os.CreateTemp, Close, Remove)
//   io copydir sgcl [n]     copy_dir of 10 directories of 20 files of 4 KB to a new path (Go: os.CopyFS)
//   io copydirwalk sgcl [n] the same into a directory that exists, made before the clock starts: the walk, no clone
//   io removeall sgcl [n]   remove_all of copydir's tree (10 directories of 20 files), the making of it not timed (Go: os.RemoveAll)
//   io diskusage sgcl [n]   disk_usage("/") (Go: syscall.Statfs)
//   io datadir sgcl [n]     data_dir() (Go: os.UserConfigDir)
//   io cores sgcl [n]       logical_cores() (Go: runtime.NumCPU)
//   io fsmemread sgcl [n]   io::fs of memory_fs, read_file of 4 KB (Go: testing/fstest.MapFS)
//   io fsdirread sgcl [n]   io::fs of dir_fs, read_file of 4 KB (Go: os.DirFS, fs.ReadFile)
//   io fsmemstat sgcl [n]   io::fs of memory_fs, stat("css/site.css"), the name a literal (Go: fs.Stat over testing/fstest.MapFS)
//   io fsmemstatkept sgcl [n] the same name kept in a string made once (Go: fs.Stat)
//   io fsdirstat sgcl [n]   io::fs of dir_fs, stat("css/site.css"), the name a literal (Go: fs.Stat over os.DirFS)
//   io fsdirstatkept sgcl [n] the same name kept in a string made once (Go: fs.Stat)
//   io fsmemreadkept sgcl [n] fsmemread with the name kept in a string made once (Go: fs.ReadFile)
//   io fsdirreadkept sgcl [n] fsdirread with the name kept in a string made once (Go: fs.ReadFile)
//   io fsdiropenkept sgcl [n] io::fs of dir_fs, open of a kept name and the reader closed (Go: os.DirFS's Open, Close)
//   io lineedit sgcl [n]    line_editor's machine, a completion set: a character typed and deleted in the middle of a line of 1000
//   io lineeditnc sgcl [n]  the same without a completion
//   io linetab sgcl [n]     a character typed at the end of a line of 1000, a Tab (a completion finding nothing), the character deleted
//   io pathext sgcl [n]     path::ext("logs/2026/app.tar.gz"), the path a literal (Go: filepath.Ext)
//   io pathextkept sgcl [n] the same path kept in a string made once (Go: filepath.Ext)
//   io pathextlong sgcl [n] path::ext of a path of 300 bytes given as a const char* (Go: filepath.Ext)
//   io exists sgcl [n]      exists("/usr"), the path a literal (Go: os.Stat)
//   io existskept sgcl [n]  the same path kept in a string made once (Go: os.Stat)
//   io existslong sgcl [n]  exists of "/usr" written as 302 bytes ("/." x 149 then "/usr"), a const char* (Go: os.Stat)
//   io pathextslice sgcl [n] path::ext of a piece of a kept string, the slice form (Go: filepath.Ext)
//   io join2 sgcl [n]       path::join of two kept strings (Go: filepath.Join)
//   io join5 sgcl [n]       path::join of five kept strings (Go: filepath.Join)
//   io readdir sgcl [n]     read_dir of a directory of 20 files, its path a kept string (Go: os.ReadDir)
//   io statkept sgcl [n]    stat("/usr/bin") of a kept string, file_info's name its last element (Go: os.Stat)
//   io getenv sgcl [n]      io::getenv of a set variable by a name of 15 bytes (no Go pair: the change measured is a scan of the name)
//   io getenvlong sgcl [n]  the same by a name of 64 bytes
//   io envint sgcl [n]      io::env(name, 8080) of a variable holding 9090, a name of 15 bytes
//   io envintlong sgcl [n]  the same by a name of 64 bytes
// (the line editor's cases use one completion written for either type of
// its line, so that one source builds before and after DESIGN 594)
// The file cases are written so that one source builds before and after
// the io handles (an A/B of the same code): the free functions of io and
// a helper that reaches the file through either shape of io::open's value.
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <src/io/watch_snapshot.h>   // watch_note_wakes, watch_deliveries: which side woke the watch (textwake)

using namespace sgcl::async;

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    sgcl::async::task<long> async_runs(long n) {
        long ok = 0;
        for (long i = 0; i < n; ++i) {
            sgcl::io::command c("true");
            ok += (bool)co_await c.async_run();
        }
        co_return ok;
    }

    sgcl::async::task<long> parallel_runs(long n, long width) {
        long ok = 0;
        for (long done = 0; done < n; done += width) {
            sgcl::vector<sgcl::async::task<sgcl::expected<void, sgcl::io::error>>> batch;
            sgcl::vector<sgcl::io::command> commands;
            for (long i = 0; i < width && done + i < n; ++i) {
                commands.push_back(sgcl::io::command("true"));
            }
            for (auto& c : commands) {
                batch.push_back(sgcl::async::spawn(c.async_run()));
            }
            for (auto& t : batch) {
                ok += (bool)co_await t;
            }
        }
        co_return ok;
    }

    // The next event of a watch, waited for until `deadline` as follow
    // waits (a select of the receive and the time left): false when the
    // channel closed, or when the time ran out (`late` set), so that a case
    // whose event never comes fails at its deadline instead of waiting for
    // good (RULES 8)
    bool next_event(sgcl::async::channel<sgcl::io::watch_event>& changes, bench::Clock::time_point deadline,
                    sgcl::io::watch_event& out, bool& late) {
        const auto now = bench::Clock::now();
        late = now >= deadline;
        if (late) {
            return false;
        }
        bool got = false;
        auto left = sgcl::duration(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now));
        (void)sgcl::async::select(changes.on_receive([&](sgcl::optional<sgcl::io::watch_event> e) {
                                      if (e) {
                                          out = std::move(*e);
                                          got = true;
                                      }
                                  }),
                                  sgcl::async::timeout(left, [&] { late = true; }))
            .wait();
        return got;
    }

    // The file behind io::open's value: a tracked_ptr to it before the
    // handles, the handle itself after
    template<class F>
    decltype(auto) file_of(F& f) {
        if constexpr (requires { f->fd(); }) {
            return *f;
        } else {
            return (f);
        }
    }

    std::string temp_path(const char* what) {
        const char* t = std::getenv("TMPDIR");
        std::string dir = t && *t ? t : "/tmp";
        if (dir.back() != '/') {
            dir += '/';
        }
        return dir + "sgcl_bench_io_" + what + "_" + std::to_string(::getpid());
    }

    void make_file(const std::string& path, size_t size) {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        std::string block(4096, 'x');
        for (size_t done = 0; done < size; done += block.size()) {
            std::fwrite(block.data(), 1, block.size(), f);
        }
        std::fclose(f);
    }

    void make_lines(const std::string& path, long lines) {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        for (long i = 0; i < lines; ++i) {
            std::fprintf(f, "line %08ld of the benchmark's text file\n", i);
        }
        std::fclose(f);
    }

    // The paths globmatch matches: a third of them match
    std::vector<std::string> glob_paths() {
        std::vector<std::string> out;
        for (int i = 0; i < 1000; ++i) {
            char b[64];
            std::snprintf(b, sizeof b, "pkg%03d/%c%s%d%s", i % 37, char('a' + i % 26), "name", i, i % 3 == 0 ? "_test.go" : ".go");
            out.push_back(b);
        }
        return out;
    }

    // The tree of globwalk and globstar: d00..d19/s00..s19/f00..f09.txt and
    // g00..g04.dat
    std::string glob_tree() {
        std::string root = temp_path("glob");
        for (int d = 0; d < 20; ++d) {
            for (int s = 0; s < 20; ++s) {
                char dir[64];
                std::snprintf(dir, sizeof dir, "/d%02d/s%02d", d, s);
                std::string path = root + dir;
                (void)sgcl::io::mkdir_all(sgcl::string(path));
                for (int f = 0; f < 15; ++f) {
                    char name[32];
                    std::snprintf(name, sizeof name, f < 10 ? "/f%02d.txt" : "/g%02d.dat", f);
                    std::FILE* file = std::fopen((path + name).c_str(), "wb");
                    std::fclose(file);
                }
            }
        }
        return root;
    }

    // n operations of the keys `op` on a line of 1000 characters, the
    // cursor `back` characters from its end; ns per operation
    long line_editing(const std::string& what, long n, const char* op, int back, bool completion) {
        size_t tabs = 0;
        sgcl::io::line_editor_options o;
        if (completion) {
            o.complete = [&tabs](const auto&, size_t) {
                ++tabs;
                return sgcl::vector<sgcl::string>();
            };
        }
        sgcl::io::detail::LineEditing editing("> ", 80, nullptr, &o.complete, &o.width);
        std::string screen = editing.start();
        for (int i = 0; i < 1000; ++i) {
            screen.clear();
            editing.feed('a', screen);
        }
        for (int i = 0; i < back; ++i) {
            screen.clear();
            editing.feed(0x02, screen);   // ^B
        }
        const std::string keys = op;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            for (unsigned char b : keys) {
                screen.clear();
                editing.feed(b, screen);
            }
        }
        const double wall = bench::seconds_since(t0);
        std::printf("io %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what.c_str(), wall * 1e9 / n, n / wall, wall, bench::cpu_seconds());
        return editing.cursor() == 1000 - size_t(back) && (!completion || tabs == size_t(n) * size_t(keys.find('\t') != std::string::npos)) ? n : 0;
    }

    void report(const char* what, double wall, long ops) {
        std::printf("io %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }
}

namespace {
    // A directory of its own under TMPDIR for a case, removed first
    std::string scratch(const std::string& name) {
        const char* t = std::getenv("TMPDIR");
        std::string root = std::string(t && *t ? t : "/tmp") + "/sgcl_bench_io_" + name + "_" + std::to_string(::getpid());
        (void)sgcl::io::remove_all(sgcl::string(root));
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        return root;
    }

    // The tree copydir copies: 10 directories of 20 files of 4 KB (Go's the same)
    void copy_tree(const sgcl::string& root) {
        sgcl::vector<sgcl::byte> data(4096);
        for (int i = 0; i < 4096; ++i) {
            data[i] = sgcl::byte(i);
        }
        for (int d = 0; d < 10; ++d) {
            char dir[32];
            std::snprintf(dir, sizeof dir, "/d%02d", d);
            sgcl::string path(root.str() + dir);
            (void)sgcl::io::mkdir_all(path);
            for (int f = 0; f < 20; ++f) {
                char file[32];
                std::snprintf(file, sizeof file, "/f%02d.bin", f);
                (void)sgcl::io::write_file(sgcl::string(path.str() + file), data, sgcl::io::permissions(0644));
            }
        }
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "sgcl") {
        std::fprintf(stderr, "usage: io <run|output|asyncrun|parallel|read|write|nullwrite64k|nullwrite64|readfile|copy|lines|byte|buf|bufw|bufwnew|bufwletgo|globmatch|globwalk|globstar|globmatchstar|walkdir|pathglob|watch|watchrate|textwake|textwake1000|watchstart|followstart|followwake|lookupuid|lookupname|groupids|atomicwrite|plainwrite|tempfile|copydir|copydirwalk|removeall|diskusage|datadir|cores|fsmemread|fsdirread|fsmemstat|fsmemstatkept|fsdirstat|fsdirstatkept|fsmemreadkept|fsdirreadkept|fsdiropenkept|lineedit|lineeditnc|linetab|pathext|pathextkept|pathextlong|pathextslice|join2|join5|readdir|statkept|exists|existskept|existslong|parsefloat|getenv|getenvlong|envint|envintlong> sgcl [n]\n");
        return 2;
    }
    std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    long ok = 0;
    if (what == "run") {
        n = n ? n : 1000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::io::command c("true");
            ok += (bool)c.run();
        }
        report("run", bench::seconds_since(t0), n);
    } else if (what == "output") {
        n = n ? n : 1000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::io::command c("echo", "hello");
            auto out = c.output();
            ok += out && out->size() == 6;
        }
        report("output", bench::seconds_since(t0), n);
    } else if (what == "asyncrun") {
        n = n ? n : 1000;
        auto t0 = bench::Clock::now();
        ok = sgcl::async::spawn(async_runs(n)).wait();
        report("asyncrun", bench::seconds_since(t0), n);
    } else if (what == "parallel") {
        n = n ? n : 2000;
        auto t0 = bench::Clock::now();
        ok = sgcl::async::spawn(parallel_runs(n, 32)).wait();
        report("parallel", bench::seconds_since(t0), n);
    } else if (what == "read") {
        n = n ? n : 2500000;
        auto path = temp_path("read");
        make_file(path, 1 << 20);
        auto f = sgcl::io::open(sgcl::string(path.c_str()));
        auto& file = file_of(*f);
        sgcl::vector<std::byte> block(4096);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = file.read(block);
            if (r && *r == 0) {
                (void)file.seek(0);
                r = file.read(block);
            }
            ok += r && *r == 4096;
        }
        report("read", bench::seconds_since(t0), n);
        (void)file.close();
        std::remove(path.c_str());
    } else if (what == "readvalue") {
        n = n ? n : 2500000;
        auto path = temp_path("readvalue");
        make_file(path, 1 << 20);
        auto f = sgcl::io::open(sgcl::string(path.c_str()));
        auto& file = file_of(*f);
        sgcl::io::reader value(file);
        sgcl::vector<std::byte> block(4096);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = value.read(block);
            if (r && *r == 0) {
                (void)file.seek(0);
                r = value.read(block);
            }
            ok += r && *r == 4096;
        }
        report("readvalue", bench::seconds_since(t0), n);
        (void)file.close();
        std::remove(path.c_str());
    } else if (what == "readbuf" || what == "readbufvalue") {
        n = n ? n : 20000000;
        const bool through_value = what == "readbufvalue";
        sgcl::string megabyte(std::string(1 << 20, 'x'));
        sgcl::io::buffer b(megabyte);
        sgcl::io::reader value(b);
        sgcl::vector<std::byte> block(64);
        // the reads timed, the refill not: an io::buffer consumes what it
        // reads (Go's bytes.Buffer), so its way back to the start is a copy
        // of the megabyte, which bytes.Reader's Reset does not make (about
        // 1.2 ns a read of 64 bytes when it was timed); Go's side times the
        // same reads alone
        double wall = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = through_value ? value.read(block) : b.read(block);
            if (r && *r < 64) [[unlikely]] {
                wall += bench::seconds_since(t0);
                b.clear();
                (void)b.write(megabyte);
                t0 = bench::Clock::now();
            }
            ok += r && *r == 64;
        }
        wall += bench::seconds_since(t0);
        report(what == "readbuf" ? "readbuf" : "readbufvalue", wall, n);
    } else if (what == "readall") {
        n = n ? n : 2000;
        sgcl::string megabyte(std::string(1 << 20, 'x'));
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::io::buffer b(megabyte);
            auto r = sgcl::io::read_all(b);
            ok += r && r->size() == (1 << 20);
        }
        report("readall", bench::seconds_since(t0), n);
    } else if (what == "copybuf") {
        n = n ? n : 20000;
        sgcl::string megabyte(std::string(1 << 20, 'x'));
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::io::buffer b(megabyte);
            auto r = sgcl::io::copy(sgcl::io::discard, b);
            ok += r && *r == (1 << 20);
        }
        report("copybuf", bench::seconds_since(t0), n);
    } else if (what == "copyfile") {
        n = n ? n : 5000;
        auto path = temp_path("copyfile");
        make_file(path, 1 << 20);
        auto f = sgcl::io::open(sgcl::string(path.c_str()));
        auto& file = file_of(*f);
        auto null = sgcl::io::open(sgcl::string("/dev/null"), sgcl::io::open_flags::write);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            (void)file.seek(0);
            auto r = sgcl::io::copy(*null, file);
            ok += r && *r == (1 << 20);
        }
        report("copyfile", bench::seconds_since(t0), n);
        (void)file.close();
        (void)null->close();
        std::remove(path.c_str());
    } else if (what == "writetext") {
        n = n ? n : 20000000;
        sgcl::io::buffer b;
        sgcl::io::writer w(b);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = w.write("a literal of some length");
            ok += r && *r == 24;
            if (b.size() > (1 << 16)) {
                b.clear();
            }
        }
        report("writetext", bench::seconds_since(t0), n);
    } else if (what == "write") {
        n = n ? n : 2000000;
        auto path = temp_path("write");
        auto f = sgcl::io::create(sgcl::string(path.c_str()));
        auto& file = file_of(*f);
        sgcl::vector<std::byte> block(4096);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            if (i % 256 == 0) {
                (void)file.seek(0);
            }
            auto r = file.write(block);
            ok += r && *r == 4096;
        }
        report("write", bench::seconds_since(t0), n);
        (void)file.close();
        std::remove(path.c_str());
    } else if (what == "nullwrite64k" || what == "nullwrite64") {
        const bool large = what == "nullwrite64k";
        n = n ? n : large ? 2000000 : 4000000;
        auto null = sgcl::io::open(sgcl::string("/dev/null"), sgcl::io::open_flags::write);
        auto& file = file_of(*null);
        const size_t size = large ? 65536 : 64;
        sgcl::vector<std::byte> block(size);
        for (long i = 0; i < 1000; ++i) {
            (void)file.write(block);   // warmed up
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = file.write(block);
            ok += r && *r == size;
        }
        report(large ? "nullwrite64k" : "nullwrite64", bench::seconds_since(t0), n);
        (void)file.close();
    } else if (what == "readfile") {
        n = n ? n : 100000;
        auto path = temp_path("readfile");
        make_file(path, 4096);
        sgcl::string p(path.c_str());
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = sgcl::io::read_file(p);
            ok += r && r->size() == 4096;
        }
        report("readfile", bench::seconds_since(t0), n);
        std::remove(path.c_str());
    } else if (what == "copy") {
        n = n ? n : 15000;
        auto from = temp_path("copy_from"), to = temp_path("copy_to");
        make_file(from, 1 << 20);
        auto f = sgcl::io::open(sgcl::string(from.c_str()));
        auto g = sgcl::io::create(sgcl::string(to.c_str()));
        auto& source = file_of(*f);
        auto& target = file_of(*g);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            (void)source.seek(0);
            (void)target.seek(0);
            auto r = sgcl::io::copy(*g, *f);
            ok += r && *r == (1 << 20);
        }
        report("copy", bench::seconds_since(t0), n);
        (void)source.close();
        (void)target.close();
        std::remove(from.c_str());
        std::remove(to.c_str());
    } else if (what == "lines") {
        n = n ? n : 40000000;
        long per_file = 100000;
        auto path = temp_path("lines");
        make_lines(path, per_file);
        auto f = sgcl::io::open(sgcl::string(path.c_str()));
        auto& file = file_of(*f);
        long seen = 0;
        auto t0 = bench::Clock::now();
        while (seen < n) {
            (void)file.seek(0);
            sgcl::io::buffered_reader in{sgcl::io::reader(*f)};
            for (auto line : in.lines()) {
                seen += line.size() > 0;
            }
        }
        report("lines", bench::seconds_since(t0), seen);
        ok = n;
        (void)file.close();
        std::remove(path.c_str());
    } else if (what == "byte") {
        n = n ? n : 600000000;
        auto path = temp_path("byte");
        make_file(path, 1 << 20);
        auto f = sgcl::io::open(sgcl::string(path.c_str()));
        auto& file = file_of(*f);
        long done = 0;
        auto t0 = bench::Clock::now();
        while (done < n) {
            (void)file.seek(0);
            sgcl::io::buffered_reader in{sgcl::io::reader(*f)};
            for (;;) {
                auto b = in.read_byte();
                if (!b || !*b) {
                    break;
                }
                ++done;
            }
        }
        report("byte", bench::seconds_since(t0), done);
        ok = n;
        (void)file.close();
        std::remove(path.c_str());
    } else if (what == "buf") {
        n = n ? n : 300000000;
        sgcl::io::buffer out;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            if ((i & 4095) == 0) {
                out.clear();
            }
            ok += (bool)out.write(std::byte(i));
        }
        report("buf", bench::seconds_since(t0), n);
    } else if (what == "bufw") {
        n = n ? n : 300000000;
        sgcl::io::buffered_writer out{sgcl::io::writer(sgcl::io::discard)};
        std::byte chunk[16] = {};
        sgcl::span<const std::byte> data(chunk, 16);   // the caller's memory: a sync write keeps nothing (DESIGN 833)
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok += (bool)out.write(data);
        }
        (void)out.flush();
        report("bufw", bench::seconds_since(t0), n);
    } else if (what == "bufwnew" || what == "bufwletgo") {
        n = n ? n : 2000000;
        const bool close = what == "bufwnew";
        std::byte chunk[16] = {};
        sgcl::span<const std::byte> data(chunk, 16);
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::io::buffered_writer out{sgcl::io::writer(sgcl::io::discard)};
            bool good = true;   // a writer counts once, every write (and its close) done
            for (int k = 0; k < (close ? 64 : 4); ++k) {
                good &= (bool)out.write(data);
            }
            if (close) {
                good &= (bool)out.close();
            }
            ok += good;
        }
        report(close ? "bufwnew" : "bufwletgo", bench::seconds_since(t0), n);
        gc.print(close ? "bufwnew" : "bufwletgo", double(n));
    } else if (what == "globmatch") {
        n = n ? n : 20000000;
        auto paths = glob_paths();
        sgcl::vector<sgcl::string> names;
        for (auto& p : paths) {
            names.push_back(sgcl::string(p));
        }
        sgcl::io::glob_pattern pattern(sgcl::string("*/[a-m]*_test.go"));
        long matched = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            matched += pattern.match(names[size_t(i % 1000)]);
        }
        report("globmatch", bench::seconds_since(t0), n);
        ok = matched > 0 ? n : 0;
    } else if (what == "globwalk" || what == "globstar") {
        n = n ? n : 200;
        std::string root = glob_tree();
        sgcl::string pattern(root + (what == "globwalk" ? "/*/*/*.txt" : "/**/*.txt"));
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = sgcl::io::glob(pattern);
            ok += r && r->size() == 4000;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "globmatchstar") {
        n = n ? n : 20000000;
        auto paths = glob_paths();
        sgcl::vector<sgcl::string> names;
        for (auto& p : paths) {
            names.push_back(sgcl::string(p));
        }
        sgcl::io::glob_pattern pattern(sgcl::string("**/[a-m]*_test.go"));
        long matched = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            matched += pattern.match(names[size_t(i % 1000)]);
        }
        report("globmatchstar", bench::seconds_since(t0), n);
        ok = matched > 0 ? n : 0;
    } else if (what == "walkdir") {
        n = n ? n : 200;
        std::string root = glob_tree();
        sgcl::string top(root);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            long entries = 0;
            auto r = sgcl::io::walk_dir(top, [&](const sgcl::io::directory_entry&, const sgcl::optional<sgcl::io::error>&) {
                ++entries;
                return sgcl::io::walk_action::next;
            });
            ok += r && entries == 20 + 400 + 6000;
        }
        report("walkdir", bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(top);
    } else if (what == "pathglob") {
        n = n ? n : 200;
        std::string root = glob_tree();
        sgcl::string pattern(root + "/*/*/*.txt");
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = sgcl::io::path::glob(pattern);
            ok += r && r->size() == 4000;
        }
        report("pathglob", bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "watch") {
        n = n ? n : 200;
        std::string root = temp_path("watch");
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        sgcl::async::stop_source stop;
        auto changes = sgcl::io::watch(sgcl::string(root), {.coalesce = sgcl::duration::zero()}, stop.token()).value();
        // each file's event waited for 60 s at most: past it the case fails
        // with its message instead of waiting for good
        double total = 0;
        bool failed = false;
        for (long i = 0; i < n && !failed; ++i) {
            std::string name = root + "/f" + std::to_string(i);
            auto t0 = bench::Clock::now();
            const auto deadline = t0 + std::chrono::seconds(60);
            (void)sgcl::io::write_file(sgcl::string(name), "x");
            for (;;) {
                sgcl::io::watch_event e;
                bool late = false;
                if (!next_event(changes, deadline, e, late)) {
                    failed = true;
                    break;
                }
                if (e.path.as_string_view() == name) {
                    ++ok;
                    break;
                }
            }
            total += bench::seconds_since(t0);
        }
        if (failed) {
            std::fprintf(stderr, "io watch: a file's event did not come within 60 s (or the watch ended)\n");
        } else {
            report("watch", total, n);
        }
        stop.request_stop();
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "watchrate") {
        // n rounds of the 1000 files written in turn, each round until
        // every file's event came, the round's 60 s the deadline of every
        // wait in it (a failure with the case's message, not a wait for
        // good); per event of a file
        n = n ? n : 20;
        constexpr int Files = 1000;
        std::string root = temp_path("watchrate");
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        std::vector<std::string> names;
        for (int i = 0; i < Files; ++i) {
            names.push_back(root + "/f" + std::to_string(1000 + i));
            (void)sgcl::io::write_file(sgcl::string(names.back()), "");
        }
        sgcl::async::stop_source stop;
        auto changes = sgcl::io::watch(sgcl::string(root), {.coalesce = sgcl::duration::zero()}, stop.token()).value();
        const size_t prefix = root.size() + 2;   // "/f"
        double total = 0;
        bool failed = false;
        {
            // the files' making may still come as events (the daemon's "now"
            // trails the kernel): a marker written after the start, its event
            // waited for, comes after them, so no round counts them
            const std::string marker = root + "/marker";
            (void)sgcl::io::write_file(sgcl::string(marker), "m");
            const auto deadline = bench::Clock::now() + std::chrono::seconds(60);
            for (;;) {
                sgcl::io::watch_event e;
                bool late = false;
                if (!next_event(changes, deadline, e, late)) {
                    failed = true;
                    break;
                }
                if (e.path.as_string_view() == marker) {
                    break;
                }
            }
        }
        for (long r = 0; r < n && !failed; ++r) {
            std::vector<char> seen(Files, 0);
            int left = Files;
            auto t0 = bench::Clock::now();
            const auto deadline = t0 + std::chrono::seconds(60);
            for (int i = 0; i < Files; ++i) {
                (void)sgcl::io::write_file(sgcl::string(names[size_t(i)]), "x");
            }
            while (left > 0) {
                sgcl::io::watch_event e;
                bool late = false;
                if (!next_event(changes, deadline, e, late)) {
                    failed = true;
                    break;
                }
                std::string_view p = e.path.as_string_view();
                if (p.size() == prefix + 4 && p.compare(0, prefix - 2, root) == 0) {
                    const int k = std::atoi(std::string(p.substr(prefix)).c_str()) - 1000;
                    if (k >= 0 && k < Files && !seen[size_t(k)]) {
                        seen[size_t(k)] = 1;
                        --left;
                    }
                }
            }
            total += bench::seconds_since(t0);
        }
        if (failed) {
            std::fprintf(stderr, "io watchrate: a round's events did not all come within 60 s (or the watch ended)\n");
        } else {
            ok = n;
            report("watchrate", total, n * Files);
        }
        stop.request_stop();
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "textwake" || what == "textwake1000") {
        // a save (beside, renamed over) to the version that holds it, each
        // wait a select of the version's change and the time left of a 60 s
        // deadline (a case whose version never comes fails with its message)
        n = n ? n : 50;
        const int files = what == "textwake" ? 10 : 1000;
        std::string root = temp_path(what == "textwake" ? "textwake" : "textwake1000");
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        for (int i = 0; i < files; ++i) {
            (void)sgcl::io::write_file(sgcl::string(root + "/f" + std::to_string(1000 + i) + ".txt"), "0");
        }
        sgcl::async::stop_source stop;
        auto w = sgcl::io::watch_text_files(sgcl::string(root), sgcl::string("*.txt"), {.coalesce = sgcl::duration(std::chrono::milliseconds(20))}, stop.token()).value();
        auto rx = w.subscribe();
        const uint64_t notes0 = sgcl::io::detail::watch_note_wakes.load();
        const uint64_t batches0 = sgcl::io::detail::watch_deliveries.load();
        const std::string target = root + "/f1000.txt";
        const std::string part = root + "/.f1000.part";
        const sgcl::string key("f1000.txt");
        double total = 0;
        bool failed = false;
        for (long i = 0; i < n && !failed; ++i) {
            const sgcl::string text(std::to_string(i + 1));
            auto t0 = bench::Clock::now();
            const auto deadline = t0 + std::chrono::seconds(60);
            (void)sgcl::io::write_file(sgcl::string(part), text);
            (void)std::rename(part.c_str(), target.c_str());
            for (;;) {
                auto v = rx.load();
                auto it = v->find(key);
                if (it != v->end() && it->second == text) {
                    ++ok;
                    break;
                }
                const auto now = bench::Clock::now();
                if (now >= deadline) {
                    failed = true;
                    break;
                }
                bool late = false;
                (void)sgcl::async::select(rx.on_changed([] {}),
                                          sgcl::async::timeout(sgcl::duration(std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - now)), [&] { late = true; }))
                    .wait();
            }
            total += bench::seconds_since(t0);
        }
        if (failed) {
            std::fprintf(stderr, "io %s: a save's version did not come within 60 s\n", what.c_str());
        } else {
            report(what.c_str(), total, n);
            std::printf("io %s notes=%llu fsevents=%llu\n", what.c_str(), (unsigned long long)(sgcl::io::detail::watch_note_wakes.load() - notes0),
                        (unsigned long long)(sgcl::io::detail::watch_deliveries.load() - batches0));
        }
        stop.request_stop();
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "watchstart") {
        n = n ? n : 20;
        std::string root = temp_path("watchstart");
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        for (int i = 0; i < 50000; ++i) {
            (void)sgcl::io::write_file(sgcl::string(root + "/f-" + std::to_string(i)), "");
        }
        double total = 0;
        for (long i = 0; i < n; ++i) {
            auto t0 = bench::Clock::now();
            sgcl::async::stop_source stop;
            auto changes = sgcl::io::watch(sgcl::string(root), {}, stop.token()).value();
            stop.request_stop();
            while (changes.receive().wait()) {
            }
            total += bench::seconds_since(t0);
            ++ok;
        }
        report("watchstart", total, n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "followstart") {
        n = n ? n : 20;
        std::string root = temp_path("followstart");
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        for (int i = 0; i < 50000; ++i) {
            (void)sgcl::io::write_file(sgcl::string(root + "/f-" + std::to_string(i)), "");
        }
        (void)sgcl::io::write_file(sgcl::string(root + "/app.log"), "x\n");
        double total = 0;
        for (long i = 0; i < n; ++i) {
            auto t0 = bench::Clock::now();
            auto f = sgcl::io::follow(sgcl::string(root + "/app.log")).value();
            f.close();
            total += bench::seconds_since(t0);
            ++ok;
        }
        report("followstart", total, n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "followwake") {
        // the writer appends one byte 200 us after the reader got the
        // previous one, so the read waits; the time from the append to the
        // read returning it, summed; the default poll (1 s) bounds a wake
        // the note missed, counted as slow
        n = n ? n : 2000;
        std::string root = temp_path("followwake");
        (void)sgcl::io::mkdir_all(sgcl::string(root));
        const std::string log = root + "/app.log";
        (void)sgcl::io::write_file(sgcl::string(log), "");
        auto f = sgcl::io::follow(sgcl::string(log)).value();
        std::atomic<long> consumed{0};
        std::atomic<int64_t> written_at{0};
        std::thread writer([&] {
            const int fd = ::open(log.c_str(), O_WRONLY | O_APPEND);
            for (long i = 0; i < n && fd >= 0; ++i) {
                while (consumed.load() < i) {
                    std::this_thread::yield();
                }
                std::this_thread::sleep_for(std::chrono::microseconds(200));
                written_at = std::chrono::duration_cast<std::chrono::nanoseconds>(bench::Clock::now().time_since_epoch()).count();
                if (::write(fd, "x", 1) != 1) {
                    break;
                }
            }
            if (fd >= 0) {
                ::close(fd);
            }
        });
        double total = 0;
        long slow = 0;
        sgcl::byte b[16];
        for (long got = 0; got < n;) {
            auto r = f.read(b);
            if (!r || *r == 0) {
                break;
            }
            const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(bench::Clock::now().time_since_epoch()).count();
            const double took = double(now - written_at.load()) * 1e-9;
            total += took;
            slow += took > 0.5;
            got += long(*r);
            consumed = got;
            ok += long(*r);
        }
        writer.join();
        f.close();
        if (ok != n) {
            std::fprintf(stderr, "followwake: %ld of %ld bytes read\n", ok, n);
        }
        report("followwake", total, n);
        std::printf("io followwake slow=%ld\n", slow);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "lookupuid" || what == "lookupname") {
        n = n ? n : 100000;
        const uint32_t me = sgcl::io::uid();
        const sgcl::string name = sgcl::io::lookup_user(me).value().name;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto u = what == "lookupuid" ? sgcl::io::lookup_user(me) : sgcl::io::lookup_user(name);
            ok += u && u->uid == me;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else if (what == "groupids") {
        n = n ? n : 20000;
        const sgcl::io::user me = sgcl::io::lookup_user(sgcl::io::uid()).value();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto g = sgcl::io::group_ids(me);
            ok += g && !g->empty();
        }
        report("groupids", bench::seconds_since(t0), n);
    } else if (what == "atomicwrite" || what == "plainwrite") {
        n = n ? n : 200;
        std::string root = scratch(what);
        sgcl::vector<sgcl::byte> data(4096);
        sgcl::string path(root + "/state.json");
        const bool atomic = what == "atomicwrite";
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok += (bool)sgcl::io::write_file(path, data, {.atomic = atomic});
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "tempfile") {
        // temp_file: the pattern checked (DESIGN 1034), a name drawn, the
        // file made exclusive; then closed and removed (no Go side counts
        // the removal apart either)
        n = n ? n : 2000;
        std::string root = scratch(what);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto f = sgcl::io::temp_file(root, "t-*.tmp");
            ok += f && f->close() && sgcl::io::remove(f->path());
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "copydir" || what == "copydirwalk") {
        n = n ? n : 20;
        std::string root = scratch(what);
        sgcl::string src(root + "/src");
        copy_tree(src);
        // copydirwalk's targets made first, untimed: Go's os.CopyFS makes
        // its own, as copy_dir checks one that exists (one call either way)
        for (long i = 0; i < n && what == "copydirwalk"; ++i) {
            (void)sgcl::io::mkdir(sgcl::string(root + "/dst" + std::to_string(i)));
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::string dst(root + "/dst" + std::to_string(i));
            ok += (bool)sgcl::io::copy_dir(src, dst);
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "removeall") {
        n = n ? n : 200;
        std::string root = scratch(what);
        double total = 0;
        for (long i = 0; i < n; ++i) {
            sgcl::string tree(root + "/t" + std::to_string(i));
            copy_tree(tree);
            auto t0 = bench::Clock::now();
            ok += (bool)sgcl::io::remove_all(tree);
            total += bench::seconds_since(t0);
        }
        report("removeall", total, n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "diskusage") {
        n = n ? n : 200000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto d = sgcl::io::disk_usage("/");
            ok += d && d->total > 0;
        }
        report("diskusage", bench::seconds_since(t0), n);
    } else if (what == "datadir") {
        n = n ? n : 1000000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto d = sgcl::io::data_dir();
            ok += d && !d->empty();
        }
        report("datadir", bench::seconds_since(t0), n);
    } else if (what == "fsmemread" || what == "fsdirread") {
        n = n ? n : 200000;
        std::string root = scratch(what);
        sgcl::vector<sgcl::byte> data(4096);
        sgcl::io::fs files = sgcl::io::memory_fs();
        if (what == "fsdirread") {
            (void)sgcl::io::mkdir(sgcl::string(root + "/site"));
            files = sgcl::io::dir_fs(sgcl::string(root + "/site")).value();
        }
        (void)files.mkdir("css");
        (void)files.write_file("css/site.css", data);
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = files.read_file("css/site.css");
            ok += r && r->size() == 4096;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "fsmemstat" || what == "fsmemstatkept" || what == "fsdirstat" || what == "fsdirstatkept" ||
               what == "fsmemreadkept" || what == "fsdirreadkept" || what == "fsdiropenkept") {
        // the name reaches the value (and its table, and the tree) as the
        // program has it: a literal, a string it keeps
        const bool dir = what.rfind("fsdir", 0) == 0;
        const bool stat = what.find("stat") != std::string::npos;
        const bool open = what == "fsdiropenkept";
        const bool kept_name = what.size() > 4 && what.compare(what.size() - 4, 4, "kept") == 0;
        n = n ? n : (stat ? 1000000 : 200000);
        std::string root = scratch(what);
        sgcl::vector<sgcl::byte> data(4096);
        sgcl::io::fs files = sgcl::io::memory_fs();
        if (dir) {
            (void)sgcl::io::mkdir(sgcl::string(root + "/site"));
            files = sgcl::io::dir_fs(sgcl::string(root + "/site")).value();
        }
        (void)files.mkdir("css");
        (void)files.write_file("css/site.css", data);
        const sgcl::string kept("css/site.css");
        for (long i = 0; i < n / 16; ++i) {   // the path warmed up, not counted
            (void)files.stat(kept);
        }
        auto t0 = bench::Clock::now();
        if (open) {
            for (long i = 0; i < n; ++i) {
                auto r = files.open(kept);
                ok += r && r->close();
            }
        } else if (stat && kept_name) {
            for (long i = 0; i < n; ++i) {
                auto r = files.stat(kept);
                ok += r && r->size == 4096;
            }
        } else if (stat) {
            for (long i = 0; i < n; ++i) {
                auto r = files.stat("css/site.css");
                ok += r && r->size == 4096;
            }
        } else {
            for (long i = 0; i < n; ++i) {
                auto r = files.read_file(kept);
                ok += r && r->size() == 4096;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "lineedit" || what == "lineeditnc") {
        n = n ? n : 2000000;
        ok = line_editing(what, n, "b\x7f", 500, what == "lineedit");
    } else if (what == "linetab") {
        n = n ? n : 1000000;
        ok = line_editing(what, n, "x\t\x7f", 0, true);
    } else if (what == "pathext" || what == "pathextkept" || what == "pathextlong") {
        // the path's text reaches ext as the program has it: a literal, a
        // string it keeps, a long const char*; ext reads it where it lies
        n = n ? n : 20000000;
        const sgcl::string kept("logs/2026/app.tar.gz");
        std::string long_text;
        for (int i = 0; i < 74; ++i) {
            long_text += "dir/";
        }
        long_text += "f.gz";
        const char* long_path = long_text.c_str();
        for (long i = 0; i < n / 16; ++i) {   // the path warmed up, not counted
            (void)sgcl::io::path::ext(kept);
        }
        auto t0 = bench::Clock::now();
        if (what == "pathext") {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::path::ext("logs/2026/app.tar.gz").size() == 3;
            }
        } else if (what == "pathextkept") {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::path::ext(kept).size() == 3;
            }
        } else {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::path::ext(long_path).size() == 3;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else if (what == "exists" || what == "existskept" || what == "existslong") {
        // a call of the system whose path is copied with a NUL beside it
        n = n ? n : 300000;
        const sgcl::string kept("/usr");
        std::string long_text;
        for (int i = 0; i < 149; ++i) {
            long_text += "/.";
        }
        long_text += "/usr";
        const char* long_path = long_text.c_str();
        for (long i = 0; i < n / 16; ++i) {   // the path warmed up, not counted
            (void)sgcl::io::exists(kept);
        }
        auto t0 = bench::Clock::now();
        if (what == "exists") {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::exists("/usr");
            }
        } else if (what == "existskept") {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::exists(kept);
            }
        } else {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::exists(long_path);
            }
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else if (what == "pathextslice") {
        // a piece of a string the program keeps: the slice form reads it
        // where it lies, the result a piece of the same owner
        n = n ? n : 20000000;
        const sgcl::string whole("/logs/2026/app.tar.gz");
        const sgcl::string_slice piece = whole.substr(1);
        for (long i = 0; i < n / 16; ++i) {   // the path warmed up, not counted
            (void)sgcl::io::path::ext(piece);
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok += sgcl::io::path::ext(piece).size() == 3;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else if (what == "join2" || what == "join5") {
        // path::join of strings the program keeps, two parts and five
        n = n ? n : 5000000;
        const sgcl::string a("usr"), b("local"), c("lib"), d("sgcl"), e("libsgcl.a");
        const bool two = what == "join2";
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            (void)sgcl::io::path::join(a, b);
        }
        auto t0 = bench::Clock::now();
        if (two) {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::path::join(a, b).size() == 9;
            }
        } else {
            for (long i = 0; i < n; ++i) {
                ok += sgcl::io::path::join(a, b, c, d, e).size() == 28;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else if (what == "readdir") {
        // read_dir of a directory of 20 files, its path a kept string
        n = n ? n : 20000;
        std::string root = scratch(what);
        for (int i = 0; i < 20; ++i) {
            make_file(root + "/f" + std::to_string(i), 16);
        }
        const sgcl::string dir(root);
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            (void)sgcl::io::read_dir(dir);
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = sgcl::io::read_dir(dir);
            ok += r && r->size() == 20;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(dir);
    } else if (what == "statkept") {
        // stat of a kept string: the call and file_info's name, the path's
        // last element made a string of its own
        n = n ? n : 300000;
        const sgcl::string kept("/usr/bin");
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            (void)sgcl::io::stat(kept);
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = sgcl::io::stat(kept);
            ok += r && r->name.size() == 3;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else if (what == "openkept") {
        // open and close of a short kept path: the call, its NUL check
        // (DESIGN 997 C2) and the descriptor
        n = n ? n : 300000;
        std::string root = scratch(what);
        const sgcl::string kept(root + "/f");
        (void)sgcl::io::write_file(kept, "x");
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            (void)sgcl::io::open(kept)->close();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto f = sgcl::io::open(kept);
            ok += f && f->close();
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "readtextfiles") {
        // read_text_files over a dir_fs of 1000 files of 64 bytes, every
        // one matching: a listing, and per file a stat, an open, a read
        // into a buffer sized from the stat (DESIGN 997 C1) and the UTF-8
        // check; n readings of the whole tree
        n = n ? n : 200;
        std::string root = scratch(what);
        const std::string text(64, 'x');
        for (int i = 0; i < 1000; ++i) {
            (void)sgcl::io::write_file(root + "/f" + std::to_string(i) + ".txt", text);
        }
        sgcl::io::fs tree = sgcl::io::dir_fs(root).value();
        (void)sgcl::io::read_text_files(tree, "*.txt");   // warmed up, not counted
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = sgcl::io::read_text_files(tree, "*.txt");
            ok += r && r->size() == 1000;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)tree.close();
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "fsfilereadat") {
        // read_at of 4 KB from a file a dir_fs opened (fs::open_file): the
        // pread alone, the file's own descriptor
        n = n ? n : 1000000;
        std::string root = scratch(what);
        (void)sgcl::io::write_file(root + "/f", sgcl::vector<sgcl::byte>(4096));
        sgcl::io::fs tree = sgcl::io::dir_fs(root).value();
        sgcl::io::fs_file f = tree.open_file(sgcl::string("f")).value();
        std::vector<sgcl::byte> buffer(4096);
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            (void)f.read_at(buffer, 0);
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = f.read_at(buffer, 0);
            ok += r && *r == 4096;
        }
        report(what.c_str(), bench::seconds_since(t0), n);
        (void)f.close();
        (void)tree.close();
        (void)sgcl::io::remove_all(sgcl::string(root));
    } else if (what == "parsefloat") {
        // the reading of a float as io::flags takes it (strconv.ParseFloat's
        // syntax): sixteen texts in turn, decimal, hexadecimal, with
        // separators and the special words; Go: strconv.ParseFloat(s, 64)
        n = n ? n : 10000000;
        static const std::string_view texts[16] = {"0.5", "123456", "3.141592653589793", "-2.5e-3", "1_000.25", "6.02214076e23", "0x1.8p1",
                                                   "-0x1p-2", "Inf", "-infinity", "NaN", "0.0001", "42", "1.7976931348623157e308",
                                                   "2.5e-300", "0x_1F.8p-4"};
        double sum = 0;
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            double v;
            (void)sgcl::io::detail::go_parse_float(texts[i & 15], v);
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            double v = 0;
            ok += sgcl::io::detail::go_parse_float(texts[i & 15], v) == sgcl::io::detail::GoNumber::ok;
            sum += v == v ? v : 0;
        }
        report("parsefloat", bench::seconds_since(t0), n);
        if (sum == 1) {
            std::printf("%f\n", sum);
        }
    } else if (what == "cores") {
        n = n ? n : 1000000;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok += sgcl::io::logical_cores() > 0;
        }
        report("cores", bench::seconds_since(t0), n);
    } else if (what == "getenv" || what == "getenvlong" || what == "envint" || what == "envintlong") {
        // a variable read as configuration code reads it: by a short name
        // and by one of 64 bytes, the text (getenv) and an int (env<int>);
        // the variable set first, its value checked
        n = n ? n : 2000000;
        const bool long_name = what.ends_with("long");
        const std::string name = long_name ? std::string("SGCL_BENCH_") + std::string(53, 'X') : std::string("SGCL_BENCH_PORT");
        if (name.size() != (long_name ? 64u : 15u) || ::setenv(name.c_str(), "9090", 1) != 0) {
            std::fprintf(stderr, "the variable %s not set\n", name.c_str());
            return 2;
        }
        const std::string_view view(name);
        const bool text = what.starts_with("getenv");
        for (long i = 0; i < n / 16; ++i) {   // warmed up, not counted
            ok += text ? sgcl::io::getenv(view).has_value() : sgcl::io::env(view, 8080) == 9090;
        }
        ok = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            if (text) {
                auto v = sgcl::io::getenv(view);
                ok += v && v->size() == 4;
            } else {
                ok += sgcl::io::env(view, 8080) == 9090;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), n);
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    return ok == n ? 0 : 1;
}
