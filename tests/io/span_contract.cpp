//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: the synchronous primitives take a span (DESIGN 833) — read(span<byte>),
// read_full(span<byte>), read_at(span<byte>, offset), write(span<const byte>),
// write_at(span<const byte>, offset) — in the contracts, the interface values,
// the providers and the functions, while the asynchronous forms keep a slice
// by value. Memory without an owner (a stack array, a std::vector, a secret's
// bytes) goes through every synchronous form with no copy and no slice made;
// a class with the asynchronous half alone is read and written synchronously
// through a managed block the value lends its task (the bounce); write_file
// and append_file write a crypto::secret_bytes from where it lies.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/os.h>
#include <sgcl/io/stream.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    namespace F = io::family;
    using sgcl::req::declares;

    std::string chars(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    template<size_t N>
    std::array<byte, N> array_of(const char (&s)[N + 1]) {
        std::array<byte, N> a{};
        std::memcpy(a.data(), s, N);
        return a;
    }

    std::vector<byte> vector_of(std::string_view s) {
        std::vector<byte> v(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    // The patterned bytes of a large write: every position its own value mod 251
    std::vector<byte> pattern(size_t n) {
        std::vector<byte> v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = byte(i % 251);
        }
        return v;
    }

    // The minimal classes of a program that give only the span contract
    struct SpanReader {
        using families = sgcl::families<F::reader>;

        std::string text;
        size_t pos = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min(out.size(), text.size() - pos);
            std::memcpy(out.data(), text.data() + pos, k);
            pos += k;
            return k;
        }
    };

    struct SpanWriter {
        using families = sgcl::families<F::writer>;

        std::string got;

        expected<size_t, io::error> write(span<const byte> in) {
            got.append(chars(in));
            return in.size();
        }
    };

    struct SpanReaderAt {
        using families = sgcl::families<F::reader_at>;

        std::string text;

        expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) {
            if (offset >= text.size()) {
                return size_t(0);
            }
            size_t k = std::min<size_t>(out.size(), text.size() - offset);
            std::memcpy(out.data(), text.data() + offset, k);
            return k;
        }

        expected<uint64_t, io::error> stream_size() {
            return text.size();
        }
    };

    struct SpanWriterAt {
        using families = sgcl::families<F::writer_at>;

        std::string got;

        expected<size_t, io::error> write_at(span<const byte> in, uint64_t offset) {
            if (got.size() < offset + in.size()) {
                got.resize(offset + in.size(), '.');
            }
            std::memcpy(got.data() + offset, in.data(), in.size());
            return in.size();
        }
    };

    // A reader and a writer with the asynchronous half alone: the value's
    // synchronous read and write wait for its task on a managed block.
    // Each notes whether every slice it was given had an owner
    struct AsyncOnlyReader {
        using families = sgcl::families<F::reader>;

        std::vector<byte> data;
        size_t pos = 0;
        size_t piece = SIZE_MAX;   // at most this many bytes a call
        bool owned = true;
        size_t calls = 0;
        uintptr_t first_owner = 0;   // the owner of the first slice, as a number: compared, never followed
        bool one_owner = true;
        uintptr_t last_owner = 0;
        size_t block_bytes = 0;   // the room of each block the reads were given, at its first call: what the blocks cost
        size_t largest = 0;   // the largest slice a read was given

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            ++calls;
            largest = std::max(largest, out.size());
            owned = owned && (out.empty() || static_cast<bool>(out.owner()));
            const auto owner = reinterpret_cast<uintptr_t>(out.owner().get());
            first_owner = first_owner ? first_owner : owner;
            one_owner = one_owner && owner == first_owner;
            block_bytes += owner != last_owner ? out.size() : 0;
            last_owner = owner;
            size_t k = std::min({out.size(), piece, data.size() - pos});
            if (k) {
                std::memcpy(out.data(), data.data() + pos, k);
            }
            pos += k;
            co_return k;
        }
    };

    struct AsyncOnlyWriter {
        using families = sgcl::families<F::writer>;

        std::vector<byte> got;
        bool owned = true;
        size_t calls = 0;

        async::task<expected<size_t, io::error>> async_write(slice<const byte> in) {
            ++calls;
            owned = owned && (in.empty() || static_cast<bool>(in.owner()));
            got.insert(got.end(), in.begin(), in.end());
            co_return in.size();
        }
    };

    // The static form: the full class, its own primitive called by name
    template<class R>
    requires declares<R, F::reader>
    expected<size_t, io::error> read_through_class(R& r, span<byte> b) {
        return r.read(b);
    }

    template<class W>
    requires declares<W, F::writer>
    expected<size_t, io::error> write_through_class(W& w, span<const byte> b) {
        return w.write(b);
    }

    // A directory of its own per test, removed afterwards
    struct IoSpanContractFiles_Tests : testing::Test {
        // A std::string: the fixture is allocated by gtest with new, where a
        // tracked_ptr (a sgcl::string) may not live (The rules, 1)
        std::string _dir;

        void SetUp() override {
            auto d = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-io-*");
            ASSERT_TRUE(d) << d.error().message();
            _dir = d->str();
        }

        void TearDown() override {
            io::remove_all(string(_dir));
        }

        string at(const string& name) const {
            return io::path::join(string(_dir), name);
        }
    };
}

// The program's classes with only the span contract are members
static_assert(declares<SpanReader, F::reader> && declares<SpanWriter, F::writer>);
static_assert(declares<SpanReaderAt, F::reader_at> && declares<SpanWriterAt, F::writer_at>);
static_assert(declares<AsyncOnlyReader, F::reader> && declares<AsyncOnlyWriter, F::writer>);
static_assert(!declares<SpanReader, F::writer> && !declares<SpanWriter, F::reader>);

