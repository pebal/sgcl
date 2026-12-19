//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The operations of io's handles on an empty handle (DESIGN 780). A handle
// made by its default constructor, or a copy of one: operator bool is false
// and == compares; every other operation of file, buffered_reader,
// buffered_writer, process, library, mapping, shared_memory and pty throws
// std::logic_error at the call (the async forms before a task is made, the
// provider's forms of mixin::reader and mixin::writer too); on 2cbb878a0 each
// ended the process with SIGSEGV (a null state read), but file::path,
// buffered_reader's buffered, max_line and last_error, buffered_writer's
// is_closed, buffered, available and last_error, library::path and
// pty::name, which read through the null state and returned. The handles
// whose pages define an empty handle's answer keep it: a serial port of
// nothing fails every operation with errc::closed, its provider's forms
// included (on 2cbb878a0 those ended in SIGSEGV through an empty value), an
// empty file_lock and terminal_mode do nothing. An fs_file throws as a file
// does since DESIGN 1100 (on acd0cebde every call failed with EBADF). The functions of io and of the modules above it that take an
// empty file or buffered_reader throw the same logic_error at the call
// (io::map, lock_file, async_lock_file, sevenzip::writer,
// compound_file::open, varint::async_read,
// connection::read_from and async_read_from, response_writer::write,
// serve_content); zip's and 7z's archive::open and async_open take an
// io::random_source since DESIGN 790, which an empty file makes empty, and
// refuse it with std::invalid_argument (a logic_error) naming the archive;
// on 7faf6a244 the noexcept ones ended in std::terminate
// (SIGABRT), the async ones made a task; serve_content, which throws through
// file::fd since 22eb239ea, ended in SIGSEGV on 2cbb878a0. The expected
// answers are the pages'.
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/exec.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/library.h>
#include <sgcl/io/lock.h>
#include <sgcl/io/mapping.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/serial.h>
#include <sgcl/io/shared_memory.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/terminal.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/zip.h>
#include <sgcl/encoding/binary.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/serve.h>
#include <sgcl/net/http/test.h>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <string>

using namespace sgcl;

namespace {
    // A block of 8 bytes the operations are given
    struct Block {
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();

        slice<byte> out() const {
            return slice<byte>(block, block->data(), block->size());
        }

        slice<const byte> in() const {
            return slice<const byte>(block, block->data(), block->size());
        }
    };

    // The message of the logic_error an operation throws, empty when it
    // throws none
    template<class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const std::logic_error& e) {
            return e.what();
        }
        return {};
    }

    std::string empty_message(const char* type) {
        return std::string("sgcl::io::") + type + ": an operation on an empty handle (default-constructed)";
    }

    // An archive's refusal of the empty random source an empty file makes
    std::string empty_source(const char* archive) {
        return std::string("sgcl::compress::") + archive + "::archive: an empty random source";
    }

    io::buffer filled(const char* text) {
        io::buffer b;
        (void)b.write(text);
        return b;
    }
}

// A handle's async form and a provider's on an io handle throw at the call:
// not noexcept; a plain class's provider forms stay noexcept
static_assert(!noexcept(std::declval<const io::file&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const io::file&>().async_read_all()));
static_assert(!noexcept(std::declval<const io::pty&>().async_copy_to(std::declval<io::writer>())));
static_assert(!noexcept(std::declval<const io::buffered_writer&>().async_write(byte(1))));
static_assert(!noexcept(std::declval<const io::file&>().tell()));
static_assert(noexcept(std::declval<const io::serial_port&>().async_read_all()));
static_assert(noexcept(std::declval<io::discard_writer&>().async_write(byte(1))));

