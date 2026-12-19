//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::connection::in_memory driven by a sequence of operations read from the
// input, against a model of its two directions: what one end writes the other
// reads, in order, whole, with nothing buffered between them (a write ends
// when the reads took all of it). Each operation pairs this thread with a
// task on the other side, so that the rendezvous meets: a write of this
// thread and a task's async_read_full, a task's async_write and this thread's
// reads in pieces of the input's size, lines through read_line (64 at most an
// operation) and the rest by read (the line buffer's bytes first), and the failures with their
// errors: a deadline past (ETIMEDOUT at once, count() 0, nothing taken), a
// write the peer's close ends part way (EPIPE, count() 0, the reader holding
// the first bytes: DESIGN 875, O6), close_write (the reader's end of the
// stream, the writer's closed error) and close (both directions at their end).
// Every operation ends with its direction drained, so the model is the
// directions' state alone; the waits and the wakes between threads are the
// stress tests' and TSan's (tests/net/memory.cpp).
//
// The input: operations of four bytes (what, the direction and an argument,
// a length of two bytes), as many as the input's work budget lets run: the
// bytes moved, each piece of a read and each line counted as PieceCost more
// and each operation as OpCost, at most Budget + PerInputByte a byte of the
// input (about 256 operations of 64 KB in 257 pieces at 1 KB of input, more
// operations as the input grows), so that a long input reaches long
// sequences while its time stays bounded by its length; its memory is per
// operation (tests/fuzz/memory_bounds.txt).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/in_memory_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async.h>
#include <sgcl/net/net.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The bytes a write of the operation sends: the source from `from` on
    byte at(size_t from, size_t i) {
        return byte(uint8_t((from + i) * 131 + (from >> 8)));
    }

    async::task<expected<size_t, io::error>> read_full_task(net::connection c, slice<byte> into) {
        co_return co_await c.async_read_full(into);
    }

    async::task<expected<size_t, io::error>> write_task(net::connection c, slice<const byte> data) {
        co_return co_await c.async_write(data);
    }

    // Reads once into `into`, then closes its end (the writer's part way)
    async::task<size_t> read_once_and_close(net::connection c, slice<byte> into) {
        auto r = co_await c.async_read(into);
        c.close();
        co_return r ? *r : size_t(0);
    }

    struct Direction {
        bool write_closed = false;   // close_write of the writing end
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    constexpr size_t OpCost = 4096;              // an operation's work beside its bytes (its task, the rendezvous)
    constexpr size_t PieceCost = 256;            // a piece of a read or a line: a rendezvous between the threads
    constexpr size_t Budget = size_t(32) << 20;  // the work of any input: about 256 operations of the costliest
    constexpr size_t PerInputByte = 64;          // and this much more a byte of the input
    constexpr size_t Room = 65536;
    constexpr size_t MaxLines = 64;   // read_line's per operation, each its own string, none collected within the input
    auto [a, b] = net::connection::in_memory();
    net::connection ends[2] = {a, b};   // direction d: ends[d] writes, ends[1 - d] reads
    Direction dirs[2];
    bool lines[2] = {false, false};   // the end has read a line: its reads go through the line buffer, which takes more than asked
    bool closed = false;
    // the source of every write (a write sends a piece of it) and the room of every read, one each for the input
    vector<byte> source;
    source.resize(Room * 2);
    for (size_t i = 0; i < source.size(); ++i) {
        source[i] = at(0, i);
    }
    vector<byte> room;
    room.resize(Room);
    vector<byte> text;   // the lines' text
    text.resize(Room);
    const slice<const byte> all = source.as_slice();
    const slice<byte> into = room.as_slice();

    const size_t budget = Budget + PerInputByte * size;
    size_t spent = 0;   // the work done: OpCost an operation, the bytes it moved, PieceCost a piece or a line
    for (size_t i = 0; i + 3 < size && !closed && spent <= budget; i += 4) {
        spent += OpCost;
        const uint8_t what = data[i], arg = data[i + 1];
        const int d = arg & 1;
        const size_t n = (size_t(data[i + 2]) | size_t(data[i + 3]) << 8) % Room + 1;   // 1 .. 64 KB
        const size_t from = size_t(arg) * 251 % Room;
        const slice<const byte> piece = all.subslice(from, n);
        const net::connection& w = ends[d];
        const net::connection& r = ends[1 - d];
        if (dirs[d].write_closed && what % 8 != 6) {
            // the writing half ended: a write fails with closed, a read reads the end
            auto wr = w.write(span<const byte>(piece.data(), 1));
            check(!wr && wr.error().is_closed() && wr.error().count() == 0);
            auto rd = r.read(span<byte>(room.data(), 1));
            check(rd && *rd == 0);
            continue;
        }
        switch (what % 8) {
        case 0: {   // this thread writes, a task reads it all
            spent += n + PieceCost;
            auto reading = async::spawn(read_full_task(r, into.first(n)));
            auto wr = w.write(span<const byte>(piece.data(), piece.size()));
            check(wr && *wr == n);
            sgcl_fuzz::output(n);   // the bytes moved (the row is per input byte: memory_bounds.txt)
            auto rd = reading.wait();
            check(rd && *rd == n && std::memcmp(room.data(), piece.data(), n) == 0);
            break;
        }
        case 1: {   // a task writes, this thread reads in pieces of the argument's size, 257 at most
            const size_t step = std::max(size_t(arg >> 1) + 1, n / 256);   // a rendezvous a piece: the input's work bounded
            auto writing = async::spawn(write_task(w, piece));
            size_t got = 0;
            while (got < n) {
                auto rd = r.read(span<byte>(room.data() + got, std::min(step, n - got)));
                check(rd && *rd > 0 && *rd <= std::min(step, n - got));
                got += *rd;
                spent += PieceCost;
            }
            spent += n;
            check(std::memcmp(room.data(), piece.data(), n) == 0);
            auto wr = writing.wait();
            check(wr && *wr == n);
            sgcl_fuzz::output(n);   // the bytes moved (the row is per input byte: memory_bounds.txt)
            break;
        }
        case 2: {   // lines: a task writes text whose every (arg % 16 + 1)th byte ends a line; read_line, then read
            const size_t every = size_t(arg >> 1) % 16 + 1;
            for (size_t k = 0; k < n; ++k) {
                text[k] = (k + 1) % every == 0 ? byte('\n') : byte('a' + (k % 26));
            }
            auto writing = async::spawn(write_task(w, text.as_slice().first(n)));
            lines[1 - d] = true;
            size_t got = 0;
            const size_t lines = std::min(n / every, MaxLines);   // a string a line: the rest by read
            spent += n + PieceCost * (lines + 1);
            for (size_t k = 0; k < lines; ++k) {
                auto line = r.read_line();
                check(line && *line && (*line)->size() == every - 1);
                check(every == 1 || std::memcmp((*line)->data(), text.data() + got, every - 1) == 0);
                got += every;
            }
            while (got < n) {   // the rest without an end of line: the line buffer's bytes first
                auto rd = r.read(span<byte>(room.data(), n - got));
                check(rd && *rd > 0 && std::memcmp(room.data(), text.data() + got, *rd) == 0);
                got += *rd;
            }
            auto wr = writing.wait();
            check(wr && *wr == n);
            sgcl_fuzz::output(n);   // the bytes moved (the row is per input byte: memory_bounds.txt)
            break;
        }
        case 3: {   // a deadline past: the read and the write fail at once, nothing taken; removed after
            r.set_read_deadline(sgcl::clock::now() - second);
            auto rd = r.read(span<byte>(room.data(), n));
            check(!rd && rd.error().is_timeout() && rd.error().count() == 0);
            r.set_read_deadline(time_point());
            w.set_write_deadline(sgcl::clock::now() - second);
            auto wr = w.write(span<const byte>(piece.data(), n));
            check(!wr && wr.error().is_timeout() && wr.error().count() == 0);
            w.set_write_deadline(time_point());
            break;
        }
        case 4:   // close_write of the writing end: the reader reads the end, the writer's next write fails
            check((bool)w.close_write());
            dirs[d].write_closed = true;
            break;
        case 5: {   // the reader takes part of a write and closes: EPIPE, count() 0, the first bytes taken
            if (n < 2) {
                break;
            }
            const size_t part = size_t(arg >> 1) % (n - 1) + 1;   // fewer than n
            auto reading = async::spawn(read_once_and_close(r, into.first(part)));
            auto wr = w.write(span<const byte>(piece.data(), n));
            const size_t took = reading.wait();
            check(took == part && std::memcmp(room.data(), piece.data(), part) == 0);
            if (lines[1 - d] && wr) {
                check(*wr == n);   // the line buffer took all of it, as a socket's buffer would
            } else {
                check(!wr && wr.error().code() == std::errc::broken_pipe && wr.error().count() == 0);
            }
            closed = true;   // the reading end closed: the pair is done
            break;
        }
        case 6:   // close of one end: both directions at their end
            check((bool)ends[d].close());
            {
                auto rd = ends[1 - d].read(span<byte>(room.data(), n));
                check(rd && *rd == 0);
                auto wr = ends[1 - d].write(span<const byte>(piece.data(), n));   // EPIPE, or closed after its own close_write
                check(!wr && wr.error().count() == 0);
                check(dirs[1 - d].write_closed ? wr.error().is_closed() : wr.error().code() == std::errc::broken_pipe);
                auto mine = ends[d].read(span<byte>(room.data(), n));
                check(!mine && mine.error().is_closed());
            }
            closed = true;
            break;
        default:   // nothing waiting on either side: a zero-length read and write answer 0 at once
            check(r.read(span<byte>()).value_or(1) == 0);
            check(w.write(span<const byte>()).value_or(1) == 0);
            break;
        }
    }
    a.close();
    b.close();
    return 0;
}