// The synchronous primitives of the values, the handles and the functions
// take a span: the exact signatures exist
using ValueRead = expected<size_t, io::error> (io::reader::*)(span<byte>) const;
using ValueWrite = expected<size_t, io::error> (io::writer::*)(span<const byte>) const;
using ValueReadAt = expected<size_t, io::error> (io::random_source::*)(span<byte>, uint64_t) const;
using FileRead = expected<size_t, io::error> (io::file::*)(span<byte>) const;
using FileWrite = expected<size_t, io::error> (io::file::*)(span<const byte>) const;
using FileReadAt = expected<size_t, io::error> (io::file::*)(span<byte>, uint64_t) const;
using FileWriteAt = expected<size_t, io::error> (io::file::*)(span<const byte>, uint64_t) const;
using StdWrite = expected<size_t, io::error> (io::standard_stream::*)(span<const byte>);
using FreeReadFull = expected<size_t, io::error> (*)(const io::reader&, span<byte>);
using WriteFile = expected<void, io::error> (*)(string_view, span<const byte>, io::permissions);
using WriteFileOptions = expected<void, io::error> (*)(string_view, span<const byte>, const io::write_options&);
using AppendFile = expected<void, io::error> (*)(string_view, span<const byte>, io::permissions);
static_assert(requires { static_cast<ValueRead>(&io::reader::read); static_cast<ValueRead>(&io::reader::read_full); });
static_assert(requires { static_cast<ValueWrite>(&io::writer::write); });
static_assert(requires { static_cast<ValueReadAt>(&io::random_source::read_at); });
static_assert(requires { static_cast<FileRead>(&io::file::read); static_cast<FileWrite>(&io::file::write); });
static_assert(requires { static_cast<FileReadAt>(&io::file::read_at); static_cast<FileWriteAt>(&io::file::write_at); });
static_assert(requires { static_cast<StdWrite>(&io::standard_stream::write); });
static_assert(requires { static_cast<FreeReadFull>(&io::read_full); });
static_assert(requires { static_cast<WriteFile>(&io::write_file); static_cast<WriteFileOptions>(&io::write_file); });
static_assert(requires { static_cast<AppendFile>(&io::append_file); });

// Memory without an owner passes every synchronous form; the asynchronous
// forms still ask for a slice (they keep the buffer until they complete)
static_assert(requires(const io::reader& r, std::array<byte, 4>& a, std::vector<byte>& v) { r.read(a); r.read(v); r.read_full(a); io::read_full(r, v); });
static_assert(requires(const io::writer& w, const std::vector<byte>& v, const crypto::secret_bytes& s) { w.write(v); w.write(s); io::write(w, v); io::write(w, s); });
static_assert(requires(io::buffer& b, const std::vector<byte>& v) { io::write(b, v); io::write(b, byte(1)); });
static_assert(requires(const string& p, const crypto::secret_bytes& s, const std::vector<byte>& v) { io::write_file(p, s); io::append_file(p, s); io::write_file(p, v); });
template<class W>
concept AsyncWritesSecret = requires(const W& w, const crypto::secret_bytes& s) { w.async_write(s); };
static_assert(!AsyncWritesSecret<io::writer>);   // a secret is never copied into a plain block

// Every primitive of the minimal classes, through the value and through the full class
TEST(IoSpanContract_Tests, TheMinimalClassesThroughTheValueAndTheFullClass) {
    std::array<byte, 5> stack{};
    io::reader value(make_tracked<SpanReader>(SpanReader{.text = "hello world"}));
    EXPECT_EQ(value_of(value.read(stack)), 5u);
    EXPECT_EQ(chars(stack), "hello");
    std::vector<byte> heap(6);
    EXPECT_EQ(value_of(value.read_full(heap)), 6u);
    EXPECT_EQ(chars(heap), " world");
    EXPECT_EQ(value_of(value.read(stack)), 0u);   // the end

    SpanReader plain{.text = "abc"};
    EXPECT_EQ(value_of(read_through_class(plain, stack)), 3u);
    EXPECT_EQ(chars(span<const byte>(stack).first(3)), "abc");

    auto w = make_tracked<SpanWriter>();
    tracked_ptr<SpanWriter> held(std::move(w));
    io::writer wv(held);
    auto bytes = array_of<3>("xyz");
    EXPECT_EQ(value_of(wv.write(bytes)), 3u);
    EXPECT_EQ(value_of(io::write(wv, vector_of("-v"))), 2u);
    EXPECT_EQ(value_of(io::write(wv, byte('!'))), 1u);
    EXPECT_EQ(held->got, "xyz-v!");

    SpanWriter sw;
    EXPECT_EQ(value_of(write_through_class(sw, bytes)), 3u);
    EXPECT_EQ(value_of(io::write(sw, vector_of("12"))), 2u);   // io::write over the full class
    EXPECT_EQ(value_of(io::write(sw, byte('#'))), 1u);
    EXPECT_EQ(value_of(io::write(sw, span<const byte>())), 0u);
    EXPECT_EQ(sw.got, "xyz12#");

    SpanReaderAt ra{.text = "0123456789"};
    std::array<byte, 4> four{};
    EXPECT_EQ(value_of(ra.read_at(four, 6)), 4u);
    EXPECT_EQ(chars(four), "6789");
    EXPECT_EQ(value_of(ra.read_at(four, 10)), 0u);
    SpanWriterAt wa;
    EXPECT_EQ(value_of(wa.write_at(four, 2)), 4u);
    EXPECT_EQ(wa.got, "..6789");
}

