//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::age's writer and reader as one-word handles (DESIGN 866, 871): a
// copy is the same stream (one position, one sealer, one error), a moved-from
// handle is the same handle (DESIGN 411, 432), a default-constructed handle
// is empty and every operation on it but operator bool and == throws
// std::logic_error("sgcl::crypto::age::<writer|reader>: an operation on an
// empty handle (default-constructed)") at the call, an async form before a
// task is made (DESIGN 782); the atomic protocol (DESIGN 267); a cycle
// through a handle collected (DoD 10); the edges of the streams; the
// secrets let go of when the stream's work ends (RULES 3.17); and the form a
// thread uses, `x.async_read(…).wait()` on a reader on the thread's own
// stack: the task runs on a worker, which on c71907527 wrote the reader's
// members (its error, its identity) into the calling thread's stack, a
// tracked word stored there from another thread (RULES 3.1: the engine's
// placement assertion in a build with assertions). Every constructor still
// refuses an empty io::writer or io::reader with std::invalid_argument.
// The fix round of DESIGN 871: a stream whose sink or source fails keeps
// that first error and lets go of its secrets at it (RULES §4 "Errors",
// 3.17), the reader's close() ends its work before its end, and the
// buffers a state keeps are managed memory the collector counts (3.2).
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/async.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/age.h>
#include <sgcl/io/stream.h>
#include <src/crypto/age_state.h>   // the states, to see their secrets let go of (the library's, DESIGN 571)

#include <stdexcept>
#include <string>
#include <utility>

using namespace sgcl;
using namespace sgcl::crypto;

namespace {
    struct Block {
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();

        slice<byte> out() const {
            return slice<byte>(block, block->data(), block->size());
        }

        slice<const byte> in() const {
            return slice<const byte>(block, block->data(), block->size());
        }
    };

    template<class E, class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const E& e) {
            return e.what();
        }
        return {};
    }

    span<const byte> bytes_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    const age::identity& the_identity() {
        static const age::identity id(x25519::private_key::from_bytes(bytes_of("0123456789abcdef0123456789abcdef")).value());
        return id;
    }

    // The file of plain to the_identity()
    vector<byte> file_of(std::string_view plain) {
        return age::encrypt(bytes_of(plain), the_identity().to_recipient());
    }

    // The state a handle holds (the atomic protocol's word)
    template<class H>
    auto& state_of(const H& h) {
        return *sgcl::detail::HandleWord::word(h);
    }

    // A program's writer that holds the age::writer writing into it, and a
    // program's reader that holds the age::reader reading from it: a cycle
    // through the handle's state (its stream holds the program's object)
    struct BackSink {
        using families = sgcl::families<io::family::writer>;
        age::writer w;

        expected<size_t, io::error> write(span<const byte> b) {
            return b.size();
        }
    };

    struct BackSource {
        using families = sgcl::families<io::family::reader>;
        age::reader r;

        expected<size_t, io::error> read(span<byte>) {
            return 0;
        }
    };

    io::error broken(const char* op) {
        return io::error(std::make_error_code(std::errc::io_error), string(op));
    }

    // A program's sink whose write number fail_at fails, and only that one
    // (a later write would go through): a stream that wrote after its
    // sink's error would show
    struct FailingSink {
        using families = sgcl::families<io::family::writer>;
        int fail_at = 2;
        int writes = 0;

        expected<size_t, io::error> write(span<const byte> b) {
            if (++writes == fail_at) {
                return sgcl::unexpected(broken("sink write"));
            }
            return b.size();
        }
    };

    // A program's source that gives the first `good` bytes of file, then
    // fails every read, counting them
    struct FailingSource {
        using families = sgcl::families<io::family::reader>;
        vector<byte> file;
        size_t good = 0;
        size_t at = 0;
        int failures = 0;

        expected<size_t, io::error> read(span<byte> b) {
            if (at >= good) {
                ++failures;
                return sgcl::unexpected(broken("source read"));
            }
            const size_t n = std::min(b.size(), good - at);
            std::copy_n(file.data() + at, n, b.data());
            at += n;
            return n;
        }
    };

    vector<byte> managed_bytes(std::string_view s) {
        return vector<byte>(reinterpret_cast<const byte*>(s.data()), reinterpret_cast<const byte*>(s.data()) + s.size());
    }
}

static_assert(sgcl::req::handle<age::writer> && sgcl::req::handle<age::reader>);
static_assert(sizeof(age::writer) == sizeof(tracked_ptr<void>) && sizeof(age::reader) == sizeof(tracked_ptr<void>));
static_assert(std::is_nothrow_copy_constructible_v<age::writer> && std::is_nothrow_copy_constructible_v<age::reader>);
static_assert(sgcl::req::declares<age::writer, io::family::writer> && sgcl::req::declares<age::reader, io::family::reader>);
static_assert(!noexcept(std::declval<const age::writer&>().async_write(std::declval<slice<const byte>>())));
static_assert(!noexcept(std::declval<const age::writer&>().async_close()));
static_assert(!noexcept(std::declval<const age::writer&>().async_copy_from(std::declval<io::reader>())));
static_assert(!noexcept(std::declval<const age::reader&>().async_read(std::declval<slice<byte>>())));
static_assert(!noexcept(std::declval<const age::reader&>().async_read_all()));
static_assert(sgcl::req::declares<age::reader, io::family::closer> && sgcl::req::declares<age::writer, io::family::closer>);
static_assert(!noexcept(std::declval<const age::reader&>().close()) && !noexcept(std::declval<const age::reader&>().async_close()));