TEST(IoEmptyHandles_Tests, AnEmptyFileThrowsLogicError) {
    Block b;
    io::file f;
    const io::file copy = f;
    EXPECT_FALSE(f);
    EXPECT_FALSE(copy);
    EXPECT_TRUE(f == copy);
    EXPECT_EQ(thrown([&] { return copy.read(b.out()); }), empty_message("file"));
    for (const io::file& h : {f, copy}) {
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.write("x"), std::logic_error);
        EXPECT_THROW((void)h.write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.async_write("x"), std::logic_error);
        EXPECT_THROW((void)h.async_write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.seek(0), std::logic_error);
        EXPECT_THROW((void)h.tell(), std::logic_error);
        EXPECT_THROW((void)h.rewind(), std::logic_error);
        EXPECT_THROW((void)h.stream_size(), std::logic_error);
        EXPECT_THROW((void)h.size(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)h.async_read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)h.write_at(b.in(), 0), std::logic_error);
        EXPECT_THROW((void)h.async_write_at(b.in(), 0), std::logic_error);
        EXPECT_THROW((void)h.sync(), std::logic_error);
        EXPECT_THROW((void)h.async_sync(), std::logic_error);
        EXPECT_THROW((void)h.sync_data(), std::logic_error);
        EXPECT_THROW((void)h.async_sync_data(), std::logic_error);
        EXPECT_THROW((void)h.barrier(), std::logic_error);
        EXPECT_THROW((void)h.async_barrier(), std::logic_error);
        EXPECT_THROW((void)h.allocate(1), std::logic_error);
        EXPECT_THROW((void)h.async_allocate(1), std::logic_error);
        EXPECT_THROW((void)h.truncate(0), std::logic_error);
        EXPECT_THROW((void)h.async_truncate(0), std::logic_error);
        EXPECT_THROW((void)h.stat(), std::logic_error);
        EXPECT_THROW((void)h.chmod(io::permissions(0600)), std::logic_error);
        EXPECT_THROW((void)h.async_chmod(io::permissions(0600)), std::logic_error);
        EXPECT_THROW((void)h.chown(-1, -1), std::logic_error);
        EXPECT_THROW((void)h.async_chown(-1, -1), std::logic_error);
        EXPECT_THROW((void)h.fd(), std::logic_error);
        EXPECT_THROW((void)h.path(), std::logic_error);
        EXPECT_THROW((void)h.is_nonblocking(), std::logic_error);
        EXPECT_THROW((void)h.read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.read_all(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all(), std::logic_error);
        EXPECT_THROW((void)h.read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.copy_to(io::writer(io::buffer())), std::logic_error);
        EXPECT_THROW((void)h.async_copy_to(io::writer(io::buffer())), std::logic_error);
        EXPECT_THROW((void)h.copy_from(io::reader(filled("x"))), std::logic_error);
        EXPECT_THROW((void)h.async_copy_from(io::reader(filled("x"))), std::logic_error);
    }
    // the mutable provider forms, on a handle that is not const
    EXPECT_THROW((void)f.read_all(), std::logic_error);
    EXPECT_THROW((void)f.async_write(byte(1)), std::logic_error);
    EXPECT_THROW((void)f.tell(), std::logic_error);

    // a file assigned later works; the empty copy stays empty
    sgcl_test::TempDir dir("sgcl-empty-file");
    f = value_of(io::create(dir.str() + "/f"));
    EXPECT_TRUE(f);
    EXPECT_FALSE(f == copy);
    EXPECT_EQ(value_of(f.write("abc")), 3u);
    EXPECT_TRUE(f.close());
    EXPECT_THROW((void)copy.close(), std::logic_error);
}

TEST(IoEmptyHandles_Tests, AnEmptyBufferedReaderThrowsLogicError) {
    Block b;
    io::buffered_reader r;
    const io::buffered_reader copy = r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == copy);
    EXPECT_EQ(thrown([&] { return copy.read_line(); }), empty_message("buffered_reader"));
    for (const io::buffered_reader& h : {r, copy}) {
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.read_until(','), std::logic_error);
        EXPECT_THROW((void)h.async_read_until(','), std::logic_error);
        EXPECT_THROW((void)h.read_line(), std::logic_error);
        EXPECT_THROW((void)h.async_read_line(), std::logic_error);
        EXPECT_THROW((void)h.peek(1), std::logic_error);
        EXPECT_THROW((void)h.read_byte(), std::logic_error);
        EXPECT_THROW((void)h.discard(1), std::logic_error);
        EXPECT_THROW((void)h.buffered(), std::logic_error);
        EXPECT_THROW(h.set_max_line(10), std::logic_error);
        EXPECT_THROW((void)h.max_line(), std::logic_error);
        EXPECT_THROW((void)h.lines(), std::logic_error);
        EXPECT_THROW((void)h.async_lines(), std::logic_error);
        EXPECT_THROW((void)h.last_error(), std::logic_error);
        EXPECT_THROW((void)h.underlying(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.async_close(), std::logic_error);
        EXPECT_THROW((void)h.read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.read_all(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all(), std::logic_error);
        EXPECT_THROW((void)h.read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.copy_to(io::writer(io::buffer())), std::logic_error);
        EXPECT_THROW((void)h.async_copy_to(io::writer(io::buffer())), std::logic_error);
    }
    r = io::buffered_reader(io::reader(filled("a\nb")));
    EXPECT_TRUE(r);
    EXPECT_FALSE(r == copy);
    EXPECT_EQ(string(*value_of(r.read_line())), "a");
}

