//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's writers on io's synchronous contract (DESIGN 833, 837):
// rotating_file::write and audit_file::write take span<const byte>, and so
// does the writer an empty io::writer gives a logger. Memory without an
// owner (a stack array, a std::vector) is written through the full class,
// through an io::writer value of the handle (the state's primitive) and
// through a function over the family. The boundaries: an empty span, a
// write after close, a rotation that fails under a span write (the record
// kept, the write not failed: DESIGN 543), an audit line in two spans
// (held until its newline), and the empty writer's refusal.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/stream.h>
#include <sgcl/slog/audit.h>
#include <sgcl/slog/logger.h>
#include <sgcl/slog/rotating_file.h>

#include <cstring>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

using namespace sgcl;

namespace {
    // The primitives by their exact signature: each cast compiles only for
    // a member that takes span<const byte> (never a slice reached by a
    // conversion)
    using RotatingWrite = expected<size_t, io::error> (slog::rotating_file::*)(span<const byte>) const;
    using AuditWrite = expected<size_t, io::error> (slog::audit_file::*)(span<const byte>) const;
    using NoWriterWrite = expected<size_t, io::error> (slog::detail::NoWriter::*)(span<const byte>) const noexcept;
    [[maybe_unused]] constexpr RotatingWrite rotating_write = &slog::rotating_file::write;
    [[maybe_unused]] constexpr AuditWrite audit_write = &slog::audit_file::write;
    [[maybe_unused]] constexpr NoWriterWrite no_writer_write = &slog::detail::NoWriter::write;

    // The static form: the full class, its own primitive called by name
    template<class W>
    requires req::declares<W, io::family::writer>
    expected<size_t, io::error> write_through_class(const W& w, span<const byte> b) {
        return w.write(b);
    }

    span<const byte> bytes_of(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text_of(const std::string& path) {
        auto t = io::read_text(string(path));
        return t ? std::string(t->as_string_view()) : std::string("<none>");
    }

    crypto::ed25519::private_key test_key() {
        const std::vector<uint8_t> seed(32, 9);
        return crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), seed.size())).value();
    }
}

static_assert(req::declares<slog::rotating_file, io::family::writer> && req::declares<slog::audit_file, io::family::writer>);
static_assert(req::declares<slog::detail::NoWriter, io::family::writer>);

// Bytes without an owner, from the stack and from a std::vector, written
// whole through the handle, an io::writer value and the family's form; the
// size counts them; an empty span writes nothing and answers 0
TEST(SlogSpanContract_Tests, ARotatingFileWritesSpansWithoutAnOwner) {
    sgcl_test::TempDir dir("sgcl-slog-span");
    const std::string path = dir.str() + "/app.log";
    auto f = slog::rotating_file::open(string(path));
    ASSERT_TRUE(f);
    char stack[] = "from the stack\n";
    auto a = f->write(span<const byte>(reinterpret_cast<const byte*>(stack), sizeof stack - 1));
    ASSERT_TRUE(a);
    EXPECT_EQ(*a, sizeof stack - 1);
    const std::string held = "from a std::string\n";
    std::vector<byte> vec(held.size());
    std::memcpy(vec.data(), held.data(), held.size());
    io::writer value(*f);
    auto b = value.write(span<const byte>(vec));
    ASSERT_TRUE(b);
    EXPECT_EQ(*b, vec.size());
    const std::string third = "through the family\n";
    auto c = write_through_class(*f, bytes_of(third));
    ASSERT_TRUE(c);
    EXPECT_EQ(*c, third.size());
    const std::string want = std::string(stack) + held + third;
    EXPECT_EQ(f->size(), want.size());
    auto e = f->write(span<const byte>());
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, 0u);
    auto ev = value.write(span<const byte>());
    ASSERT_TRUE(ev);
    EXPECT_EQ(*ev, 0u);
    EXPECT_EQ(f->size(), want.size());
    ASSERT_TRUE(f->close());
    EXPECT_EQ(text_of(path), want);
}

// After close a span write is errc::closed, an empty one too, and the file
// keeps what it had
TEST(SlogSpanContract_Tests, ASpanWriteAfterCloseIsClosed) {
    sgcl_test::TempDir dir("sgcl-slog-span");
    const std::string path = dir.str() + "/app.log";
    auto f = slog::rotating_file::open(string(path));
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write(bytes_of("kept\n")));
    ASSERT_TRUE(f->close());
    auto w = f->write(bytes_of("dropped\n"));
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_closed());
    auto e = f->write(span<const byte>());
    ASSERT_FALSE(e);
    EXPECT_TRUE(e.error().is_closed());
    EXPECT_EQ(text_of(path), "kept\n");
}