// A stack array and a std::vector through io's own members: a buffer as the
// full class and through the values, a file's four primitives, a random
// source, a stream and read_full
TEST_F(IoSpanContractFiles_Tests, OwnerlessBuffersThroughTheSynchronousForms) {
    io::buffer buf;
    auto stack = array_of<6>("buffer");
    EXPECT_EQ(value_of(buf.write(stack)), 6u);
    EXPECT_EQ(value_of(io::writer(buf).write(vector_of(" text"))), 5u);
    std::vector<byte> v(11);
    EXPECT_EQ(value_of(io::read_full(io::reader(buf), v)), 11u);
    EXPECT_EQ(chars(v), "buffer text");

    auto f = io::open(at("f"), io::open_flags::read | io::open_flags::write | io::open_flags::create);
    ASSERT_TRUE(f) << f.error().message();
    EXPECT_EQ(value_of(f->write(stack)), 6u);
    EXPECT_EQ(value_of(f->write_at(vector_of("BU"), 0)), 2u);
    std::array<byte, 6> back{};
    EXPECT_EQ(value_of(f->read_at(back, 0)), 6u);
    EXPECT_EQ(chars(back), "BUffer");
    EXPECT_EQ(value_of(f->seek(0, io::seek_from::begin)), 0u);
    std::vector<byte> whole(6);
    EXPECT_EQ(value_of(f->read(whole)), 6u);
    EXPECT_EQ(chars(whole), "BUffer");

    io::random_source rs(*f);
    std::array<byte, 3> three{};
    EXPECT_EQ(value_of(rs.read_at(three, 3)), 3u);
    EXPECT_EQ(chars(three), "fer");

    io::stream s(*f);
    EXPECT_EQ(value_of(s.write(vector_of("!"))), 1u);
    EXPECT_EQ(value_of(f->seek(0, io::seek_from::begin)), 0u);
    std::array<byte, 7> all{};
    EXPECT_EQ(value_of(s.read_full(all)), 7u);
    EXPECT_EQ(chars(all), "BUffer!");
    EXPECT_TRUE(f->close());

    // transform_reader's function gets the caller's memory as a span
    io::buffer src;
    ASSERT_TRUE(src.write(array_of<4>("abcd")));
    io::transform_reader up(io::reader(src), [](span<byte> b) {
        for (byte& c : b) {
            c = byte(std::to_integer<unsigned>(c) - 32);
        }
    });
    std::array<byte, 4> upper{};
    EXPECT_EQ(value_of(up.read(upper)), 4u);
    EXPECT_EQ(chars(upper), "ABCD");
}

// read_full on a span at its boundaries: empty, the end before the first
// byte, the end part way (the bytes at the front, the count in the error),
// exactly the buffer
TEST(IoSpanContract_Tests, ReadFullBoundaries) {
    io::buffer empty;
    std::array<byte, 4> a{};
    EXPECT_EQ(value_of(io::read_full(io::reader(empty), span<byte>())), 0u);
    EXPECT_EQ(value_of(io::read_full(io::reader(empty), a)), 0u);

    io::buffer three;
    ASSERT_TRUE(three.write(array_of<3>("xyz")));
    auto r = io::read_full(io::reader(three), a);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::unexpected_eof);
    EXPECT_EQ(r.error().count(), 3u);
    EXPECT_EQ(chars(span<const byte>(a).first(3)), "xyz");

    io::buffer four;
    ASSERT_TRUE(four.write(array_of<4>("wxyz")));
    EXPECT_EQ(value_of(four.read_full(a)), 4u);   // the provider's form on the full class
    EXPECT_EQ(chars(a), "wxyz");
}

// A class with async_read alone, read on this thread into memory without an
// owner: the value's task reads into a managed block, the bytes are copied
// back. An empty buffer, a short read, a large one past every pooled block
TEST(IoSpanContract_Tests, TheSynchronousReadOfAnAsyncOnlyClassBouncesThroughAManagedBlock) {
    auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = vector_of("bounced"), .piece = 4});
    tracked_ptr<AsyncOnlyReader> src(std::move(made));
    io::reader r(src);
    EXPECT_TRUE(!r.has_read() && r.has_async_read());

    EXPECT_EQ(value_of(r.read(span<byte>())), 0u);   // nothing asked: nothing read, the end not claimed
    std::array<byte, 7> stack{};
    stack.fill(byte('_'));
    EXPECT_EQ(value_of(r.read(stack)), 4u);   // the class's short read is the read's count
    EXPECT_EQ(chars(stack), "boun___");   // the rest of the caller's memory untouched
    EXPECT_EQ(value_of(r.read_full(span<byte>(stack).subspan(4))), 3u);
    EXPECT_EQ(chars(stack), "bounced");
    EXPECT_EQ(value_of(r.read(stack)), 0u);
    EXPECT_TRUE(src->owned);

    const size_t n = 300 * 1024;   // past the pooled 8 KB and 32 KB blocks
    auto big = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(n)});
    tracked_ptr<AsyncOnlyReader> bsrc(std::move(big));
    io::reader br(bsrc);
    std::vector<byte> out(n);
    EXPECT_EQ(value_of(br.read(out)), n);
    EXPECT_TRUE(out == bsrc->data);
    EXPECT_EQ(bsrc->calls, 1u);
    EXPECT_TRUE(bsrc->owned);
    async::scheduler::stop();
}

// A class with async_write alone, written on this thread from memory
// without an owner: the bytes are copied into a managed block the task holds
TEST(IoSpanContract_Tests, TheSynchronousWriteOfAnAsyncOnlyClassBouncesThroughAManagedBlock) {
    auto made = make_tracked<AsyncOnlyWriter>();
    tracked_ptr<AsyncOnlyWriter> dst(std::move(made));
    io::writer w(dst);
    EXPECT_TRUE(!w.has_write() && w.has_async_write());

    EXPECT_EQ(value_of(w.write(span<const byte>())), 0u);
    EXPECT_EQ(value_of(w.write(array_of<3>("abc"))), 3u);
    EXPECT_EQ(value_of(io::write(w, byte('d'))), 1u);
    EXPECT_EQ(value_of(io::write(w, "ef")), 2u);
    EXPECT_EQ(chars(dst->got), "abcdef");
    EXPECT_TRUE(dst->owned);

    const size_t n = 300 * 1024;
    const std::vector<byte> big = pattern(n);
    dst->got.clear();
    EXPECT_EQ(value_of(w.write(big)), n);
    EXPECT_TRUE(dst->got == big);
    EXPECT_TRUE(dst->owned);
    async::scheduler::stop();
}