TEST(IoEmptyHandles_Tests, AnEmptyBufferedWriterThrowsLogicError) {
    Block b;
    io::buffered_writer w;
    const io::buffered_writer copy = w;
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == copy);
    EXPECT_EQ(thrown([&] { return copy.write("x"); }), empty_message("buffered_writer"));
    for (const io::buffered_writer& h : {w, copy}) {
        EXPECT_THROW((void)h.write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.write("x"), std::logic_error);
        EXPECT_THROW((void)h.write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.async_write("x"), std::logic_error);
        EXPECT_THROW((void)h.async_write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.flush(), std::logic_error);
        EXPECT_THROW((void)h.async_flush(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.async_close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.buffered(), std::logic_error);
        EXPECT_THROW((void)h.available(), std::logic_error);
        EXPECT_THROW((void)h.underlying(), std::logic_error);
        EXPECT_THROW((void)h.last_error(), std::logic_error);
        EXPECT_THROW((void)h.copy_from(io::reader(filled("x"))), std::logic_error);
        EXPECT_THROW((void)h.async_copy_from(io::reader(filled("x"))), std::logic_error);
    }
    io::buffer out;
    w = io::buffered_writer(io::writer(out));
    EXPECT_TRUE(w);
    EXPECT_EQ(value_of(w.write("ab")), 2u);
    EXPECT_TRUE(w.flush());
    EXPECT_EQ(out.text(), "ab");
}

TEST(IoEmptyHandles_Tests, AnEmptyProcessThrowsLogicError) {
    io::process p;
    const io::process copy = p;
    EXPECT_FALSE(p);
    EXPECT_TRUE(p == copy);
    EXPECT_EQ(thrown([&] { return copy.pid(); }), empty_message("process"));
    for (const io::process& h : {p, copy}) {
        EXPECT_THROW((void)h.pid(), std::logic_error);
        EXPECT_THROW((void)h.signal(0), std::logic_error);
        EXPECT_THROW((void)h.kill(), std::logic_error);
        EXPECT_THROW((void)h.wait(), std::logic_error);
        EXPECT_THROW((void)h.async_wait(), std::logic_error);
        EXPECT_THROW((void)h.release(), std::logic_error);
    }
    // a command's process before its start is an empty handle
    io::command c("true");
    EXPECT_FALSE(c.process);
    EXPECT_THROW((void)c.process.pid(), std::logic_error);
    ASSERT_TRUE(c.start());
    EXPECT_TRUE(c.process);
    EXPECT_GT(c.process.pid(), 0);
    EXPECT_TRUE(c.wait());
}

TEST(IoEmptyHandles_Tests, AnEmptyLibraryThrowsLogicError) {
    io::library lib;
    const io::library copy = lib;
    EXPECT_FALSE(lib);
    EXPECT_TRUE(lib == copy);
    EXPECT_EQ(thrown([&] { return copy.path(); }), empty_message("library"));
    for (const io::library& h : {lib, copy}) {
        EXPECT_THROW((void)h.symbol<int()>("x"), std::logic_error);
        EXPECT_THROW((void)h.address("x"), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.path(), std::logic_error);
    }
}