// A rotation refused (the directory read-only) under span writes past
// max_size: every write succeeds and its bytes stay in the file it had
// (DESIGN 543), and the next write once the directory is writable rotates
TEST(SlogSpanContract_Tests, ARotationThatFailsKeepsTheSpanWrites) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes a read-only directory";
    }
    sgcl_test::TempDir dir("sgcl-slog-span");
    const std::string path = dir.str() + "/app.log";
    auto f = slog::rotating_file::open(string(path), {.max_size = 64, .keep = 0});
    ASSERT_TRUE(f);
    const std::string line(40, 'x');
    std::string want;
    char one[41];
    std::memcpy(one, line.data(), 39);
    one[39] = '\n';
    ASSERT_TRUE(f->write(span<const byte>(reinterpret_cast<const byte*>(one), 40)));
    want.append(one, 40);
    ASSERT_EQ(::chmod(dir.str().c_str(), 0555), 0);
    for (int i = 0; i < 3; ++i) {
        auto w = f->write(span<const byte>(reinterpret_cast<const byte*>(one), 40));   // past 64: the rotation refused, the record kept
        EXPECT_TRUE(w);
        if (w) {
            EXPECT_EQ(*w, 40u);
        }
        want.append(one, 40);
    }
    ASSERT_EQ(::chmod(dir.str().c_str(), 0755), 0);
    EXPECT_EQ(text_of(path), want);
    EXPECT_EQ(f->size(), want.size());
    ASSERT_TRUE(f->write(bytes_of("after\n")));   // rotated now
    EXPECT_EQ(text_of(path), "after\n");
    ASSERT_TRUE(f->close());
}

// An audit line given in two spans of stack memory is held until its
// newline and chained once; an empty span takes nothing and chains
// nothing; through an io::writer value the same; after close, closed
TEST(SlogSpanContract_Tests, AnAuditFileWritesSpansWithoutAnOwner) {
    sgcl_test::TempDir dir("sgcl-slog-span");
    const std::string path = dir.str() + "/audit.log";
    auto key = test_key();
    auto pub = key.public_key();
    auto a = slog::audit_file::open(string(path), std::move(key), {.checkpoint_every = 0, .checkpoint_after = duration::zero(), .sync = false});
    ASSERT_TRUE(a);
    char head[] = "{\"msg\":\"in two";
    char tail[] = " spans\"}\n";
    auto h = a->write(span<const byte>(reinterpret_cast<const byte*>(head), sizeof head - 1));
    ASSERT_TRUE(h);
    EXPECT_EQ(*h, sizeof head - 1);
    EXPECT_EQ(a->sequence(), 0u);   // held: no newline yet
    auto t = a->write(span<const byte>(reinterpret_cast<const byte*>(tail), sizeof tail - 1));
    ASSERT_TRUE(t);
    EXPECT_EQ(*t, sizeof tail - 1);
    EXPECT_EQ(a->sequence(), 1u);
    auto e = a->write(span<const byte>());
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, 0u);
    EXPECT_EQ(a->sequence(), 1u);
    io::writer value(*a);
    const std::string second = "{\"msg\":\"through the value\"}\n";
    std::vector<byte> vec(second.size());
    std::memcpy(vec.data(), second.data(), second.size());
    auto v = value.write(span<const byte>(vec));
    ASSERT_TRUE(v);
    EXPECT_EQ(*v, vec.size());
    EXPECT_EQ(a->sequence(), 2u);
    ASSERT_TRUE(a->close());
    auto after = a->write(bytes_of("{\"msg\":\"late\"}\n"));
    ASSERT_FALSE(after);
    EXPECT_TRUE(after.error().is_closed());
    auto r = slog::verify_audit(string(path), pub);
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->broken);
    EXPECT_FALSE(r->tail_cut);
    EXPECT_GE(r->records, 2u);   // the two records and the final checkpoint
    const std::string text = text_of(path);
    EXPECT_NE(text.find("in two spans"), std::string::npos);
    EXPECT_NE(text.find("through the value"), std::string::npos);
    EXPECT_EQ(text.find("late"), std::string::npos);
}

// The writer of an empty io::writer refuses every span, an empty one too
TEST(SlogSpanContract_Tests, TheEmptyWritersSpanWriteIsRefused) {
    auto e = slog::detail::no_writer.write(span<const byte>());
    ASSERT_FALSE(e);
    EXPECT_TRUE(e.error().is_closed());
    char some[] = "x";
    auto w = slog::detail::no_writer.write(span<const byte>(reinterpret_cast<const byte*>(some), 1));
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_closed());
}