// A secret's bytes written by write_file and append_file from where they
// lie (no copy into a buffer nobody zeroes), read back
TEST_F(IoSpanContractFiles_Tests, ASecretIsWrittenByWriteFileAndAppendFile) {
    crypto::secret_bytes key(32);
    span<byte> k = key.as_span();
    for (size_t i = 0; i < k.size(); ++i) {
        k[i] = byte(0xA0 + i);
    }
    ASSERT_TRUE(io::write_file(at("key"), key, io::permissions(0600)));
    auto back = io::read_file(at("key"));
    ASSERT_TRUE(back);
    ASSERT_EQ(back->size(), 32u);
    EXPECT_TRUE(std::equal(back->begin(), back->end(), k.begin()));

    ASSERT_TRUE(io::append_file(at("key"), key));
    back = io::read_file(at("key"));
    ASSERT_TRUE(back);
    ASSERT_EQ(back->size(), 64u);
    EXPECT_TRUE(std::equal(back->begin() + 32, back->end(), k.begin()));

    ASSERT_TRUE(io::write_file(at("key2"), key, io::write_options{}));   // the options form
    back = io::read_file(at("key2"));
    ASSERT_TRUE(back);
    EXPECT_EQ(back->size(), 32u);
}

// write_file and append_file on a span at their boundaries: an empty span
// makes an empty file, a write replaces what was there, an append to an
// absent file makes it, a directory that does not exist is an error
TEST_F(IoSpanContractFiles_Tests, WriteFileAndAppendFileOnASpan) {
    ASSERT_TRUE(io::write_file(at("e"), span<const byte>()));
    auto e = io::read_file(at("e"));
    ASSERT_TRUE(e);
    EXPECT_TRUE(e->empty());

    ASSERT_TRUE(io::write_file(at("w"), vector_of("long contents")));
    ASSERT_TRUE(io::write_file(at("w"), array_of<5>("short")));
    EXPECT_EQ(value_of(io::read_text(at("w"))), "short");

    ASSERT_TRUE(io::append_file(at("a"), array_of<2>("ab")));   // absent: made
    ASSERT_TRUE(io::append_file(at("a"), span<const byte>()));
    ASSERT_TRUE(io::append_file(at("a"), vector_of("cd")));
    EXPECT_EQ(value_of(io::read_text(at("a"))), "abcd");

    const size_t n = 1 << 20;
    const std::vector<byte> big = pattern(n);
    ASSERT_TRUE(io::write_file(at("big"), big));
    auto b = io::read_file(at("big"));
    ASSERT_TRUE(b);
    ASSERT_EQ(b->size(), n);
    EXPECT_TRUE(std::equal(b->begin(), b->end(), big.begin()));

    auto missing = io::write_file(at("no/such/dir"), array_of<1>("x"));
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), std::errc::no_such_file_or_directory);
    EXPECT_FALSE(io::append_file(at("no/such/dir"), array_of<1>("x")));
}

// The process's standard output takes a span, as the full class and through the value
TEST(IoSpanContract_Tests, StandardOutputTakesASpan) {
    EXPECT_EQ(value_of(io::stdout.write(span<const byte>())), 0u);
    EXPECT_EQ(value_of(io::writer(io::stdout).write(std::vector<byte>())), 0u);
}

// A buffered_reader over a class with async_read alone refills its own
// managed block through the class's task: every refill is given a slice of
// that one block (no block of the value's bounce per refill), the lines as
// the data holds them
TEST(IoSpanContract_Tests, ABufferedReaderOverAnAsyncOnlyClassRefillsItsOwnBlock) {
    std::string text;
    for (int i = 0; i < 2000; ++i) {
        text += "line " + std::to_string(i) + "\n";
    }
    auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = vector_of(text), .piece = 7});
    tracked_ptr<AsyncOnlyReader> src(std::move(made));
    io::buffered_reader in{io::reader(src)};
    int i = 0;
    for (auto line : in.lines()) {
        ASSERT_EQ(std::string(line.data(), line.size()), "line " + std::to_string(i));
        ++i;
    }
    EXPECT_EQ(i, 2000);
    EXPECT_FALSE(in.last_error());
    EXPECT_GT(src->calls, text.size() / 7);
    EXPECT_TRUE(src->owned);
    EXPECT_TRUE(src->one_owner);
    async::scheduler::stop();
}

// The derived reads of a stream whose synchronous read is the bounce (a
// class with async_read alone, and io's wrappers over one) that arrives in
// pieces of 1 KB (review of 831, finding 1): read_all, read_all_text and
// read_full looped over read, each call given the room left (the gathered
// buffer's, or the rest of read_full's buffer), and the bounce made a block
// of that room for every piece, about N^2 / 2 KB bytes for N; they now run
// their async form once (read_all: managed blocks of 8 and 32 KB, filled in
// turn; read_full: one block of the buffer's size)
namespace {
    constexpr size_t Piece = 1024;

    // The pieces and the blocks the reads were given, apart from the class
    // that gives them (the stream and the provider below)
    struct Dribble {
        std::vector<byte> data;
        size_t pos = 0;
        uintptr_t last_owner = 0;
        size_t block_bytes = 0;

        size_t give(const slice<byte>& out) {
            const auto owner = reinterpret_cast<uintptr_t>(out.owner().get());
            block_bytes += owner != last_owner ? out.size() : 0;
            last_owner = owner;
            size_t k = std::min({out.size(), Piece, data.size() - pos});
            if (k) {
                std::memcpy(out.data(), data.data() + pos, k);
            }
            pos += k;
            return k;
        }
    };

    // A stream of the program's with the asynchronous halves alone, for io::stream
    struct AsyncOnlyStream {
        using families = sgcl::families<F::reader, F::writer, F::closer>;

        Dribble d;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return d.give(out);
        }

        async::task<expected<size_t, io::error>> async_write(slice<const byte> in) {
            co_return in.size();
        }