TEST(IoEmptyHandles_Tests, AnEmptyMappingThrowsLogicError) {
    io::mapping m;
    const io::mapping copy = m;
    EXPECT_FALSE(m);
    EXPECT_TRUE(m == copy);
    EXPECT_EQ(thrown([&] { return copy.size(); }), empty_message("mapping"));
    for (const io::mapping& h : {m, copy}) {
        EXPECT_THROW((void)h.data(), std::logic_error);
        EXPECT_THROW((void)h.writable_data(), std::logic_error);
        EXPECT_THROW((void)h.size(), std::logic_error);
        EXPECT_THROW((void)h.flush(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
    }
    // an empty file maps to a mapping, which is not an empty handle
    sgcl_test::TempDir dir("sgcl-empty-mapping");
    ASSERT_TRUE(io::write_file(dir.str() + "/zero", ""));
    m = value_of(io::map(dir.str() + "/zero"));
    EXPECT_TRUE(m);
    EXPECT_EQ(m.size(), 0u);
    EXPECT_TRUE(m.close());
}

TEST(IoEmptyHandles_Tests, AnEmptySharedMemoryThrowsLogicError) {
    io::shared_memory s;
    const io::shared_memory copy = s;
    EXPECT_FALSE(s);
    EXPECT_TRUE(s == copy);
    EXPECT_EQ(thrown([&] { return copy.data(); }), empty_message("shared_memory"));
    for (const io::shared_memory& h : {s, copy}) {
        EXPECT_THROW((void)h.data(), std::logic_error);
        EXPECT_THROW((void)h.size(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
    }
}

TEST(IoEmptyHandles_Tests, AnEmptyPtyThrowsLogicError) {
    Block b;
    io::pty p;
    const io::pty copy = p;
    EXPECT_FALSE(p);
    EXPECT_TRUE(p == copy);
    EXPECT_EQ(thrown([&] { return copy.name(); }), empty_message("pty"));
    io::command c("true");
    for (const io::pty& h : {p, copy}) {
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.write("x"), std::logic_error);
        EXPECT_THROW((void)h.write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.async_write("x"), std::logic_error);
        EXPECT_THROW((void)h.async_write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.start(c), std::logic_error);
        EXPECT_THROW((void)h.resize(io::terminal_size{}), std::logic_error);
        EXPECT_THROW((void)h.size(), std::logic_error);
        EXPECT_THROW((void)h.name(), std::logic_error);
        EXPECT_THROW((void)h.terminal(), std::logic_error);
        EXPECT_THROW((void)h.fd(), std::logic_error);
        EXPECT_THROW((void)h.read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.read_all(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all(), std::logic_error);
        EXPECT_THROW((void)h.read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.copy_to(io::writer(io::buffer())), std::logic_error);
        EXPECT_THROW((void)h.async_copy_to(io::writer(io::buffer())), std::logic_error);
        EXPECT_THROW((void)h.copy_from(io::reader(filled("x"))), std::logic_error);
        EXPECT_THROW((void)h.async_copy_from(io::reader(filled("x"))), std::logic_error);
    }
    EXPECT_FALSE(c.process);   // start refused before it touched the command
}

// The page of serial_port: a port of nothing fails every operation with
// errc::closed and closes nothing; the provider's forms (read_full,
// read_all, read_all_text, copy_to, copy_from, async_write of a text and
// of a byte) bind the library's closed port and answer the same, at once
TEST(IoEmptyHandles_Tests, ASerialPortOfNothingFailsAsClosed) {
    Block b;
    io::serial_port port;
    EXPECT_FALSE(port);
    EXPECT_TRUE(port.is_closed());
    EXPECT_EQ(port.fd(), -1);
    EXPECT_FALSE(port.file());
    EXPECT_TRUE(port.close());
    auto closed = [](const auto& r) {
        return !r && r.error().code() == make_error_code(io::errc::closed);
    };
    EXPECT_TRUE(closed(port.read(b.out())));
    EXPECT_TRUE(closed(port.async_read(b.out()).wait()));
    EXPECT_TRUE(closed(port.write(b.in())));
    EXPECT_TRUE(closed(port.async_write(b.in()).wait()));
    EXPECT_TRUE(closed(port.write("x")));
    EXPECT_TRUE(closed(port.write(byte(1))));
    EXPECT_TRUE(closed(port.configure({})));
    EXPECT_TRUE(closed(port.set_dtr(true)));
    EXPECT_TRUE(closed(port.set_rts(true)));
    EXPECT_TRUE(closed(port.modem_status()));
    EXPECT_TRUE(closed(port.send_break(std::chrono::milliseconds(1))));
    EXPECT_TRUE(closed(port.drain()));
    EXPECT_TRUE(closed(port.async_drain().wait()));
    EXPECT_TRUE(closed(port.discard_input()));
    // the provider's forms: each a SIGSEGV through an empty value on 2cbb878a0
    const io::serial_port& c = port;
    for (int round = 0; round < 2; ++round) {
        EXPECT_TRUE(closed(c.read_full(b.out())));
        EXPECT_TRUE(closed(c.async_read_full(b.out()).wait()));
        EXPECT_TRUE(closed(c.read_all()));
        EXPECT_TRUE(closed(c.async_read_all().wait()));
        EXPECT_TRUE(closed(c.read_all_text()));
        EXPECT_TRUE(closed(c.async_read_all_text().wait()));
        EXPECT_TRUE(closed(c.copy_to(io::writer(io::buffer()))));
        EXPECT_TRUE(closed(c.async_copy_to(io::writer(io::buffer())).wait()));
        EXPECT_TRUE(closed(c.copy_from(io::reader(filled("x")))));
        EXPECT_TRUE(closed(c.async_copy_from(io::reader(filled("x"))).wait()));
        EXPECT_TRUE(closed(c.async_write("x").wait()));
        EXPECT_TRUE(closed(c.async_write(byte(1)).wait()));
        collector::force_collect(true);   // the closed port is the process's: nothing of it is collected
    }
    EXPECT_TRUE(error_of(port.read_full(b.out())).is_closed());   // the mutable forms the same
    // as a value a port of nothing is still an empty value (unchanged)
    io::reader as_value = port;
    EXPECT_FALSE(as_value);
    sgcl::async::scheduler::stop();
}

// The page of fs_file: an empty handle throws as a file does (DESIGN 1100);
// on acd0cebde every call returned EBADF
static_assert(!noexcept(std::declval<const io::fs_file&>().async_read_at(std::declval<const slice<byte>&>(), 0)));
static_assert(!noexcept(std::declval<const io::fs_file&>().async_write_at(std::declval<const slice<const byte>&>(), 0)));
static_assert(noexcept(bool(std::declval<const io::fs_file&>())));
static_assert(noexcept(std::declval<const io::fs_file&>() == std::declval<const io::fs_file&>()));

TEST(IoEmptyHandles_Tests, AnEmptyFsFileThrowsLogicError) {
    Block b;
    io::fs_file f;
    const io::fs_file copy = f;
    io::fs_file moved = f;
    const io::fs_file after = std::move(moved);
    EXPECT_FALSE(f);
    EXPECT_TRUE(f == copy);
    EXPECT_EQ(thrown([&] { return f.read_at(b.out(), 0); }), empty_message("fs_file"));
    EXPECT_EQ(thrown([&] { return f.async_write_at(b.in(), 0); }), empty_message("fs_file"));   // at the call, no task made
    for (const io::fs_file& h : {f, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)h.write_at(b.in(), 0), std::logic_error);
        EXPECT_THROW((void)h.async_read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)h.async_write_at(b.in(), 0), std::logic_error);
        EXPECT_THROW((void)h.stat(), std::logic_error);
        EXPECT_THROW((void)h.stream_size(), std::logic_error);
        EXPECT_THROW((void)h.set_info({}), std::logic_error);
        EXPECT_THROW((void)h.sync(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
    }
    // a file assigned one later works
    io::fs tree = io::memory_fs();
    ASSERT_TRUE(tree.write_file("x", "abc"));
    auto opened = tree.open_file("x", io::open_mode{});
    ASSERT_TRUE(opened);
    f = *opened;
    ASSERT_TRUE(f);
    EXPECT_EQ(value_of(f.stream_size()), 3u);
    EXPECT_TRUE(f.close());
    sgcl::async::scheduler::stop();
}

// The pages of file_lock and terminal_mode: a guard that holds nothing
// unlocks or restores nothing and succeeds
TEST(IoEmptyHandles_Tests, AnEmptyGuardDoesNothing) {
    io::file_lock held;
    EXPECT_FALSE(held);
    EXPECT_TRUE(held.unlock());
    EXPECT_TRUE(held.unlock());
    EXPECT_FALSE(held.file());
    EXPECT_EQ(held.offset(), 0u);
    EXPECT_EQ(held.length(), 0u);
    io::terminal_mode raw;
    EXPECT_FALSE(raw);
    EXPECT_TRUE(raw.restore());
    EXPECT_EQ(raw.fd(), -1);
}

// The functions that take an io handle and call its operations throw at the
// call on an empty one: none of them is noexcept (DESIGN 780)
static_assert(!noexcept(io::map(std::declval<const io::file&>())));
static_assert(!noexcept(io::lock_file(std::declval<const io::file&>())));
static_assert(!noexcept(io::async_lock_file(std::declval<const io::file&>())));
static_assert(!noexcept(compress::zip::archive::open(std::declval<const io::file&>())));
static_assert(!noexcept(compress::zip::archive::async_open(std::declval<io::file>(), compress::zip::options{})));
static_assert(!noexcept(compress::sevenzip::archive::open(std::declval<const io::file&>(), compress::limits{})));
static_assert(!noexcept(compress::sevenzip::archive::async_open(std::declval<io::file>())));
static_assert(!std::is_nothrow_constructible_v<compress::sevenzip::writer, const io::file&>);
static_assert(!noexcept(encoding::compound_file::open(std::declval<const io::file&>())));
static_assert(!noexcept(encoding::varint::async_read(std::declval<const io::buffered_reader&>())));
static_assert(!noexcept(encoding::varint::async_read_signed(std::declval<const io::buffered_reader&>())));
static_assert(!noexcept(std::declval<const net::connection&>().async_read_from(std::declval<io::file>())));

TEST(IoEmptyHandles_Tests, MapOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return io::map(io::file()); }), empty_message("file"));
    EXPECT_EQ(thrown([] { return io::map(io::file(), {.writable = true}); }), empty_message("file"));
}

TEST(IoEmptyHandles_Tests, LockFileOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return io::lock_file(io::file()); }), empty_message("file"));
    EXPECT_EQ(thrown([] { return io::lock_file(io::file(), {.timeout = std::chrono::milliseconds(0)}); }), empty_message("file"));
}