TEST(CryptoAgeHandles_Tests, AnEmptyWriterThrowsLogicError) {
    Block b;
    const std::string m = "sgcl::crypto::age::writer: an operation on an empty handle (default-constructed)";
    const age::writer w;
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == age::writer());
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.write(b.in()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.async_write(b.in()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.close(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.async_close(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.last_error(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.copy_from(io::reader(io::buffer())); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.async_copy_from(io::reader(io::buffer())); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.write("x"); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.write(byte(1)); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.async_write("x"); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.async_write(byte(1)); }), m);
    // a copy of an empty writer is empty; one assigned a writer works
    age::writer later = w;
    EXPECT_FALSE(later);
    io::buffer out;
    later = age::writer(io::writer(out), the_identity().to_recipient());
    ASSERT_TRUE(later);
    ASSERT_TRUE(later.write("cd").has_value());
    ASSERT_TRUE(later.close().has_value());
    auto plain = age::decrypt(out.data(), the_identity());
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(text(*plain), "cd");
}

TEST(CryptoAgeHandles_Tests, AnEmptyReaderThrowsLogicError) {
    Block b;
    const std::string m = "sgcl::crypto::age::reader: an operation on an empty handle (default-constructed)";
    const age::reader r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == age::reader());
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.read(b.out()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_read(b.out()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.read_full(b.out()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_read_full(b.out()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.read_all(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_read_all(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.read_all_text(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_read_all_text(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.copy_to(io::writer(io::buffer())); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_copy_to(io::writer(io::buffer())); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.close(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_close(); }), m);
    const io::reader through(r);   // a value of an empty handle is an empty value
    EXPECT_FALSE(through);
}

TEST(CryptoAgeHandles_Tests, AnEmptyStreamIsRefused) {
    const io::writer w;
    const io::reader r;
    const std::string mw = "sgcl::crypto::age::writer: an empty writer";
    const std::string mr = "sgcl::crypto::age::reader: an empty reader";
    EXPECT_EQ(thrown<std::invalid_argument>([&] { age::writer x(w, the_identity().to_recipient()); return 0; }), mw);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { age::writer x(w, vector<age::recipient>{the_identity().to_recipient()}); return 0; }), mw);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return age::writer::with_passphrase(w, bytes_of("pass")); }), mw);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { age::reader x(r, the_identity()); return 0; }), mr);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return age::reader::with_passphrase(r, bytes_of("pass")); }), mr);
}

// A copy is the same writer: what either writes goes into the one file, in
// order; a close through one closes both
TEST(CryptoAgeHandles_Tests, ACopyIsTheSameWriter) {
    io::buffer out;
    const age::writer w(io::writer(out), the_identity().to_recipient());
    const age::writer copy = w;
    EXPECT_TRUE(copy == w);
    ASSERT_TRUE(w.write("ab").has_value());
    ASSERT_TRUE(copy.write("cd").has_value());
    ASSERT_TRUE(w.write("ef").has_value());
    ASSERT_TRUE(copy.close().has_value());
    auto late = w.write("gh");
    ASSERT_FALSE(late.has_value());
    EXPECT_EQ(late.error().code(), io::make_error_code(io::errc::closed));
    EXPECT_TRUE(w.close().has_value());   // closed already: nothing
    auto plain = age::decrypt(out.data(), the_identity());
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(text(*plain), "abcdef");
    // another writer is another state
    io::buffer other;
    const age::writer another(io::writer(other), the_identity().to_recipient());
    EXPECT_FALSE(another == w);
    // a value made of the writer binds its state: the same file again
    io::buffer third;
    io::writer value;
    {
        age::writer temporary(io::writer(third), the_identity().to_recipient());
        value = io::writer(temporary);
    }
    collector::force_collect(true);
    ASSERT_TRUE(value.write("through a value").has_value());
    ASSERT_TRUE(value.close().has_value());
    auto back = age::decrypt(third.data(), the_identity());
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(text(*back), "through a value");
}