        expected<void, io::error> close() {
            return {};
        }
    };

    // A class of the program's with async_read alone and the provider's derived forms
    struct AsyncOnlyProvided : io::mixin::reader<AsyncOnlyProvided> {
        using families = sgcl::families<F::reader>;

        Dribble d;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return d.give(out);
        }
    };

    std::vector<byte>& data_of(AsyncOnlyReader& r) {
        return r.data;
    }

    std::vector<byte>& data_of(AsyncOnlyStream& s) {
        return s.d.data;
    }

    std::vector<byte>& data_of(AsyncOnlyProvided& p) {
        return p.d.data;
    }

    size_t blocks_of(const AsyncOnlyReader& r) {
        return r.block_bytes;
    }

    size_t blocks_of(const AsyncOnlyStream& s) {
        return s.d.block_bytes;
    }

    size_t blocks_of(const AsyncOnlyProvided& p) {
        return p.d.block_bytes;
    }

    // A source of n bytes in 1 KB pieces, and read_full's destination,
    // both made before a measure
    template<class T>
    struct Source {
        tracked_ptr<T> src;
        std::vector<byte> out;
    };

    template<class T>
    Source<T> source_of(size_t n) {
        tracked_ptr<T> src(make_tracked<T>());
        data_of(*src) = pattern(n);
        if constexpr (std::is_same_v<T, AsyncOnlyReader>) {
            src->piece = Piece;
        }
        return {src, std::vector<byte>(n)};
    }

    // The operations, each over the form it names
    enum class Op { all, text, full };

    template<class T>
    bool read_through(Source<T>& in, Op op, size_t n) {
        auto run = [&](auto& r) {
            if (op == Op::all) {
                auto v = r.read_all();
                return v && v->size() == n && std::memcmp(v->data(), data_of(*in.src).data(), n) == 0;
            }
            if (op == Op::text) {
                auto t = r.read_all_text();
                return t && t->size() == n && std::memcmp(t->data(), data_of(*in.src).data(), n) == 0;
            }
            auto got = r.read_full(in.out);
            return got && *got == n && in.out == data_of(*in.src);
        };
        if constexpr (std::is_same_v<T, AsyncOnlyStream>) {
            io::stream s(in.src);
            return run(s);
        } else if constexpr (std::is_same_v<T, AsyncOnlyProvided>) {
            return run(*in.src);
        } else {
            io::reader r(in.src);
            return run(r);
        }
    }

    // The library's wrappers over the async-only reader: the provider's
    // forms over a read that hands the caller's span on to the bounce
    enum class Wrap { limit, tee, transform, multi, buffered };

    bool read_wrapped(Source<AsyncOnlyReader>& in, Wrap w, Op op, size_t n) {
        io::reader src(in.src);
        auto run = [&](auto& r) {
            if (op == Op::all) {
                auto v = r.read_all();
                return v && v->size() == n && std::memcmp(v->data(), in.src->data.data(), n) == 0;
            }
            auto got = r.read_full(in.out);
            return got && *got == n && in.out == in.src->data;
        };
        switch (w) {
            case Wrap::limit: {
                io::limit_reader r(src, UINT64_MAX);
                return run(r);
            }
            case Wrap::tee: {
                io::tee_reader r(src, io::discard);
                return run(r);
            }
            case Wrap::transform: {
                io::transform_reader r(src, [](span<byte>) noexcept {});
                return run(r);
            }
            case Wrap::multi: {
                io::multi_reader r(vector<io::reader>{src});
                return run(r);
            }
            default: {
                io::buffered_reader r(src);
                return run(r);
            }
        }
    }
}

// The bytes of the blocks the reads were given grow with the stream, not
// with its square: N and 4N, a ratio of at most 6 (linear is 4, the old
// loop 16) and at most 4 bytes of block a byte read (read_all: 8 KB, then
// 32 KB blocks, about one byte a byte; read_full: one block of N; a
// buffered_reader hands the async form's room straight to the source while
// it is 8 KB or more and fills its own 8 KB block for a smaller room: a
// block of 8 KB more for each of the async form's blocks) and 64 KB. Through
// a buffered_reader the source is given the async form's blocks, not the
// reader's own 8 KB block a refill: read_full's 1 MB chunk, read_all's
// 32 KB blocks
TEST(IoSpanContract_Tests, TheDerivedReadsOverABounceTakeBlocksLinearInTheStream) {
    const size_t n = 256 * 1024;
    auto check = [&](const char* what, auto read) {
        const size_t at_n = read(n), at_4n = read(4 * n);
        EXPECT_LE(at_4n, 6 * at_n) << what << ": " << at_n << " B of blocks at n, " << at_4n << " B at 4n";
        EXPECT_LE(at_4n, 4 * (4 * n) + 64 * 1024) << what;
    };
    for (Op op : {Op::all, Op::text, Op::full}) {
        const char* name = op == Op::all ? "read_all" : op == Op::text ? "read_all_text" : "read_full";
        check(name, [&](size_t m) {
            auto in = source_of<AsyncOnlyReader>(m);
            EXPECT_TRUE(read_through(in, op, m)) << "the value's " << name;
            EXPECT_TRUE(in.src->owned);
            return blocks_of(*in.src);
        });
        check(name, [&](size_t m) {
            auto in = source_of<AsyncOnlyStream>(m);
            EXPECT_TRUE(read_through(in, op, m)) << "the stream's " << name;
            return blocks_of(*in.src);
        });
        check(name, [&](size_t m) {
            auto in = source_of<AsyncOnlyProvided>(m);
            EXPECT_TRUE(read_through(in, op, m)) << "the provider's " << name;
            return blocks_of(*in.src);
        });
    }
    for (Wrap w : {Wrap::limit, Wrap::tee, Wrap::transform, Wrap::multi, Wrap::buffered}) {
        for (Op op : {Op::all, Op::full}) {
            check("a wrapper", [&](size_t m) {
                auto in = source_of<AsyncOnlyReader>(m);
                EXPECT_TRUE(read_wrapped(in, w, op, m)) << "wrapper " << int(w) << ", op " << int(op);
                return blocks_of(*in.src);
            });
        }
    }
    {
        const size_t big = 4 * 1024 * 1024;
        auto full = source_of<AsyncOnlyReader>(big);
        EXPECT_TRUE(read_wrapped(full, Wrap::buffered, Op::full, big));
        EXPECT_GE(full.src->largest, size_t(1) << 20) << "a buffered_reader's read_full: the source saw only " << full.src->largest << " B a read";
        auto all = source_of<AsyncOnlyReader>(big);
        EXPECT_TRUE(read_wrapped(all, Wrap::buffered, Op::all, big));
        EXPECT_GT(all.src->largest, config::io_buffer_size) << "a buffered_reader's read_all: the source saw only " << all.src->largest << " B a read";
    }
    // read_full takes one block for the whole operation
    auto in = source_of<AsyncOnlyReader>(n);
    EXPECT_TRUE(read_through(in, Op::full, n));
    EXPECT_TRUE(in.src->one_owner);
    async::scheduler::stop();
}