// At the call: no task is made
TEST(IoEmptyHandles_Tests, AsyncLockFileOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return io::async_lock_file(io::file()); }), empty_message("file"));
    EXPECT_EQ(thrown([] { return io::async_lock_file(io::file(), {.mode = io::lock_mode::shared}); }), empty_message("file"));
}

TEST(IoEmptyHandles_Tests, ZipArchiveOpenOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return compress::zip::archive::open(io::file()); }), empty_source("zip"));
    EXPECT_EQ(thrown([] { return compress::zip::archive::open(io::file(), compress::zip::options{}); }), empty_source("zip"));
}

TEST(IoEmptyHandles_Tests, ZipArchiveAsyncOpenOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return compress::zip::archive::async_open(io::file()); }), empty_source("zip"));
    EXPECT_EQ(thrown([] { return compress::zip::archive::async_open(io::file(), compress::zip::options{}); }), empty_source("zip"));
}

TEST(IoEmptyHandles_Tests, SevenzipArchiveOpenOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return compress::sevenzip::archive::open(io::file()); }), empty_source("sevenzip"));
    EXPECT_EQ(thrown([] { return compress::sevenzip::archive::open(io::file(), compress::limits{}); }), empty_source("sevenzip"));
    EXPECT_EQ(thrown([] { return compress::sevenzip::archive::open(io::file(), compress::sevenzip::options{}); }), empty_source("sevenzip"));
}