// A copy is the same reader: one position, the bytes handed out once
TEST(CryptoAgeHandles_Tests, ACopyIsTheSameReader) {
    io::buffer in(file_of("abcdef"));
    const age::reader r(io::reader(in), the_identity());
    const age::reader copy = r;
    EXPECT_TRUE(copy == r);
    byte one[1];
    std::string got;
    for (int i = 0; i < 3; ++i) {
        ASSERT_EQ(r.read(span<byte>(one, 1)).value(), 1u);
        got += char(one[0]);
        ASSERT_EQ(copy.read(span<byte>(one, 1)).value(), 1u);
        got += char(one[0]);
    }
    EXPECT_EQ(got, "abcdef");
    EXPECT_EQ(r.read(span<byte>(one, 1)).value(), 0u);
    EXPECT_EQ(copy.read(span<byte>(one, 1)).value(), 0u);
    // a value made of a temporary reader binds its state, kept past the handle
    io::buffer again(file_of("kept"));
    io::reader value;
    {
        age::reader temporary(io::reader(again), the_identity());
        value = io::reader(temporary);
    }
    collector::force_collect(true);
    auto all = value.read_all_text();
    ASSERT_TRUE(all.has_value());
    EXPECT_EQ(std::string(all->as_string_view()), "kept");
}

// Moving a handle copies its word: the moved-from handle is the same handle
// (DESIGN 411, 432), and every operation on it works
TEST(CryptoAgeHandles_Tests, AMovedFromHandleIsTheSameHandle) {
    io::buffer out;
    age::writer w(io::writer(out), the_identity().to_recipient());
    age::writer taken(std::move(w));
    EXPECT_TRUE(w);
    EXPECT_TRUE(taken == w);
    ASSERT_TRUE(w.write("one ").has_value());
    ASSERT_TRUE(taken.write("file").has_value());
    age::writer assigned;
    assigned = std::move(taken);
    EXPECT_TRUE(assigned == w);
    ASSERT_TRUE(taken.close().has_value());
    auto plain = age::decrypt(out.data(), the_identity());
    ASSERT_TRUE(plain.has_value());
    EXPECT_EQ(text(*plain), "one file");

    io::buffer in(file_of("xy"));
    age::reader r(io::reader(in), the_identity());
    age::reader moved(std::move(r));
    EXPECT_TRUE(moved == r);
    byte one[1];
    ASSERT_EQ(r.read(span<byte>(one, 1)).value(), 1u);
    EXPECT_EQ(one[0], byte('x'));
    ASSERT_EQ(moved.read(span<byte>(one, 1)).value(), 1u);
    EXPECT_EQ(one[0], byte('y'));
    // a handle assigned to itself, by copy and by move, is the same
    age::reader& same = r;
    r = same;
    r = std::move(same);
    EXPECT_TRUE(r == moved);
}

TEST(CryptoAgeHandles_Tests, TheAtomicProtocol) {
    io::buffer first, second;
    const age::writer a(io::writer(first), the_identity().to_recipient());
    const age::writer b(io::writer(second), the_identity().to_recipient());
    sgcl::atomic<age::writer> current;
    EXPECT_FALSE(current.load());
    current.store(a);
    EXPECT_TRUE(current.load() == a);
    EXPECT_TRUE(current.exchange(b) == a);
    ASSERT_TRUE(current.load().write("x").has_value());
    ASSERT_TRUE(b.close().has_value());
    EXPECT_EQ(text(age::decrypt(second.data(), the_identity()).value()), "x");

    io::buffer in(file_of("z"));
    const age::reader r(io::reader(in), the_identity());
    sgcl::atomic<age::reader> reading(r);
    age::reader expected_r = r;
    EXPECT_TRUE(reading.compare_exchange_strong(expected_r, age::reader()));
    EXPECT_FALSE(reading.load());
    reading.store(r);
    EXPECT_EQ(text(reading.load().read_all().value()), "z");
}

// DoD 10: an object of the program holds the handle and the handle's state
// holds that object (its stream); after a collection nothing of either is
// alive
TEST(CryptoAgeHandles_Tests, ACycleThroughTheHandleIsCollected) {
    size_t before = 0;
    off_frame([&] {
        collector::force_collect(true);
        before = collector::get_live_object_count();
    });
    off_frame([&] {
        tracked_ptr<BackSink> sink = make_tracked<BackSink>();
        sink->w = age::writer(io::writer(sink), the_identity().to_recipient());
        ASSERT_TRUE(sink->w.write("in the cycle").has_value());
        tracked_ptr<BackSource> source = make_tracked<BackSource>();
        source->r = age::reader(io::reader(source), the_identity());
        auto r = source->r.read_all();   // an empty stream: the error kept in the cycle's state
        EXPECT_FALSE(r.has_value());
        // the same cycle closed: by close and through an io value made of
        // the handle
        tracked_ptr<BackSource> closed = make_tracked<BackSource>();
        closed->r = age::reader(io::reader(closed), the_identity());
        EXPECT_TRUE(closed->r.close().has_value());
        tracked_ptr<BackSource> closed_value = make_tracked<BackSource>();
        closed_value->r = age::reader(io::reader(closed_value), the_identity());
        EXPECT_TRUE(io::reader(closed_value->r).close().has_value());
    });
    collector::force_collect(true);
    EXPECT_EQ(collector::get_live_object_count(), before);
    // closed by async_close: the scheduler's workers make objects of their
    // own as they start and grow (they live on), so these cycles are
    // watched through weak pointers to the program's objects, which the
    // states hold: an object expired is a state no longer reachable
    weak_ptr<BackSink> sink_closed;
    weak_ptr<BackSource> source_closed;
    off_frame([&] {
        tracked_ptr<BackSink> closed_sink = make_tracked<BackSink>();
        closed_sink->w = age::writer(io::writer(closed_sink), the_identity().to_recipient());
        EXPECT_TRUE(closed_sink->w.async_close().wait().has_value());
        tracked_ptr<BackSource> closed_async = make_tracked<BackSource>();
        closed_async->r = age::reader(io::reader(closed_async), the_identity());
        EXPECT_TRUE(closed_async->r.async_close().wait().has_value());
        sink_closed = closed_sink;
        source_closed = closed_async;
    });
    collector::force_collect(true);
    EXPECT_TRUE(sink_closed.expired());
    EXPECT_TRUE(source_closed.expired());
    async::scheduler::stop();
}