// read_full's error part way: the bytes read before the end at the front of
// the caller's memory, their number the error's count, the rest untouched
TEST(IoSpanContract_Tests, ReadFullOverABounceEndingPartWay) {
    auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(5000), .piece = 700});
    tracked_ptr<AsyncOnlyReader> src(std::move(made));
    io::reader r(src);
    std::vector<byte> out(40 * 1024, byte(0xEE));
    auto got = r.read_full(out);
    ASSERT_FALSE(got);
    EXPECT_TRUE(got.error().is_eof());
    EXPECT_EQ(got.error().count(), 5000u);
    EXPECT_TRUE(std::equal(src->data.begin(), src->data.end(), out.begin()));
    EXPECT_TRUE(std::all_of(out.begin() + 5000, out.end(), [](byte b) { return b == byte(0xEE); }));
    EXPECT_TRUE(src->one_owner);
    async::scheduler::stop();
}

// A buffer past the bounce's chunk (1 MB): the chunks fill it in turn
// through one block, the whole buffer when the stream holds it, and when
// the stream ends in the second chunk, the count is the whole operation's
// (Go's n beside io.ErrUnexpectedEOF), the bytes before it copied, the rest
// of the buffer untouched; an end exactly at a chunk's edge is the same
// unexpected end, with the first chunk's count
TEST(IoSpanContract_Tests, ReadFullOverABounceAcrossChunks) {
    constexpr size_t chunk = size_t(1) << 20;
    for (size_t have : {3 * chunk, chunk + chunk / 2 + 700, chunk}) {
        auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(have), .piece = 4096});
        tracked_ptr<AsyncOnlyReader> src(std::move(made));
        io::reader r(src);
        std::vector<byte> out(2 * chunk + 300, byte(0xEE));
        auto got = r.read_full(out);
        const size_t want = std::min(have, out.size());
        if (have >= out.size()) {
            ASSERT_TRUE(got) << have;
            EXPECT_EQ(*got, out.size());
        } else {
            ASSERT_FALSE(got) << have;
            EXPECT_TRUE(got.error().is_eof());
            EXPECT_EQ(got.error().count(), have);
        }
        EXPECT_TRUE(std::equal(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(want), src->data.begin())) << have;
        EXPECT_TRUE(std::all_of(out.begin() + static_cast<std::ptrdiff_t>(want), out.end(), [](byte b) { return b == byte(0xEE); })) << have;
        EXPECT_TRUE(src->one_owner) << have;
        EXPECT_LE(src->block_bytes, chunk) << have;
    }
    async::scheduler::stop();
}

// A buffered_reader over a class with async_read alone, read in small
// records with read_full (review of 831, rv3 finding 1): a call the block
// can serve is a copy out of it, no task and no block of the bounce; the
// block is refilled once per piece the source gives (at most 8 KB), the
// source given the reader's own block each time; the same through a
// limit_reader over the reader (the wrapper's read_full asks with the
// request's size, and the reader answers no for one under 8 KB) and through
// a buffered_reader over a buffered_reader (the outer refills its block
// through the inner, which hands the room straight to the source)
namespace {
    enum class Chain { direct, limit, nested };

    // n bytes in `piece`-byte pieces, read whole in records of `rec` bytes
    // through the chain; the source, for its counts
    tracked_ptr<AsyncOnlyReader> read_records(Chain c, size_t n, size_t rec, size_t piece) {
        auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(n), .piece = piece});
        tracked_ptr<AsyncOnlyReader> src(std::move(made));
        io::buffered_reader inner{io::reader(src)};
        std::vector<byte> out(rec);
        size_t got = 0;
        auto run = [&](auto& r) {
            for (;;) {
                auto x = r.read_full(out);
                if (!x) {
                    EXPECT_TRUE(x.error().is_eof()) << x.error().message();
                    EXPECT_EQ(x.error().count(), n - got) << "the count of the end part way";
                    EXPECT_TRUE(std::equal(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(x.error().count()), src->data.begin() + static_cast<std::ptrdiff_t>(got)));
                    got += x.error().count();
                    break;
                }
                if (*x == 0) {
                    break;
                }
                EXPECT_EQ(*x, rec);
                EXPECT_TRUE(std::equal(out.begin(), out.end(), src->data.begin() + static_cast<std::ptrdiff_t>(got))) << "at " << got;
                got += *x;
            }
        };
        switch (c) {
            case Chain::direct: {
                run(inner);
                break;
            }
            case Chain::limit: {
                io::limit_reader r(io::reader(inner), UINT64_MAX);
                run(r);
                break;
            }
            default: {
                io::buffered_reader outer{io::reader(inner)};
                run(outer);
                break;
            }
        }
        EXPECT_EQ(got, n);
        return src;
    }
}

TEST(IoSpanContract_Tests, ABufferedReadersSmallReadFullIsACopyOutOfItsBlock) {
    const size_t n = 64 * 1024;
    for (Chain c : {Chain::direct, Chain::limit, Chain::nested}) {
        // 16-byte records, the source giving 16 KB a call: a refill per 8 KB
        // of the stream, the source given the reader's 8 KB block each time,
        // then one call for the end
        auto s = read_records(c, n, 16, 16 * 1024);
        EXPECT_EQ(s->calls, n / config::io_buffer_size + 1) << int(c);
        EXPECT_EQ(s->largest, config::io_buffer_size) << int(c);
        EXPECT_TRUE(s->one_owner) << int(c);
        EXPECT_TRUE(s->owned) << int(c);
        // 3-byte records, the source giving 700 bytes a call, the stream
        // ending one byte into a record: a refill per piece, the last
        // record's end part way with a count of 1
        s = read_records(c, n, 3, 700);
        EXPECT_EQ(s->calls, (n + 699) / 700 + 1) << int(c);
        EXPECT_TRUE(s->one_owner) << int(c);
    }
    async::scheduler::stop();
}