TEST(IoEmptyHandles_Tests, SevenzipArchiveAsyncOpenOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return compress::sevenzip::archive::async_open(io::file()); }), empty_source("sevenzip"));
    EXPECT_EQ(thrown([] { return compress::sevenzip::archive::async_open(io::file(), compress::limits{}); }), empty_source("sevenzip"));
    EXPECT_EQ(thrown([] { return compress::sevenzip::archive::async_open(io::file(), compress::sevenzip::options{}); }), empty_source("sevenzip"));
}

TEST(IoEmptyHandles_Tests, SevenzipWriterOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] {
        compress::sevenzip::writer w(io::file{});
        return 0;
    }), empty_message("file"));
    EXPECT_EQ(thrown([] {
        compress::sevenzip::writer w(io::file(), compress::sevenzip::options{});
        return 0;
    }), empty_message("file"));
}

TEST(IoEmptyHandles_Tests, CompoundFileOpenOfAnEmptyFileThrowsLogicError) {
    EXPECT_EQ(thrown([] { return encoding::compound_file::open(io::file()); }), empty_message("file"));
}

// At the call: no task is made
TEST(IoEmptyHandles_Tests, VarintAsyncReadOfAnEmptyReaderThrowsLogicError) {
    EXPECT_EQ(thrown([] { return encoding::varint::async_read(io::buffered_reader()); }), empty_message("buffered_reader"));
}