// The edges: an empty stream, one byte, a damaged header and a wrong
// identity; every error is kept, every later read returns it
TEST(CryptoAgeHandles_Tests, TheStreamsAtTheirBoundaries) {
    byte buf[16];
    // an empty stream: errc::malformed, again at every later read
    {
        io::buffer in;
        const age::reader r(io::reader(in), the_identity());
        for (int i = 0; i < 2; ++i) {
            auto got = r.read(span<byte>(buf, 16));
            ASSERT_FALSE(got.has_value());
            EXPECT_EQ(got.error().code(), make_error_code(crypto::errc::malformed));
            EXPECT_NE(std::string(got.error().message().as_string_view()).find("an empty stream"), std::string::npos);
        }
        EXPECT_FALSE(r.read_all().has_value());
    }
    // one byte, through the streams both ways
    {
        io::buffer out;
        const age::writer w(io::writer(out), the_identity().to_recipient());
        ASSERT_EQ(w.write(bytes_of("q")).value(), 1u);
        ASSERT_TRUE(w.close().has_value());
        io::buffer in(vector<byte>(out.data().begin(), out.data().end()));
        const age::reader r(io::reader(in), the_identity());
        ASSERT_EQ(r.read(span<byte>(buf, 16)).value(), 1u);
        EXPECT_EQ(buf[0], byte('q'));
        EXPECT_EQ(r.read(span<byte>(buf, 16)).value(), 0u);
    }
    // nothing written: a file of no plaintext
    {
        io::buffer out;
        const age::writer w(io::writer(out), the_identity().to_recipient());
        ASSERT_TRUE(w.close().has_value());
        io::buffer in(vector<byte>(out.data().begin(), out.data().end()));
        const age::reader r(io::reader(in), the_identity());
        EXPECT_EQ(r.read(span<byte>(buf, 16)).value(), 0u);
    }
    // a damaged header (its version line): errc::malformed, kept
    {
        auto file = file_of("damaged");
        file[3] = byte('X');
        io::buffer in(file);
        const age::reader r(io::reader(in), the_identity());
        auto first = r.read(span<byte>(buf, 16));
        ASSERT_FALSE(first.has_value());
        EXPECT_EQ(first.error().code(), make_error_code(crypto::errc::malformed));
        auto second = r.read(span<byte>(buf, 16));
        ASSERT_FALSE(second.has_value());
        EXPECT_EQ(second.error().code(), first.error().code());
        EXPECT_EQ(std::string(second.error().message().as_string_view()), std::string(first.error().message().as_string_view()));
    }
    // a wrong identity: errc::authentication, kept
    {
        io::buffer in(file_of("not yours"));
        const age::reader r(io::reader(in), age::identity::generate());
        for (int i = 0; i < 2; ++i) {
            auto got = r.read(span<byte>(buf, 16));
            ASSERT_FALSE(got.has_value());
            EXPECT_EQ(got.error().code(), make_error_code(crypto::errc::authentication));
            EXPECT_NE(std::string(got.error().message().as_string_view()).find("no identity matched"), std::string::npos);
        }
    }
}

// The secrets of a stream are let go of when its work ends, not left to the
// collector's sweep (RULES 3.17): the reader's identity and passphrase once
// the header is read, its opener at the end of the stream or its first
// error; the writer's sealer at close
TEST(CryptoAgeHandles_Tests, TheSecretsAreLetGoOfWhenTheWorkEnds) {
    byte buf[4];
    {
        io::buffer in(file_of("secret plaintext"));
        const age::reader r(io::reader(in), the_identity());
        EXPECT_TRUE(state_of(r).id.has_value());
        ASSERT_EQ(r.read(span<byte>(buf, 4)).value(), 4u);
        EXPECT_FALSE(state_of(r).id.has_value());
        EXPECT_FALSE(state_of(r).passphrase.has_value());
        ASSERT_TRUE(r.read_all().has_value());
        EXPECT_FALSE(state_of(r).opener.has_value());
    }
    {
        auto file = file_of(std::string(100000, 'p'));
        file[file.size() - 3] ^= byte(1);   // the last chunk damaged
        io::buffer in(file);
        const age::reader r(io::reader(in), the_identity());
        EXPECT_FALSE(r.read_all().has_value());
        EXPECT_FALSE(state_of(r).opener.has_value());
    }
    {
        io::buffer in;   // an empty stream: the identity let go of with its error
        const age::reader r(io::reader(in), the_identity());
        EXPECT_FALSE(r.read(span<byte>(buf, 4)).has_value());
        EXPECT_FALSE(state_of(r).id.has_value());
    }
    {
        io::buffer out;
        auto w = age::writer::with_passphrase(io::writer(out), bytes_of("pw"), 4);
        io::buffer in;
        auto r = age::reader::with_passphrase(io::reader(in), bytes_of("pw"));
        EXPECT_TRUE(state_of(r).passphrase.has_value());
        EXPECT_FALSE(r.read(span<byte>(buf, 4)).has_value());
        EXPECT_FALSE(state_of(r).passphrase.has_value());
        ASSERT_TRUE(w.write("x").has_value());
        EXPECT_TRUE(state_of(w).sealer.has_value());
        ASSERT_TRUE(w.close().has_value());
        EXPECT_FALSE(state_of(w).sealer.has_value());
    }
}