// The reader's own read_full at its boundaries: an empty handle throws at
// the call; an empty span is 0 and reads nothing; exactly what the block
// holds; a record across the block's end; a record of more than the block
// over a class with read (the source's read straight into the caller's
// memory for the rest); over a class with async_read alone, a rest of 8 KB
// or more goes to the source in one chunk (the source given a slice of the
// rest's size, not the reader's block); the end before the first byte is 0
TEST(IoSpanContract_Tests, ABufferedReadersReadFullAtItsBoundaries) {
    io::buffered_reader none;
    std::array<byte, 4> four{};
    EXPECT_THROW((void)none.read_full(four), std::logic_error);

    const size_t n = 20 * 1024;
    auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(n), .piece = SIZE_MAX});
    tracked_ptr<AsyncOnlyReader> src(std::move(made));
    io::buffered_reader r{io::reader(src)};
    EXPECT_EQ(value_of(r.read_full(span<byte>())), 0u);
    EXPECT_EQ(src->calls, 0u);
    ASSERT_TRUE(r.peek(1));
    EXPECT_EQ(r.buffered(), config::io_buffer_size);
    std::vector<byte> block(config::io_buffer_size);
    EXPECT_EQ(value_of(r.read_full(block)), block.size());   // exactly what the block holds: a copy, no read
    EXPECT_EQ(src->calls, 1u);
    EXPECT_TRUE(std::equal(block.begin(), block.end(), src->data.begin()));
    EXPECT_EQ(value_of(r.read_full(four)), 4u);   // the block empty: a refill, then the copy
    EXPECT_EQ(src->calls, 2u);
    EXPECT_EQ(r.buffered(), config::io_buffer_size - 4);
    std::vector<byte> across(config::io_buffer_size);   // across the block's end: the rest of the block, then a refill
    EXPECT_EQ(value_of(r.read_full(across)), across.size());
    EXPECT_EQ(src->calls, 3u);
    EXPECT_TRUE(std::equal(across.begin(), across.end(), src->data.begin() + static_cast<std::ptrdiff_t>(config::io_buffer_size + 4)));
    EXPECT_EQ(src->largest, config::io_buffer_size);
    EXPECT_EQ(r.buffered(), n - 2 * config::io_buffer_size - 4);   // 4 KB - 4 left
    std::vector<byte> rest(n - 2 * config::io_buffer_size - 4 + 1);   // one more than the stream holds
    auto part = r.read_full(rest);
    ASSERT_FALSE(part);
    EXPECT_TRUE(part.error().is_eof());
    EXPECT_EQ(part.error().count(), rest.size() - 1);
    EXPECT_EQ(value_of(r.read_full(four)), 0u);   // the end before the first byte
    EXPECT_TRUE(src->one_owner);

    // a record of 8 KB or more past what the block holds: the rest in one
    // chunk straight to the source
    auto big = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(3 * config::io_buffer_size), .piece = SIZE_MAX});
    tracked_ptr<AsyncOnlyReader> bsrc(std::move(big));
    io::buffered_reader br{io::reader(bsrc)};
    ASSERT_TRUE(br.peek(1));
    std::vector<byte> whole(3 * config::io_buffer_size);
    EXPECT_EQ(value_of(br.read_full(whole)), whole.size());
    EXPECT_TRUE(whole == bsrc->data);
    EXPECT_EQ(bsrc->calls, 2u);
    EXPECT_EQ(bsrc->largest, 2 * config::io_buffer_size);
    EXPECT_FALSE(bsrc->one_owner);   // the chunk's block, not the reader's

    // over a class with read: the rest straight into the caller's memory
    io::buffer plain;
    ASSERT_TRUE(plain.write(pattern(3 * config::io_buffer_size)));
    io::buffered_reader pr(plain);
    ASSERT_TRUE(pr.peek(1));
    std::vector<byte> pwhole(3 * config::io_buffer_size);
    EXPECT_EQ(value_of(pr.read_full(pwhole)), pwhole.size());
    EXPECT_TRUE(pwhole == pattern(3 * config::io_buffer_size));
    async::scheduler::stop();
}

// A derived read of 8 KB or more started while the buffered_reader holds
// bytes (after a peek): the async form once, whose async_read gives the
// held bytes first, the source then given read_full's chunk of up to 1 MB
// or read_all's 32 KB blocks; the reader's own read_full (the held bytes
// copied out, the rest in chunks), and a limit_reader's read_full and
// read_all over the reader
TEST(IoSpanContract_Tests, ADerivedReadOverABufferedReaderHoldingBytesTakesTheAsyncFormForTheRest) {
    const size_t n = 2 * 1024 * 1024 + 300;
    auto fresh = [&] {
        auto made = make_tracked<AsyncOnlyReader>(AsyncOnlyReader{.data = pattern(n), .piece = 4096});
        return tracked_ptr<AsyncOnlyReader>(std::move(made));
    };
    {
        auto src = fresh();
        io::buffered_reader r{io::reader(src)};
        ASSERT_EQ(value_of(r.peek(100)).size(), 100u);
        std::vector<byte> out(n);
        EXPECT_EQ(value_of(r.read_full(out)), n);
        EXPECT_TRUE(out == src->data);
        EXPECT_GE(src->largest, size_t(1) << 20) << "the reader's read_full after a peek: the source saw only " << src->largest << " B a read";
    }
    {
        auto src = fresh();
        io::buffered_reader r{io::reader(src)};
        ASSERT_EQ(value_of(r.peek(100)).size(), 100u);
        io::limit_reader l(io::reader(r), UINT64_MAX);
        std::vector<byte> out(n);
        EXPECT_EQ(value_of(l.read_full(out)), n);
        EXPECT_TRUE(out == src->data);
        EXPECT_GE(src->largest, size_t(1) << 20) << "a limit_reader's read_full over the reader after a peek: " << src->largest;
    }
    for (bool text : {false, true}) {
        auto src = fresh();
        io::buffered_reader r{io::reader(src)};
        ASSERT_EQ(value_of(r.peek(100)).size(), 100u);
        if (text) {
            auto t = r.read_all_text();
            ASSERT_TRUE(t);
            EXPECT_EQ(t->size(), n);
            EXPECT_EQ(std::memcmp(t->data(), src->data.data(), n), 0);
        } else {
            auto v = r.read_all();
            ASSERT_TRUE(v);
            EXPECT_TRUE(*v == vector<byte>(src->data.begin(), src->data.end()));
        }
        EXPECT_GT(src->largest, config::io_buffer_size) << "the reader's read_all after a peek: " << src->largest;
    }
    {
        auto src = fresh();
        io::buffered_reader r{io::reader(src)};
        ASSERT_EQ(value_of(r.peek(100)).size(), 100u);
        io::limit_reader l(io::reader(r), UINT64_MAX);
        auto v = l.read_all();
        ASSERT_TRUE(v);
        EXPECT_TRUE(*v == vector<byte>(src->data.begin(), src->data.end()));
        EXPECT_GT(src->largest, config::io_buffer_size) << "a limit_reader's read_all over the reader after a peek: " << src->largest;
    }
    async::scheduler::stop();
}

