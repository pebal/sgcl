//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: the family of the streams that close (DESIGN 661, 763, RULES §4 "Shared
// interfaces"): every stream of the library with close() declares
// io::family::closer and meets its contract (async_close where it has one);
// a type of the program's declares the family too (membership is nominal);
// a stream with nothing to close does not. The members of the other modules: tests/compress/closers.cpp,
// tests/crypto/closers.cpp, tests/encoding/closers.cpp, tests/net/closers.cpp,
// tests/slog/closers.cpp.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/file.h>
#include <sgcl/io/follow.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/os.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/serial.h>
#include <sgcl/io/stream.h>

#include <concepts>

#include <stdexcept>
#include <string>

using namespace sgcl;

// The structural questions the contract answers, and the async half, which is no family
template<class T>
constexpr bool has_close = io::family::closer::contract<std::remove_cvref_t<T>>;

template<class T>
concept has_async_close = requires(std::remove_cvref_t<T>& t) { { t.async_close() } -> std::same_as<async::task<expected<void, io::error>>>; };

namespace {
    // The program's own: the line and the methods
    struct ProgramCloser {
        using families = sgcl::families<io::family::closer, io::family::writer>;

        size_t write(span<const byte> b) {
            return b.size();
        }

        expected<void, io::error> close() {
            ++closes;
            return {};
        }

        async::task<expected<void, io::error>> async_close() noexcept {
            ++closes;
            co_return expected<void, io::error>();
        }

        int closes = 0;
    };

    // A close of another shape: not a closer
    struct VoidClose {
        void close() {}
    };

    template<class T>
    constexpr bool declares = sgcl::req::declares<T, io::family::closer>;

    // What a function of the program's over any stream that closes looks
    // like: it takes the family and closes what it is given
    expected<void, io::error> close_it(sgcl::req::declares<io::family::closer> auto& c) {
        return c.close();
    }
}

// Every member: it declares the family and meets the contract
static_assert(declares<io::reader> && has_async_close<io::reader>);
static_assert(declares<io::writer> && has_async_close<io::writer>);
static_assert(declares<io::stream> && has_async_close<io::stream>);
static_assert(declares<io::buffered_reader> && has_async_close<io::buffered_reader>);
static_assert(declares<io::buffered_writer> && has_async_close<io::buffered_writer>);
static_assert(declares<io::file> && !has_async_close<io::file>);
static_assert(declares<io::fs_file> && !has_async_close<io::fs_file>);
static_assert(declares<io::pty> && !has_async_close<io::pty>);
static_assert(declares<io::serial_port> && !has_async_close<io::serial_port>);

// Through a reference and a const one (cv and references stripped)
static_assert(declares<io::file&> && declares<const io::file&> && declares<const io::buffered_writer&>);

// The program's: the line and the methods; a line without the contract, and
// a close of another shape, are no closers
static_assert(declares<ProgramCloser> && has_async_close<ProgramCloser>);
static_assert(!declares<VoidClose> && !has_close<VoidClose>);

// Streams with nothing to close, and what is no stream: outside the family.
// io::follower's close() gives nothing (it stops the following, there is no
// error to report), so it is not a closer either
static_assert(!declares<io::buffer> && !has_close<io::buffer>);
static_assert(!declares<io::discard_writer> && !has_close<io::discard_writer>);
static_assert(!declares<io::limit_reader> && !has_close<io::limit_reader>);
static_assert(!declares<io::standard_stream> && !has_close<io::standard_stream>);
static_assert(!declares<io::follower> && !has_close<io::follower>);
static_assert(!declares<int>);

// The declaration adds no state: the handles stay one word
static_assert(sizeof(io::file) == sizeof(void*) && sizeof(io::fs_file) == sizeof(void*) && sizeof(io::pty) == sizeof(void*));
static_assert(sizeof(io::buffered_reader) == sizeof(void*) && sizeof(io::buffered_writer) == sizeof(void*));

// A function over any closer closes each member as its own close does: the
// buffered writer flushes into the buffer and is closed, the file's
// descriptor is given back, a writer of the program's is closed through an
// io::writer and directly
TEST(IoClosers_Tests, AFunctionOverAnyCloserClosesEachMember) {
    sgcl_test::TempDir dir("sgcl-closers");
    io::buffer out;
    io::buffered_writer w(out);
    ASSERT_TRUE(w.write("kept until the close"));
    EXPECT_EQ(out.size(), 0u);
    ASSERT_TRUE(close_it(w));
    EXPECT_TRUE(w.is_closed());
    EXPECT_EQ(out.text(), "kept until the close");

    auto f = io::create(dir.str() + "/f");
    ASSERT_TRUE(f);
    ASSERT_TRUE(close_it(*f));
    EXPECT_TRUE(f->is_closed());

    tracked_ptr<ProgramCloser> own = make_tracked<ProgramCloser>();   // a program's stream: made with make_tracked
    io::writer held(own);
    ASSERT_TRUE(close_it(held));
    ASSERT_TRUE(close_it(*own));
    EXPECT_EQ(own->closes, 2);
}

// The boundaries of the members' close the family names: a default-constructed
// io::reader and io::writer hold no stream, and close() throws logic_error at
// the call, async_close before a task is made (DESIGN 781); a second close of
// a file and of a buffered writer gives what the first gave (success)
TEST(IoClosers_Tests, EmptyAndSecondCloses) {
    io::reader r;
    io::writer w;
    EXPECT_THROW((void)close_it(r), std::logic_error);
    EXPECT_THROW((void)close_it(w), std::logic_error);
    EXPECT_THROW((void)r.async_close(), std::logic_error);
    EXPECT_THROW((void)w.async_close(), std::logic_error);

    sgcl_test::TempDir dir("sgcl-closers");
    auto f = io::create(dir.str() + "/f");
    ASSERT_TRUE(f);
    ASSERT_TRUE(close_it(*f));
    EXPECT_TRUE(close_it(*f));

    io::buffer out;
    io::buffered_writer b(out);
    ASSERT_TRUE(close_it(b));
    EXPECT_TRUE(close_it(b));
}