// The buffers a state keeps are freed when the stream's work ends, not left
// to the sweep: the reader's plaintext, header and async block at the read
// that answers the end or the failure; the writer's pending bytes at close.
// Until then the writer keeps one block, a piece's room, for every later
// write, a large one included (age_state.h: drop_buffers, let_go_of_pending)
TEST(CryptoAgeHandles_Tests, TheBuffersAreFreedWhenTheWorkEnds) {
    const std::string big(300000, 'b');   // more than four chunks of 64 KiB
    {
        io::buffer in(file_of(big));
        const age::reader r(io::reader(in), the_identity());
        Block b;
        ASSERT_TRUE(r.async_read(b.out()).wait().has_value());
        EXPECT_TRUE(state_of(r).block);   // the first async read made it
        EXPECT_GT(state_of(r).plain.capacity(), 0u);
        auto rest = r.read_all();
        ASSERT_TRUE(rest.has_value());
        EXPECT_EQ(rest->size() + b.block->size(), big.size());
        EXPECT_EQ(r.read(span<byte>(b.block->data(), 1)).value(), 0u);
        EXPECT_FALSE(state_of(r).block);
        EXPECT_EQ(state_of(r).plain.capacity(), 0u);
        EXPECT_EQ(state_of(r).head.capacity(), 0u);
    }
    {
        auto file = file_of(big);
        file[file.size() - 3] ^= byte(1);   // the last chunk damaged
        io::buffer in(file);
        const age::reader r(io::reader(in), the_identity());
        EXPECT_FALSE(r.read_all().has_value());
        EXPECT_EQ(state_of(r).plain.capacity(), 0u);
        EXPECT_EQ(state_of(r).head.capacity(), 0u);
    }
    {
        io::buffer out;
        const age::writer w(io::writer(out), the_identity().to_recipient());
        ASSERT_TRUE(w.write("small").has_value());
        const size_t small = state_of(w).pending.capacity();
        EXPECT_LE(small, size_t(2) * (64 * 1024 + 16));   // kept for the next write
        ASSERT_TRUE(w.write(bytes_of(big)).has_value());
        const size_t kept = state_of(w).pending.capacity();   // a piece's block, kept to close
        EXPECT_GE(kept, sgcl::crypto::age::detail::WriterState::PieceRoom);
        EXPECT_LE(kept, 2 * sgcl::crypto::age::detail::WriterState::PieceRoom);
        EXPECT_TRUE(state_of(w).pending.empty());
        ASSERT_TRUE(w.close().has_value());
        EXPECT_EQ(state_of(w).pending.capacity(), 0u);
        EXPECT_EQ(age::decrypt(out.data(), the_identity()).value().size(), 5 + big.size());
    }
    async::scheduler::stop();
}

// The synchronous write seals and writes in pieces of two chunks into one
// block that the writer keeps: the first piece seals one chunk (the second
// waits for more) into a block of its size, every later piece two, from a
// block of two sealed chunks made once — pieces 2 to 16 of two 1 MiB
// writes are handed to the sink from the same address, and the bytes are
// the file. On 71adf9072 a piece's block grew by doubling past the bound
// let_go_of_pending kept, so every piece after the first freed its block
// and the next made a new one (16 sink writes from 16 blocks)
TEST(CryptoAgeHandles_Tests, ALargeWriteKeepsOneBlock) {
    struct Recorder {
        using families = sgcl::families<io::family::writer>;
        vector<byte> file;
        vector<uintptr_t> blocks;   // the address of every write's bytes

        expected<size_t, io::error> write(span<const byte> b) {
            blocks.push_back(reinterpret_cast<uintptr_t>(b.data()));
            file.insert(file.end(), b.begin(), b.end());
            return b.size();
        }
    };
    std::string plain(size_t(1) << 20, '\0');
    for (size_t i = 0; i < plain.size(); ++i) {
        plain[i] = char(i * 131 + (i >> 9));
    }
    tracked_ptr<Recorder> sink = make_tracked<Recorder>();
    const age::writer w(io::writer(sink), the_identity().to_recipient());
    for (int k = 0; k < 2; ++k) {
        ASSERT_TRUE(w.write(bytes_of(plain)).has_value());
        ASSERT_EQ(sink->blocks.size(), size_t(8) * (k + 1));   // pieces of two chunks: 8 a write
    }
    for (size_t i = 2; i < sink->blocks.size(); ++i) {
        EXPECT_EQ(sink->blocks[i], sink->blocks[1]) << "piece " << i + 1;
    }
    ASSERT_TRUE(w.close().has_value());
    EXPECT_EQ(state_of(w).pending.capacity(), 0u);   // freed at close
    auto back = age::decrypt(span<const byte>(sink->file.data(), sink->file.size()), the_identity());
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(text(span<const byte>(back->data(), back->size())), plain + plain);
}

