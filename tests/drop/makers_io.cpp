//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's makers of io (tests/drop/row.h): files in the row's own
// directory, a pipe with a task reading it, a pseudo-terminal, a library
// loaded, a mapping, a shared memory object, a follower of a file.
#include <tests/drop/makers.h>

#include <sgcl/async/coroutine.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/file.h>
#include <sgcl/io/follow.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/library.h>
#include <sgcl/io/mapping.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/serial.h>
#include <sgcl/io/shared_memory.h>
#include <sgcl/io/terminal.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/io/watch.h>

#include <atomic>
#include <string>

using namespace sgcl;

namespace {
    using back_ptr = tracked_ptr<void>;

    // A read that waits on the reactor until the other end writes or goes
    async::task<> read_until_end(io::file f, back_ptr keep) {
        tracked_ptr buffer = make_tracked<array<byte, 64>>();
        slice<byte> room(buffer, buffer->data(), buffer->size());
        while (true) {
            auto n = co_await f.async_read(room);
            if (!n || *n == 0) {
                break;
            }
        }
        (void)keep;
    }

    std::string a_file(drop::ctx& c, const char* name, size_t size = 4096) {
        const std::string path = c.fix().dir + "/" + name;
        std::string data(size, 'x');
        if (!io::write_file(string(path), string(data))) {
            ADD_FAILURE() << "the row's file " << path << " not written";
        }
        return path;
    }

    std::atomic<unsigned> serial{0};
}

namespace drop_makers {
    // A watch of the row's directory (empty: no event comes, whose timing
    // would move what the case leaves), its channel dropped without close()
    // and without a stop
    void io_watch(drop::ctx& c) {
        auto w = io::watch(string(c.fix().dir));
        ASSERT_TRUE(w) << w.error().message();
        c.keep(*w);
    }

    // The window's sizes of the process's standard output (a terminal or
    // not: the signal's wait is the same), the channel dropped without
    // close() and without a stop
    void io_size_changes(drop::ctx& c) {
        c.keep(io::size_changes());
    }

    // A pipe, both ends kept, a task waiting to read the read end (the
    // reactor's registration). In the cycle case the task's frame holds the
    // program's object, which holds the read end; the write end is left to
    // the maker's frame: a task waiting on the reactor is reachable (as a
    // blocked goroutine is), so a write end only the waiting task's frame
    // reaches would keep it waiting for ever, by the program's design, not
    // the library's. Collected, the write end ends the read; then the cycle
    // is garbage
    void io_file(drop::ctx& c) {
        auto p = io::pipe();
        ASSERT_TRUE(p);
        async::go(read_until_end(p->read, c.back()));
        c.keep(p->read);
        if (c.which() != drop::cycle) {
            c.keep(p->write);
        }
    }

    void io_buffered_reader(drop::ctx& c) {
        auto f = io::open(string(a_file(c, "r.txt")));
        ASSERT_TRUE(f);
        io::buffered_reader r{io::reader(*f)};
        byte b[1];
        (void)r.read(span<byte>(b, 1));   // its buffer filled
        c.keep(*f);
        c.keep(std::move(r));
    }

    void io_buffered_writer(drop::ctx& c) {
        auto f = io::open(string(c.fix().dir + "/w.txt"), io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        io::buffered_writer w{io::writer(*f)};
        (void)w.write(string("unflushed"));
        c.keep(*f);
        c.keep(std::move(w));
    }

    void io_follower(drop::ctx& c) {
        const std::string path = a_file(c, "followed.log", 16);
        auto f = io::follow(string(path));
        ASSERT_TRUE(f);
        c.keep(*f);
    }

    void io_fs_file(drop::ctx& c) {
        auto tree = io::dir_fs(c.fix().dir);
        ASSERT_TRUE(tree);
        auto f = tree->open_file("t.bin", io::open_mode{.read = true, .write = true, .create = true});
        ASSERT_TRUE(f);
        c.keep(*tree);
        c.keep(*f);
    }

    void io_library(drop::ctx& c) {
        auto l = io::open_library("/usr/lib/libz.1.dylib");
        ASSERT_TRUE(l);
        c.keep(*l);
    }

    void io_mapping(drop::ctx& c) {
        auto m = io::map(string(a_file(c, "mapped.bin")));
        ASSERT_TRUE(m);
        c.keep(*m);
    }

    void io_pty(drop::ctx& c) {
        auto p = io::open_pty();
        ASSERT_TRUE(p);
        c.keep(*p);
    }

    // A serial port on a pseudo-terminal's terminal end (a tty as a
    // serial line is), the pseudo-terminal kept beside it
    void io_serial_port(drop::ctx& c) {
        auto p = io::open_pty();
        ASSERT_TRUE(p);
        auto s = io::open_serial(p->name());
        ASSERT_TRUE(s) << s.error().message();
        c.keep(*p);
        c.keep(*s);
    }

    // A shared memory object made under a name of the row's own; the name
    // taken away by the teardown (a name outlives its process by POSIX's
    // contract, not by a leak)
    void io_shared_memory(drop::ctx& c) {
        const std::string name = "sgcl-drop-" + std::to_string(::getpid()) + "-" + std::to_string(serial++);
        auto m = io::shared_memory::create(string(name), 4096);
        ASSERT_TRUE(m) << m.error().message();
        c.fix().teardown.push_back([name] { (void)io::shared_memory::remove(name); });
        c.keep(*m);
    }
}