// Memory, Debug: 1 KB units, 128 and 512 of them. What the calling thread
// allocates (the meter's thread; the async form's blocks may be a worker's):
// read_full's block of the buffer's size, 1 KB a unit; read_all's blocks
// (8 KB, then 32 KB) and its result, 2 KB a unit, when the task runs here.
// Bound 3 KB a unit, peak and total; the old loop made 139 KB a unit for
// read_all and read_all_text and 362 KB for read_full at these sizes, 12
// and 13 times as much at 4N (its blocks summed to about N^2 / 2 KB)
namespace {
    constexpr memory_linearity::Options ThreeKbAUnit{.n = 128, .peak_per_unit = 3 * 1024, .allocated_per_unit = 3 * 1024};

    template<class T>
    auto measured(Op op) {
        return [op](Source<T>& in) { return read_through(in, op, in.out.size()); };
    }

    template<class T>
    auto units() {
        return [](size_t k) { return source_of<T>(k * Piece); };
    }
}

TEST(IoSpanContract_Tests, TheValuesDerivedReadsOverABounceAreLinearInMemory) {
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), measured<AsyncOnlyReader>(Op::all), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), measured<AsyncOnlyReader>(Op::text), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), measured<AsyncOnlyReader>(Op::full), ThreeKbAUnit);
    async::scheduler::stop();
}

TEST(IoSpanContract_Tests, TheStreamsDerivedReadsOverABounceAreLinearInMemory) {
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyStream>(), measured<AsyncOnlyStream>(Op::all), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyStream>(), measured<AsyncOnlyStream>(Op::text), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyStream>(), measured<AsyncOnlyStream>(Op::full), ThreeKbAUnit);
    async::scheduler::stop();
}

TEST(IoSpanContract_Tests, TheProvidersDerivedReadsOverABounceAreLinearInMemory) {
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyProvided>(), measured<AsyncOnlyProvided>(Op::all), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyProvided>(), measured<AsyncOnlyProvided>(Op::text), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyProvided>(), measured<AsyncOnlyProvided>(Op::full), ThreeKbAUnit);
    async::scheduler::stop();
}

// limit_reader's read_all, the provider's over a read that hands the span on
TEST(IoSpanContract_Tests, AWrappersDerivedReadsOverABounceAreLinearInMemory) {
    auto wrapped = [](Op op) {
        return [op](Source<AsyncOnlyReader>& in) { return read_wrapped(in, Wrap::limit, op, in.out.size()); };
    };
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), wrapped(Op::all), ThreeKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), wrapped(Op::full), ThreeKbAUnit);
    async::scheduler::stop();
}

// Memory, Debug: 16-byte read_full calls over a buffered_reader over a class
// with async_read alone, the stream in 1 KB units and pieces, 128 and 512 of
// them (review of 831, rv3 finding 1). What the calling thread allocates
// per unit of the stream: a refill of the reader's own block once a piece,
// which is the frame of the source's async_read, spawned and waited for, and
// nothing per call (a call the block serves is a copy): 352 B a unit
// measured (one allocation a unit). The round-3 code made a block of the
// bounce (8 KB) and a task per call, 575 488 B a unit. Through a
// limit_reader the wrapper's read_full asks with the request's size and the
// reader answers no for 16 bytes, so the cost is the same (368 B a unit);
// through an outer buffered_reader, the outer's refill runs the inner's
// async_read, one frame more a piece (770 B a unit). Bound 2 KB a unit,
// peak and total: the frames of another build and the half of slack
namespace {
    auto small_records(Chain c) {
        return [c](Source<AsyncOnlyReader>& in) {
            io::buffered_reader inner{io::reader(in.src)};
            std::array<byte, 16> rec{};
            size_t got = 0;
            bool ok = true;
            auto run = [&](auto& r) {
                for (;;) {
                    auto x = r.read_full(rec);
                    if (!x || *x == 0) {
                        ok = ok && bool(x);
                        break;
                    }
                    ok = ok && std::equal(rec.begin(), rec.end(), in.src->data.begin() + static_cast<std::ptrdiff_t>(got));
                    got += *x;
                }
            };
            switch (c) {
                case Chain::direct: {
                    run(inner);
                    break;
                }
                case Chain::limit: {
                    io::limit_reader r(io::reader(inner), UINT64_MAX);
                    run(r);
                    break;
                }
                default: {
                    io::buffered_reader outer{io::reader(inner)};
                    run(outer);
                    break;
                }
            }
            return ok && got == in.src->data.size();
        };
    }

    constexpr memory_linearity::Options TwoKbAUnit{.n = 128, .peak_per_unit = 2 * 1024, .allocated_per_unit = 2 * 1024};
}

TEST(IoSpanContract_Tests, SmallReadFullsOverABufferedReaderAreLinearInMemory) {
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), small_records(Chain::direct), TwoKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), small_records(Chain::limit), TwoKbAUnit);
    EXPECT_MEMORY_LINEAR(units<AsyncOnlyReader>(), small_records(Chain::nested), TwoKbAUnit);
    async::scheduler::stop();
}