// A failure half-way, the writer's (RULES §4 "Errors", 3.17): its sink
// fails its second write, the one of the first sealed chunk. The writer
// keeps that error — every later write returns it and writes nothing, close
// returns it, again and again, last_error() shows it (none before it, and
// none after a close that succeeds) — and let go of the sealer (the payload key,
// the plaintext not yet sealed) and its pending bytes at the error. On
// 8bfdc78a0 the sealer stayed until the sweep and a later write went
// through to the sink
TEST(CryptoAgeHandles_Tests, AWriterKeepsTheFirstErrorOfItsSink) {
    const vector<byte> big = managed_bytes(std::string(70000, 'w'));   // more than a chunk: the write seals one
    const vector<byte> small = managed_bytes("s");
    for (bool async_form : {false, true}) {
        SCOPED_TRACE(async_form ? "async" : "sync");
        tracked_ptr<FailingSink> sink = make_tracked<FailingSink>();
        const age::writer w(io::writer(sink), the_identity().to_recipient());
        auto write = [&](const vector<byte>& d) {
            return async_form ? w.async_write(d.as_slice()).wait() : w.write(span<const byte>(d.data(), d.size()));
        };
        auto close = [&] {
            return async_form ? w.async_close().wait() : w.close();
        };
        ASSERT_TRUE(write(small).has_value());   // the header written: the sink's first write
        EXPECT_EQ(sink->writes, 1);
        EXPECT_FALSE(w.last_error().has_value());
        auto failed = write(big);
        ASSERT_FALSE(failed.has_value());
        EXPECT_EQ(failed.error().code(), std::make_error_code(std::errc::io_error));
        EXPECT_EQ(sink->writes, 2);
        ASSERT_TRUE(w.last_error().has_value());
        EXPECT_EQ(w.last_error()->code(), failed.error().code());
        EXPECT_EQ(std::string(w.last_error()->op().as_string_view()), "sink write");
        EXPECT_FALSE(state_of(w).sealer.has_value());   // the key let go of at the error
        EXPECT_EQ(state_of(w).pending.capacity(), 0u);
        for (int i = 0; i < 2; ++i) {
            auto later = write(big);   // would seal and write a chunk
            ASSERT_FALSE(later.has_value());
            EXPECT_EQ(later.error().code(), failed.error().code());
            EXPECT_EQ(std::string(later.error().op().as_string_view()), "sink write");
            auto shut = close();
            ASSERT_FALSE(shut.has_value());
            EXPECT_EQ(shut.error().code(), failed.error().code());
        }
        EXPECT_EQ(sink->writes, 2);   // nothing written after the error
        EXPECT_FALSE(state_of(w).sealer.has_value());
        ASSERT_TRUE(age::writer(w).last_error().has_value());   // a copy is the same writer
        EXPECT_EQ(age::writer(w).last_error()->code(), failed.error().code());
    }
    {
        io::buffer out;
        const age::writer ok(io::writer(out), the_identity().to_recipient());
        ASSERT_TRUE(ok.write(span<const byte>(small.data(), small.size())).has_value());
        ASSERT_TRUE(ok.close().has_value());
        EXPECT_FALSE(ok.last_error().has_value());
    }
    // the error at close's own write: kept, close again returns it
    tracked_ptr<FailingSink> sink = make_tracked<FailingSink>();
    const age::writer w(io::writer(sink), the_identity().to_recipient());
    ASSERT_TRUE(w.write(span<const byte>(small.data(), small.size())).has_value());
    auto shut = w.close();
    ASSERT_FALSE(shut.has_value());
    EXPECT_EQ(shut.error().code(), std::make_error_code(std::errc::io_error));
    ASSERT_TRUE(w.last_error().has_value());
    EXPECT_EQ(w.last_error()->code(), shut.error().code());
    EXPECT_EQ(state_of(w).pending.capacity(), 0u);
    auto again = w.close();
    ASSERT_FALSE(again.has_value());
    EXPECT_EQ(again.error().code(), shut.error().code());
    async::scheduler::stop();
}