TEST(IoEmptyHandles_Tests, VarintAsyncReadSignedOfAnEmptyReaderThrowsLogicError) {
    EXPECT_EQ(thrown([] { return encoding::varint::async_read_signed(io::buffered_reader()); }), empty_message("buffered_reader"));
}

// The connection untouched: a write and a read after the throw go through
TEST(IoEmptyHandles_Tests, ConnectionReadFromAnEmptyFileThrowsLogicError) {
    auto [a, b] = net::connection::in_memory();
    EXPECT_EQ(thrown([&a] { return a.read_from(io::file()); }), empty_message("file"));
    auto sent = a.async_write("x");
    (void)sent.spawn();   // started on a worker: the write waits for the read below
    Block got;
    auto n = b.read(got.out());
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 1u);
    EXPECT_TRUE(sent.wait());
    (void)a.close();
    (void)b.close();
}

TEST(IoEmptyHandles_Tests, ConnectionAsyncReadFromAnEmptyFileThrowsLogicError) {
    auto [a, b] = net::connection::in_memory();
    EXPECT_EQ(thrown([&a] { return a.async_read_from(io::file()); }), empty_message("file"));
    (void)a.close();
    (void)b.close();
}

// In a handler of a server over HTTP/1.1 (the path that keeps a file for
// sendfile): the throw at the call, the writer untouched, so the response
// is what the handler wrote after it
TEST(IoEmptyHandles_Tests, ResponseWriterWriteOfAnEmptyFileThrowsLogicError) {
    std::atomic<int> threw{0};
    std::atomic<int>* count = &threw;
    {
        net::http::test_server s([count](net::http::request, net::http::response_writer w) {
            try {
                (void)w.write(io::file());
            } catch (const std::logic_error& e) {
                if (std::string(e.what()) == empty_message("file")) {
                    count->fetch_add(1);
                }
            }
            (void)w.write("after");
        });
        auto r = s.client().get(s.url() + "/");
        ASSERT_TRUE(r);
        auto body = r->text();
        ASSERT_TRUE(body);
        EXPECT_EQ(std::string(body->as_string_view()), "after");
    }
    EXPECT_EQ(threw.load(), 1);
}

// serve_content of an empty file (its page: the throw at the call, the
// writer untouched): the response is what the handler wrote after it; on
// 2cbb878a0 the handler ended the process with SIGSEGV
TEST(IoEmptyHandles_Tests, ServeContentOfAnEmptyFileThrowsLogicError) {
    std::atomic<int> threw{0};
    std::atomic<int>* count = &threw;
    {
        net::http::test_server s([count](net::http::request req, net::http::response_writer w) {
            try {
                net::http::serve_content(req, w, "a.txt", io::file());
            } catch (const std::logic_error& e) {
                if (std::string(e.what()) == empty_message("file")) {
                    count->fetch_add(1);
                }
            }
            (void)w.write("after");
        });
        auto r = s.client().get(s.url() + "/");
        ASSERT_TRUE(r);
        EXPECT_EQ(r->status(), 200);
        auto body = r->text();
        ASSERT_TRUE(body);
        EXPECT_EQ(std::string(body->as_string_view()), "after");
    }
    EXPECT_EQ(threw.load(), 1);
}