// A failure half-way, the reader's (RULES §4 "Errors", 3.17): its source
// fails. The reader keeps that error — every later read returns it and
// reads the source no more — and let go of the identity or the passphrase
// (a failure before the header ends) or the payload key (after it) at the
// error. On 8bfdc78a0 the identity stayed until the sweep and the next read
// read the source again
TEST(CryptoAgeHandles_Tests, AReaderKeepsTheFirstErrorOfItsSource) {
    std::string plain(200000, 'r');
    const vector<byte> file = file_of(plain);
    byte buf[4096];
    for (bool async_form : {false, true}) {
        SCOPED_TRACE(async_form ? "async" : "sync");
        tracked_ptr<array<byte, 4096>> block = make_tracked<array<byte, 4096>>();
        // its first read fails: the identity let go of, and the passphrase
        for (bool passphrase : {false, true}) {
            tracked_ptr<FailingSource> source = make_tracked<FailingSource>();
            source->file = passphrase ? age::encrypt_with_passphrase(bytes_of("x"), bytes_of("pw"), {.work_factor = 4}) : file;
            const age::reader r = passphrase ? age::reader::with_passphrase(io::reader(source), bytes_of("pw"))
                                             : age::reader(io::reader(source), the_identity());
            auto read = [&] {
                return async_form ? r.async_read(slice<byte>(block, block->data(), block->size())).wait() : r.read(span<byte>(buf, sizeof buf));
            };
            for (int i = 0; i < 2; ++i) {
                auto got = read();
                ASSERT_FALSE(got.has_value());
                EXPECT_EQ(got.error().code(), std::make_error_code(std::errc::io_error));
                EXPECT_EQ(std::string(got.error().op().as_string_view()), "source read");
            }
            EXPECT_EQ(source->failures, 1);   // the second read answered from the kept error
            EXPECT_FALSE(state_of(r).id.has_value());
            EXPECT_FALSE(state_of(r).passphrase.has_value());
        }
        // it fails after the header and a chunk: the payload key let go of
        tracked_ptr<FailingSource> source = make_tracked<FailingSource>();
        source->file = file;
        source->good = 100000;
        const age::reader r(io::reader(source), the_identity());
        size_t handed = 0;
        expected<size_t, io::error> got = 0;
        for (;;) {
            got = async_form ? r.async_read(slice<byte>(block, block->data(), block->size())).wait() : r.read(span<byte>(buf, sizeof buf));
            if (!got || *got == 0) {
                break;
            }
            handed += *got;
        }
        ASSERT_FALSE(got.has_value());
        EXPECT_EQ(got.error().code(), std::make_error_code(std::errc::io_error));
        EXPECT_EQ(handed, size_t(64 * 1024));   // the chunk a byte past it authenticated, no more
        EXPECT_FALSE(state_of(r).opener.has_value());
        EXPECT_EQ(state_of(r).plain.capacity(), 0u);
        auto again = r.read(span<byte>(buf, sizeof buf));
        ASSERT_FALSE(again.has_value());
        EXPECT_EQ(again.error().code(), got.error().code());
        EXPECT_EQ(source->failures, 1);
    }
    async::scheduler::stop();
}

// close() on a reader before its end (DESIGN 871): the identity or the key,
// what was not handed out and every buffer let go of at once; every later
// read is io::errc::closed, every later close succeeds; in stays open. Also
// before the first read, after the end, and through an io::reader made of
// the handle, which carries the closer
TEST(CryptoAgeHandles_Tests, AReaderClosedBeforeItsEnd) {
    const std::string big(300000, 'c');
    const auto closed = io::make_error_code(io::errc::closed);
    Block b;
    {
        io::buffer in(file_of(big));
        const age::reader r(io::reader(in), the_identity());
        ASSERT_EQ(value_of(r.async_read(b.out()).wait()), b.block->size());   // the block made, a chunk opened
        EXPECT_TRUE(state_of(r).opener.has_value());
        EXPECT_TRUE(state_of(r).block);
        EXPECT_GT(state_of(r).plain.size(), 0u);
        ASSERT_TRUE(r.close().has_value());
        EXPECT_FALSE(state_of(r).id.has_value());
        EXPECT_FALSE(state_of(r).opener.has_value());
        EXPECT_FALSE(state_of(r).block);
        EXPECT_EQ(state_of(r).plain.capacity(), 0u);
        EXPECT_EQ(state_of(r).head.capacity(), 0u);
        auto read = r.read(span<byte>(b.block->data(), 1));
        ASSERT_FALSE(read.has_value());
        EXPECT_EQ(read.error().code(), closed);
        auto async_read = r.async_read(b.out()).wait();
        ASSERT_FALSE(async_read.has_value());
        EXPECT_EQ(async_read.error().code(), closed);
        auto all = r.read_all();
        ASSERT_FALSE(all.has_value());
        EXPECT_EQ(all.error().code(), closed);
        EXPECT_TRUE(r.close().has_value());   // twice: nothing
        EXPECT_TRUE(r.async_close().wait().has_value());
        // in stays open: the source reads on where the reader left it
        byte rest[1];
        EXPECT_EQ(value_of(in.read(span<byte>(rest, 1))), 1u);
    }
    {
        io::buffer in(file_of("never read"));
        const age::reader r(io::reader(in), the_identity());
        EXPECT_TRUE(state_of(r).id.has_value());
        ASSERT_TRUE(r.async_close().wait().has_value());
        EXPECT_FALSE(state_of(r).id.has_value());   // the identity let go of before the header
        EXPECT_EQ(error_of(r.read(span<byte>(b.block->data(), 1))).code(), closed);
        io::buffer in2(file_of("never read"));
        auto p = age::reader::with_passphrase(io::reader(in2), bytes_of("pw"));
        EXPECT_TRUE(state_of(p).passphrase.has_value());
        ASSERT_TRUE(p.close().has_value());
        EXPECT_FALSE(state_of(p).passphrase.has_value());
    }
    {
        io::buffer in(file_of("to the end"));
        const age::reader r(io::reader(in), the_identity());
        ASSERT_EQ(text(value_of(r.read_all())), "to the end");
        ASSERT_TRUE(r.close().has_value());   // after the end: still fine
        EXPECT_EQ(error_of(r.read(span<byte>(b.block->data(), 1))).code(), closed);
    }
    {
        io::buffer in(file_of("through a value"));
        const age::reader r(io::reader(in), the_identity());
        const io::reader value(r);
        EXPECT_TRUE(value.has_close());
        ASSERT_TRUE(value.close().has_value());
        EXPECT_FALSE(state_of(r).id.has_value());
        EXPECT_EQ(error_of(r.read(span<byte>(b.block->data(), 1))).code(), closed);
        EXPECT_TRUE(value.async_close().wait().has_value());
    }
    async::scheduler::stop();
}

// The buffers a state keeps are managed memory, which the collector counts
// and its trigger sees (RULES 3.2): a reader left after one byte of a long
// file retains its plaintext chunk and the opener's (at least two chunks,
// 128 KiB), a writer left after a chunk's write its pending bytes and the
// sealer's buffer. On 8bfdc78a0 they were plain memory: the state retained
// its 888 or 136 bytes and little else
TEST(CryptoAgeHandles_Tests, TheBuffersAreManagedMemory) {
    io::buffer in(file_of(std::string(300000, 'm')));   // held here: not the state's to retain
    const age::reader r(io::reader(in), the_identity());
    byte one[1];
    ASSERT_EQ(value_of(r.read(span<byte>(one, 1))), 1u);
    EXPECT_GE(collector::get_retained(&state_of(r)).bytes, size_t(2) * 64 * 1024);
    io::buffer out;
    const age::writer w(io::writer(out), the_identity().to_recipient());
    const vector<byte> data = managed_bytes(std::string(70000, 'n'));
    ASSERT_TRUE(w.write(span<const byte>(data.data(), data.size())).has_value());
    EXPECT_GE(collector::get_retained(&state_of(w)).bytes, size_t(64) * 1024);
}

// The form a thread uses: a reader on this thread's stack driven by
// async_read(…).wait() — the task runs on a worker — and then by read to the
// end. The worker writes the reader's state, never this stack: a build with
// assertions checks every tracked word stored (RULES 3.1, DESIGN 866). On
// c71907527 the worker stored the reader's members on this stack (the error
// of the damaged stream below, the identity let go of at the header)
TEST(CryptoAgeHandles_Tests, AReaderOnAThreadsStackDrivenByItsTaskForm) {
    std::string plain;
    for (int i = 0; i < 9000; ++i) {
        plain += "line " + std::to_string(i) + "\n";
    }
    tracked_ptr<array<byte, 1000>> block = make_tracked<array<byte, 1000>>();
    {
        io::buffer in(file_of(plain));
        age::reader r(io::reader(in), the_identity());
        auto first = r.async_read(slice<byte>(block, block->data(), block->size())).wait();
        ASSERT_TRUE(first.has_value());
        std::string got(reinterpret_cast<const char*>(block->data()), *first);
        for (;;) {
            auto n = r.read(span<byte>(block->data(), block->size()));
            ASSERT_TRUE(n.has_value());
            if (*n == 0) {
                break;
            }
            got.append(reinterpret_cast<const char*>(block->data()), *n);
        }
        EXPECT_EQ(got, plain);
    }
    {
        auto file = file_of(plain);
        file[5] ^= byte(1);   // the header damaged: the error at the first read, on the worker
        io::buffer in(file);
        age::reader r(io::reader(in), the_identity());
        auto first = r.async_read(slice<byte>(block, block->data(), block->size())).wait();
        ASSERT_FALSE(first.has_value());
        auto again = r.read(span<byte>(block->data(), block->size()));
        ASSERT_FALSE(again.has_value());
        EXPECT_EQ(again.error().code(), first.error().code());
    }
    {
        io::buffer out;
        age::writer w(io::writer(out), the_identity().to_recipient());
        ASSERT_TRUE(w.async_write(slice<const byte>(block, block->data(), 10)).wait().has_value());
        ASSERT_TRUE(w.async_close().wait().has_value());
        EXPECT_EQ(age::decrypt(out.data(), the_identity()).value().size(), 10u);
    }
    async::scheduler::stop();
}
