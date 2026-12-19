//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: the families of io as declarations (DESIGN 763, MIXINS.md §9): every
// member declares its families in one line and meets the contract; a
// look-alike with the methods and no line, a line without the contract, and
// what is no stream are refused; the values (io::reader, io::writer,
// io::stream, io::random_source, io::fs) are made from a handle, a
// tracked_ptr, a unique_ptr temporary, a temporary, a callable and the
// process's streams, never from an lvalue of a plain object. The members of
// the other modules: tests/{compress, crypto, encoding, net, slog}/closers.cpp,
// tests/net/families.cpp.
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/file.h>
#include <sgcl/io/follow.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/os.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/serial.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/virtual_fs.h>

#include <cstdint>
#include <stdexcept>
#include <type_traits>

using namespace sgcl;

namespace {
    namespace F = io::family;

    // The minimal classes of a program: the line and the contract, nothing more
    struct MinReader {
        using families = sgcl::families<F::reader>;
        expected<size_t, io::error> read(span<byte> b);
    };

    struct MinAsyncReader {
        using families = sgcl::families<F::reader>;
        async::task<expected<size_t, io::error>> async_read(const slice<byte>& b);
    };

    struct MinWriter {
        using families = sgcl::families<F::writer>;
        expected<size_t, io::error> write(span<const byte> b);
    };

    struct MinCloser {
        using families = sgcl::families<F::closer>;
        expected<void, io::error> close();
    };

    struct MinSeeker {
        using families = sgcl::families<F::seeker>;
        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from);
        expected<uint64_t, io::error> stream_size();
    };

    struct MinReaderAt {
        using families = sgcl::families<F::reader_at>;
        expected<size_t, io::error> read_at(span<byte> b, uint64_t offset);
        expected<uint64_t, io::error> stream_size();
    };

    struct MinWriterAt {
        using families = sgcl::families<F::writer_at>;
        expected<size_t, io::error> write_at(span<const byte> b, uint64_t offset);
    };

    struct MinStatus {
        using families = sgcl::families<F::file_status>;
        io::file_type type = io::file_type::regular;
    };

    struct MinFs {
        using families = sgcl::families<F::file_system>;
        expected<io::file_info, io::error> stat(std::string_view name) const;
        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view name) const;
        expected<vector<byte>, io::error> read_file(std::string_view name) const;
    };

    struct MinStream {
        using families = sgcl::families<F::reader, F::writer, F::closer>;
        expected<size_t, io::error> read(span<byte> b);
        expected<size_t, io::error> write(span<const byte> b);
        expected<void, io::error> close();
    };

    struct MinRandom {
        using families = sgcl::families<F::reader_at, F::seeker>;
        expected<size_t, io::error> read_at(span<byte> b, uint64_t offset);
        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from);
        expected<uint64_t, io::error> stream_size();
    };

    // A plain class whose primitive is const (its state mutable): a pointer
    // to a const one binds, the value reading through it (DESIGN 774); it
    // gives three bytes 'c' and then the end
    struct ConstMinReader {
        using families = sgcl::families<F::reader>;
        mutable size_t left = 3;

        expected<size_t, io::error> read(span<byte> b) const {
            size_t k = std::min(b.size(), left);
            for (size_t i = 0; i < k; ++i) {
                b.data()[i] = byte('c');
            }
            left -= k;
            return k;
        }
    };

    // A const read beside a mutable close: the value calls both, so a
    // pointer to a const one is refused
    struct ConstReadMutableClose {
        using families = sgcl::families<F::reader, F::closer>;
        expected<size_t, io::error> read(span<byte> b) const;
        expected<void, io::error> close();
    };

    struct ConstRandom {
        using families = sgcl::families<F::reader_at, F::seeker>;
        expected<size_t, io::error> read_at(span<byte> b, uint64_t offset) const;
        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) const;
        expected<uint64_t, io::error> stream_size() const;
    };

    // A const object's every call is made on it as const (DESIGN 774): the
    // value's table is made for the const class, so where a class has a
    // const and a mutable form the const one runs, a mutable own derived
    // operation is left for the generic body. Each class counts its
    // mutable calls in a member that is not mutable, which no call through
    // a const object may change (on 7aaf5dfb0 each mutable form ran: 1)
    struct ConstAndMutableRead {
        using families = sgcl::families<F::reader>;
        int mutable_calls = 0;

        expected<size_t, io::error> read(span<byte>) const {
            return size_t(0);
        }

        expected<size_t, io::error> read(span<byte>) {
            ++mutable_calls;
            return size_t(0);
        }
    };

    struct ConstReadOwnMutableReadAll {
        using families = sgcl::families<F::reader>;
        int mutable_calls = 0;

        expected<size_t, io::error> read(span<byte>) const {
            return size_t(0);
        }

        expected<vector<byte>, io::error> read_all() {
            ++mutable_calls;
            return vector<byte>();
        }
    };

    // Its own read_all const: the table takes it through a const object
    struct ConstReadOwnConstReadAll {
        using families = sgcl::families<F::reader>;
        mutable int own_calls = 0;

        expected<size_t, io::error> read(span<byte>) const {
            return size_t(0);
        }

        expected<vector<byte>, io::error> read_all() const {
            ++own_calls;
            return vector<byte>();
        }
    };

    struct ConstWriteOwnMutableReadFrom {
        using families = sgcl::families<F::writer>;
        int mutable_calls = 0;

        expected<size_t, io::error> write(span<const byte> b) const {
            return b.size();
        }

        expected<size_t, io::error> read_from(const io::reader&) {
            ++mutable_calls;
            return size_t(0);
        }
    };

    struct ConstAndMutableCall {
        int mutable_calls = 0;

        expected<size_t, io::error> operator()(span<byte>) const {
            return size_t(0);
        }

        expected<size_t, io::error> operator()(span<byte>) {
            ++mutable_calls;
            return size_t(0);
        }
    };

    struct ConstAndMutableStream {
        using families = sgcl::families<F::reader, F::writer, F::closer>;
        int mutable_calls = 0;

        expected<size_t, io::error> read(span<byte>) const {
            return size_t(0);
        }

        expected<size_t, io::error> read(span<byte>) {
            ++mutable_calls;
            return size_t(0);
        }

        expected<size_t, io::error> write(span<const byte> b) const {
            return b.size();
        }

        expected<size_t, io::error> write(span<const byte> b) {
            ++mutable_calls;
            return b.size();
        }

        expected<void, io::error> close() const {
            return {};
        }

        expected<void, io::error> close() {
            ++mutable_calls;
            return {};
        }
    };

    struct ConstAndMutableRandom {
        using families = sgcl::families<F::reader_at, F::seeker>;
        int mutable_calls = 0;

        expected<size_t, io::error> read_at(span<byte>, uint64_t) const {
            return size_t(0);
        }

        expected<size_t, io::error> read_at(span<byte>, uint64_t) {
            ++mutable_calls;
            return size_t(0);
        }

        expected<uint64_t, io::error> seek(int64_t, io::seek_from) const {
            return uint64_t(0);
        }

        expected<uint64_t, io::error> seek(int64_t, io::seek_from) {
            ++mutable_calls;
            return uint64_t(0);
        }

        expected<uint64_t, io::error> stream_size() const {
            return uint64_t(7);
        }

        expected<uint64_t, io::error> stream_size() {
            ++mutable_calls;
            return uint64_t(7);
        }
    };

    // The providers' const forms: the value of the const object, so the
    // const primitive where the class has two
    struct ProvidedConstAndMutableRead : io::mixin::reader<ProvidedConstAndMutableRead> {
        using families = sgcl::families<F::reader>;
        int mutable_calls = 0;

        expected<size_t, io::error> read(span<byte>) const {
            return size_t(0);
        }

        expected<size_t, io::error> read(span<byte>) {
            ++mutable_calls;
            return size_t(0);
        }
    };

    struct ProvidedConstAndMutableWrite : io::mixin::writer<ProvidedConstAndMutableWrite> {
        using families = sgcl::families<F::writer>;
        using io::mixin::writer<ProvidedConstAndMutableWrite>::write;
        int mutable_calls = 0;

        expected<size_t, io::error> write(span<const byte> b) const {
            return b.size();
        }

        expected<size_t, io::error> write(span<const byte> b) {
            ++mutable_calls;
            return b.size();
        }
    };

    // A const read beside a mutable async_read: the const form lacks a
    // primitive the class has, so a pointer to a const one is refused
    // rather than its async_read left for the pool
    struct ConstReadMutableAsyncRead {
        using families = sgcl::families<F::reader>;
        expected<size_t, io::error> read(span<byte> b) const;
        async::task<expected<size_t, io::error>> async_read(const slice<byte>& b);
    };

    // A look-alike: the methods without the line (membership is nominal)
    struct LookAlikeReader {
        expected<size_t, io::error> read(span<byte> b);
        expected<void, io::error> close();
    };

    // The line without the contract
    struct Liar {
        using families = sgcl::families<F::reader, F::writer, F::closer, F::seeker, F::reader_at, F::writer_at, F::file_system>;
    };

    // Half the contract: a seek without stream_size, a pread without it
    struct SeekOnly {
        using families = sgcl::families<F::seeker>;
        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from);
    };

    struct PreadOnly {
        using families = sgcl::families<F::reader_at>;
        expected<size_t, io::error> read_at(span<byte> b, uint64_t offset);
    };

    // A close of another shape
    struct VoidClose {
        using families = sgcl::families<F::closer>;
        void close();
    };

    // Two seekers of the program's deriving the provider, over a device of
    // 1000 bytes: one whose seek is not const, as a plain class writes it
    // (the provider's forms take its constness: on a mutable object only),
    // one whose seek is const (the forms on a const object too)
    class PlainSeeker : public io::mixin::seeker<PlainSeeker> {
    public:
        using families = sgcl::families<F::seeker>;

        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) {
            int64_t base = from == io::seek_from::current ? _at : from == io::seek_from::end ? 1000 : 0;
            if (base + offset < 0) {
                return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "seek", {}));
            }
            _at = base + offset;
            return uint64_t(_at);
        }

    private:
        int64_t _at = 0;
    };

    class ConstSeeker : public io::mixin::seeker<ConstSeeker> {
    public:
        using families = sgcl::families<F::seeker>;

        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) const noexcept {
            int64_t base = from == io::seek_from::current ? _at : from == io::seek_from::end ? 1000 : 0;
            _at = base + offset;
            return uint64_t(_at);
        }

    private:
        mutable int64_t _at = 0;
    };

    template<class T, class Fam>
    constexpr bool declares = req::declares<T, Fam>;

    // the provider's forms on an object of the constness given (a concept:
    // a requires-expression of a non-dependent call is a hard error)
    template<class T>
    concept SeekerForms = requires(T& t) { t.tell(); t.stream_size(); t.rewind(); };
}

// ---------------------------------------------------------------- the members of io
static_assert(declares<io::reader, F::reader> && declares<io::reader, F::closer> && !declares<io::reader, F::writer>);
static_assert(declares<io::writer, F::writer> && declares<io::writer, F::closer> && !declares<io::writer, F::reader>);
static_assert(declares<io::stream, F::reader> && declares<io::stream, F::writer> && declares<io::stream, F::closer>);
static_assert(declares<io::random_source, F::reader_at> && declares<io::random_source, F::seeker> && !declares<io::random_source, F::reader>);
static_assert(declares<io::fs, F::file_system>);
static_assert(declares<io::file, F::closer> && declares<io::file, F::reader> && declares<io::file, F::reader_at> && declares<io::file, F::seeker> && declares<io::file, F::writer> && declares<io::file, F::writer_at>);
static_assert(declares<io::fs_file, F::closer> && declares<io::fs_file, F::reader_at> && declares<io::fs_file, F::writer_at>);
static_assert(!declares<io::fs_file, F::reader> && !declares<io::fs_file, F::writer> && !declares<io::fs_file, F::seeker>);   // read at positions, not where it stands
static_assert(declares<io::buffer, F::reader> && declares<io::buffer, F::seeker> && declares<io::buffer, F::writer> && !declares<io::buffer, F::closer> && !declares<io::buffer, F::reader_at>);
static_assert(declares<io::buffered_reader, F::closer> && declares<io::buffered_reader, F::reader> && !declares<io::buffered_reader, F::writer>);
static_assert(declares<io::buffered_writer, F::closer> && declares<io::buffered_writer, F::writer> && !declares<io::buffered_writer, F::reader>);
static_assert(declares<io::pty, F::closer> && declares<io::pty, F::reader> && declares<io::pty, F::writer>);
static_assert(declares<io::serial_port, F::closer> && declares<io::serial_port, F::reader> && declares<io::serial_port, F::writer>);
static_assert(declares<io::standard_stream, F::reader> && declares<io::standard_stream, F::writer> && !declares<io::standard_stream, F::closer>);
static_assert(declares<io::follower, F::reader> && !declares<io::follower, F::closer>);   // close() gives nothing (DESIGN 661)
static_assert(declares<io::limit_reader, F::reader> && declares<io::tee_reader, F::reader> && declares<io::multi_reader, F::reader>);
static_assert(declares<io::transform_reader<void (*)(span<byte>)>, F::reader>);
static_assert(declares<io::multi_writer, F::writer> && declares<io::discard_writer, F::writer>);
static_assert(!declares<io::limit_reader, F::writer> && !declares<io::discard_writer, F::reader>);
static_assert(declares<io::file_info, F::file_status> && !declares<io::directory_entry, F::file_status>);

// cv and references stripped
static_assert(declares<const io::file&, F::reader> && declares<io::buffer&, F::writer> && declares<const io::fs&, F::file_system>);

// ---------------------------------------------------------------- the program's classes and the refusals
static_assert(declares<MinReader, F::reader> && declares<MinAsyncReader, F::reader> && declares<MinWriter, F::writer>);
static_assert(declares<MinCloser, F::closer> && declares<MinSeeker, F::seeker> && declares<MinReaderAt, F::reader_at> && declares<MinWriterAt, F::writer_at>);
static_assert(declares<MinStatus, F::file_status> && declares<MinFs, F::file_system>);
static_assert(declares<MinStream, F::reader> && declares<MinStream, F::writer> && declares<MinStream, F::closer>);
static_assert(declares<MinRandom, F::reader_at> && declares<MinRandom, F::seeker>);
static_assert(!declares<MinReader, F::writer> && !declares<MinReader, F::closer> && !declares<MinWriter, F::reader>);
static_assert(!declares<LookAlikeReader, F::reader> && !declares<LookAlikeReader, F::closer>);
static_assert(!declares<Liar, F::reader> && !declares<Liar, F::writer> && !declares<Liar, F::closer> && !declares<Liar, F::seeker> && !declares<Liar, F::reader_at> && !declares<Liar, F::writer_at> && !declares<Liar, F::file_system>);
static_assert(!declares<SeekOnly, F::seeker> && !declares<PreadOnly, F::reader_at>);   // stream_size() is the contract's (DESIGN 722, 732)
static_assert(!declares<VoidClose, F::closer>);
static_assert(!declares<int, F::reader> && !declares<string, F::reader> && !declares<vector<byte>, F::writer>);

// ---------------------------------------------------------------- callables, through family_traits
namespace {
    auto reads = [](span<byte> b) -> expected<size_t, io::error> { return b.size(); };
    auto reads_plain = [](span<byte> b) -> size_t { return b.size(); };
    auto reads_async = [](slice<byte> b) -> async::task<expected<size_t, io::error>> { co_return b.size(); };
    auto writes = [](span<const byte> b) -> expected<size_t, io::error> { return b.size(); };
    auto drops = [](span<const byte>) {};
    auto either = [](auto b) -> size_t { return b.size(); };
    auto neither = [](int x) { return x; };
    auto counts = [n = 0](span<byte> b) mutable -> expected<size_t, io::error> { ++n; return b.size(); };
}

static_assert(declares<decltype(reads), F::reader> && declares<decltype(reads_plain), F::reader> && declares<decltype(reads_async), F::reader>);
static_assert(declares<decltype(writes), F::writer> && declares<decltype(drops), F::writer>);
static_assert(!declares<decltype(drops), F::reader> && !declares<decltype(reads), F::closer>);
static_assert(declares<decltype(writes), F::reader>);   // a span<byte> converts to span<const byte>: a reader too, as with slices before
static_assert(declares<decltype(either), F::reader> && declares<decltype(either), F::writer>);
static_assert(!declares<decltype(neither), F::reader> && !declares<decltype(neither), F::writer>);

// ---------------------------------------------------------------- what the values are made from (MIXINS §8)
static_assert(std::is_constructible_v<io::reader, io::file&> && std::is_constructible_v<io::reader, const io::file&> && std::is_constructible_v<io::reader, io::buffer>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<MinReader>> && std::is_constructible_v<io::reader, const tracked_ptr<MinReader>&>);
static_assert(std::is_constructible_v<io::reader, root_ptr<MinReader>&>);
static_assert(std::is_constructible_v<io::reader, sgcl::unique_ptr<MinReader>&&>);
static_assert(std::is_constructible_v<io::reader, MinReader&&> && std::is_constructible_v<io::reader, decltype(reads)&&>);
static_assert(std::is_constructible_v<io::reader, io::standard_stream&>);
static_assert(std::is_constructible_v<io::reader, const io::stream&>);
static_assert(std::is_constructible_v<io::writer, io::discard_writer&> && std::is_constructible_v<io::writer, decltype(drops)&&>);
static_assert(std::is_constructible_v<io::stream, io::file&> && std::is_constructible_v<io::stream, io::pty&> && std::is_constructible_v<io::stream, tracked_ptr<MinStream>>);
static_assert(std::is_constructible_v<io::stream, io::serial_port&> && std::is_constructible_v<io::reader, io::serial_port&> && std::is_constructible_v<io::writer, const io::serial_port&>);   // a stream handle: the file's state bound
static_assert(std::is_constructible_v<io::random_source, io::file&> && std::is_constructible_v<io::random_source, tracked_ptr<MinRandom>> && std::is_constructible_v<io::random_source, MinRandom&&>);
static_assert(std::is_constructible_v<io::fs, tracked_ptr<MinFs>> && std::is_constructible_v<io::fs, MinFs&&> && std::is_constructible_v<io::fs, io::fs&>);

// Refused: an lvalue of a plain object (make_tracked), a const one, an
// lvalue unique_ptr, a pointer, a look-alike, a type outside the family
static_assert(!std::is_constructible_v<io::reader, MinReader&> && !std::is_constructible_v<io::reader, const MinReader&>);
static_assert(!std::is_constructible_v<io::reader, sgcl::unique_ptr<MinReader>&>);
static_assert(!std::is_constructible_v<io::reader, MinReader*> && !std::is_constructible_v<io::reader, io::buffer*>);
static_assert(!std::is_constructible_v<io::reader, decltype(reads)&>);
static_assert(!std::is_constructible_v<io::reader, LookAlikeReader&&> && !std::is_constructible_v<io::reader, tracked_ptr<LookAlikeReader>>);
static_assert(!std::is_constructible_v<io::reader, MinWriter&&> && !std::is_constructible_v<io::reader, int>);
static_assert(!std::is_constructible_v<io::writer, MinWriter&> && !std::is_constructible_v<io::writer, decltype(drops)&>);
static_assert(!std::is_constructible_v<io::stream, io::buffer&> && !std::is_constructible_v<io::stream, MinStream&>);   // a buffer has no close; an lvalue
static_assert(!std::is_constructible_v<io::random_source, tracked_ptr<PreadOnly>> && !std::is_constructible_v<io::random_source, io::fs_file&> && !std::is_constructible_v<io::random_source, io::buffer&>);
static_assert(!std::is_constructible_v<io::fs, MinFs&> && !std::is_constructible_v<io::fs, const MinFs&> && !std::is_constructible_v<io::fs, Liar&&>);

// A pointer to a const object binds only where the primitives the value's
// table calls through it are const (DESIGN 774): a handle (its read, write,
// seek and close are const), a plain class whose own are; a const object
// with a mutable read, write, seek or close, or a mutable lambda, is
// refused (on 49a082827 each bound, the table writing through the const)
static_assert(!std::is_constructible_v<io::reader, tracked_ptr<const MinReader>> && !std::is_constructible_v<io::reader, root_ptr<const MinReader>&>);
static_assert(!std::is_constructible_v<io::reader, sgcl::unique_ptr<const MinReader>&&> && !std::is_constructible_v<io::reader, tracked_ptr<const MinAsyncReader>>);
static_assert(!std::is_constructible_v<io::reader, tracked_ptr<const ConstReadMutableClose>> && std::is_constructible_v<io::reader, tracked_ptr<ConstReadMutableClose>>);
static_assert(!std::is_constructible_v<io::writer, tracked_ptr<const MinWriter>> && !std::is_constructible_v<io::writer, tracked_ptr<const io::discard_writer>>);
static_assert(!std::is_constructible_v<io::stream, tracked_ptr<const MinStream>> && !std::is_constructible_v<io::random_source, tracked_ptr<const MinRandom>>);
static_assert(!std::is_constructible_v<io::reader, tracked_ptr<const decltype(counts)>> && std::is_constructible_v<io::reader, tracked_ptr<decltype(counts)>>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const io::file>> && std::is_constructible_v<io::writer, tracked_ptr<const io::file>>);
static_assert(std::is_constructible_v<io::stream, tracked_ptr<const io::file>> && std::is_constructible_v<io::random_source, tracked_ptr<const io::file>>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const ConstMinReader>> && std::is_constructible_v<io::reader, root_ptr<const ConstMinReader>&>);
static_assert(std::is_constructible_v<io::reader, sgcl::unique_ptr<const ConstMinReader>&&> && std::is_constructible_v<io::reader, tracked_ptr<const decltype(reads)>>);
static_assert(std::is_constructible_v<io::random_source, tracked_ptr<const ConstRandom>>);
static_assert(std::is_constructible_v<io::fs, tracked_ptr<const MinFs>>);   // io::fs's table calls through a const object alone
static_assert(!std::is_constructible_v<io::reader, tracked_ptr<const ConstReadMutableAsyncRead>> && std::is_constructible_v<io::reader, tracked_ptr<ConstReadMutableAsyncRead>>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const ConstAndMutableRead>> && std::is_constructible_v<io::reader, tracked_ptr<const ConstAndMutableCall>>);
static_assert(std::is_constructible_v<io::stream, tracked_ptr<const ConstAndMutableStream>> && std::is_constructible_v<io::random_source, tracked_ptr<const ConstAndMutableRandom>>);
// Every stream handle of the library binds through a pointer to const: its
// primitives are const, io::serial_port's too (on 7aaf5dfb0 it was refused)
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const io::serial_port>> && std::is_constructible_v<io::writer, tracked_ptr<const io::serial_port>>);
static_assert(std::is_constructible_v<io::stream, tracked_ptr<const io::serial_port>> && std::is_constructible_v<io::stream, tracked_ptr<const io::pty>>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const io::buffer>> && std::is_constructible_v<io::writer, tracked_ptr<const io::buffer>>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const io::buffered_reader>> && std::is_constructible_v<io::writer, tracked_ptr<const io::buffered_writer>>);
static_assert(std::is_constructible_v<io::reader, tracked_ptr<const io::follower>>);

// ---------------------------------------------------------------- shapes
static_assert(sizeof(io::reader) == 3 * sizeof(void*) && sizeof(io::writer) == 3 * sizeof(void*));
static_assert(sizeof(io::stream) == 3 * sizeof(void*) && sizeof(io::random_source) == 3 * sizeof(void*) && sizeof(io::fs) == 3 * sizeof(void*));
static_assert(!std::is_trivially_destructible_v<io::reader> && !std::is_trivially_destructible_v<io::writer> && !std::is_trivially_destructible_v<io::fs>);   // the object word zeroed
static_assert(std::is_nothrow_copy_constructible_v<io::reader> && std::is_nothrow_copy_assignable_v<io::stream>);
static_assert(sizeof(io::file) == sizeof(void*) && sizeof(io::fs_file) == sizeof(void*) && sizeof(io::pty) == sizeof(void*));
static_assert(sizeof(io::buffered_reader) == sizeof(void*) && sizeof(io::buffered_writer) == sizeof(void*) && sizeof(io::buffer) == sizeof(void*));
static_assert(req::handle<io::file> && req::handle<io::buffer> && req::handle<io::buffered_reader> && req::handle<io::buffered_writer> && req::handle<io::pty>);
static_assert(std::is_aggregate_v<io::file_info>);   // the static family's provider leaves the aggregate one

// ---------------------------------------------------------------- mixin::seeker's forms take the constness of seek
static_assert(declares<PlainSeeker, F::seeker> && declares<ConstSeeker, F::seeker>);   // stream_size from the provider
static_assert(SeekerForms<PlainSeeker> && !SeekerForms<const PlainSeeker>);   // a const object is never written through the provider
static_assert(SeekerForms<ConstSeeker> && SeekerForms<const ConstSeeker>);
static_assert(SeekerForms<const io::file> && SeekerForms<const io::buffer>);   // a handle: every form const
static_assert(noexcept(std::declval<const ConstSeeker&>().tell()) && noexcept(std::declval<ConstSeeker&>().stream_size()) && !noexcept(std::declval<PlainSeeker&>().rewind()));   // noexcept as the seek is

// The provider's members on a plain class whose seek is not const (the
// docs' example): the positions the class's seek defines (300 from the
// start; 1000, the end; 0 after rewind), stream_size keeping the position
TEST(IoFamilies_Tests, TheSeekerFormsOnAPlainClassWithAMutableSeek) {
    PlainSeeker s;
    EXPECT_EQ(value_of(s.tell()), 0u);
    ASSERT_TRUE(s.seek(300, io::seek_from::begin));
    EXPECT_EQ(value_of(s.tell()), 300u);
    EXPECT_EQ(value_of(s.stream_size()), 1000u);
    EXPECT_EQ(value_of(s.tell()), 300u);   // the position kept
    EXPECT_TRUE(s.rewind());
    EXPECT_EQ(value_of(s.tell()), 0u);
    // the same forms on a const object of a class whose seek is const
    const ConstSeeker c;
    ASSERT_TRUE(c.seek(40, io::seek_from::begin));
    EXPECT_EQ(value_of(c.tell()), 40u);
    EXPECT_EQ(value_of(c.stream_size()), 1000u);
    EXPECT_EQ(value_of(c.tell()), 40u);
    EXPECT_TRUE(c.rewind());
    EXPECT_EQ(value_of(c.tell()), 0u);
}

// A positional file that is an empty handle: what the page promises (the
// logic_error of an empty handle, as io::file's, DESIGN 1100) is its own,
// stream_size included
TEST(IoFamilies_Tests, AnEmptyFsFileThrowsLogicError) {
    io::fs_file f;
    tracked_ptr block = make_tracked<array<byte, 8>>();
    EXPECT_THROW((void)f.read_at(slice<byte>(block, block->data(), block->size()), 0), std::logic_error);
    EXPECT_THROW((void)f.write_at(slice<const byte>(block, block->data(), block->size()), 0), std::logic_error);
    EXPECT_THROW((void)f.stream_size(), std::logic_error);
}

// A pointer to a const object whose primitives are const binds and reads
// (DESIGN 774): a file (a handle; closed through the value, its close const)
// and a plain class whose read is const
TEST(IoFamilies_Tests, APointerToAConstObjectWithConstPrimitivesReads) {
    sgcl_test::TempDir dir("sgcl-families-const");
    io::file w = value_of(io::create(dir.str() + "/c"));
    ASSERT_EQ(value_of(w.write("const")), 5u);
    ASSERT_TRUE(w.close());
    tracked_ptr<io::file> held = make_tracked<io::file>(value_of(io::open(dir.str() + "/c")));
    tracked_ptr<const io::file> file = held;
    io::reader from_file(file);
    EXPECT_EQ(value_of(from_file.read_all_text()), "const");
    EXPECT_TRUE(from_file.close());
    EXPECT_TRUE(held->is_closed());

    tracked_ptr<ConstMinReader> m = make_tracked<ConstMinReader>();
    tracked_ptr<const ConstMinReader> plain = m;
    io::reader from_plain(plain);
    EXPECT_EQ(value_of(from_plain.read_all_text()), "ccc");
    EXPECT_EQ(m->left, 0u);
}

// Every call through a const object is made on it as const (DESIGN 774):
// the const read where a class has two, a mutable own read_all or read_from
// left for the generic body, the const call of a function object, the const
// read_at, seek, stream_size, write and close of a stream or a source; an
// object made const by make_tracked<const T> the same; a const own read_all
// taken. Each count of mutable calls stays 0 (on 7aaf5dfb0: 1 each)
TEST(IoFamilies_Tests, EveryCallThroughAConstObjectIsConst) {
    tracked_ptr block = make_tracked<array<byte, 4>>();
    slice<byte> buffer(block, block->data(), block->size());

    tracked_ptr<ConstAndMutableRead> two_reads = make_tracked<ConstAndMutableRead>();
    tracked_ptr<const ConstAndMutableRead> const_two_reads = two_reads;
    io::reader r(const_two_reads);
    EXPECT_EQ(value_of(r.read(buffer)), 0u);
    EXPECT_EQ(value_of(r.read_full(buffer)), 0u);
    EXPECT_EQ(value_of(async::spawn(r.async_read(buffer)).wait()), 0u);
    EXPECT_EQ(two_reads->mutable_calls, 0);

    tracked_ptr<ConstReadOwnMutableReadAll> own_all = make_tracked<ConstReadOwnMutableReadAll>();
    tracked_ptr<const ConstReadOwnMutableReadAll> const_own_all = own_all;
    io::reader a(const_own_all);
    EXPECT_TRUE(value_of(a.read_all()).empty());
    EXPECT_EQ(own_all->mutable_calls, 0);

    tracked_ptr<const ConstReadOwnMutableReadAll> defined_const = make_tracked<const ConstReadOwnMutableReadAll>();
    io::reader d(defined_const);
    EXPECT_TRUE(value_of(d.read_all()).empty());
    EXPECT_EQ(defined_const->mutable_calls, 0);

    tracked_ptr<ConstReadOwnConstReadAll> own_const = make_tracked<ConstReadOwnConstReadAll>();
    tracked_ptr<const ConstReadOwnConstReadAll> const_own_const = own_const;
    io::reader oc(const_own_const);
    EXPECT_TRUE(value_of(oc.read_all()).empty());
    EXPECT_EQ(own_const->own_calls, 1);

    tracked_ptr<ConstWriteOwnMutableReadFrom> own_from = make_tracked<ConstWriteOwnMutableReadFrom>();
    tracked_ptr<const ConstWriteOwnMutableReadFrom> const_own_from = own_from;
    io::writer w(const_own_from);
    tracked_ptr<ConstMinReader> source = make_tracked<ConstMinReader>();
    EXPECT_EQ(value_of(io::copy(w, io::reader(source))), 3u);
    EXPECT_EQ(own_from->mutable_calls, 0);

    tracked_ptr<ConstAndMutableCall> two_calls = make_tracked<ConstAndMutableCall>();
    tracked_ptr<const ConstAndMutableCall> const_two_calls = two_calls;
    io::reader c(const_two_calls);
    EXPECT_EQ(value_of(c.read(buffer)), 0u);
    EXPECT_EQ(two_calls->mutable_calls, 0);

    tracked_ptr<ConstAndMutableStream> two_streams = make_tracked<ConstAndMutableStream>();
    tracked_ptr<const ConstAndMutableStream> const_two_streams = two_streams;
    io::stream s(const_two_streams);
    EXPECT_EQ(value_of(s.read(buffer)), 0u);
    EXPECT_EQ(value_of(s.write(slice<const byte>(buffer))), 4u);
    EXPECT_TRUE(s.close());
    EXPECT_EQ(two_streams->mutable_calls, 0);

    tracked_ptr<ConstAndMutableRandom> two_randoms = make_tracked<ConstAndMutableRandom>();
    tracked_ptr<const ConstAndMutableRandom> const_two_randoms = two_randoms;
    io::random_source rs(const_two_randoms);
    EXPECT_EQ(value_of(rs.read_at(buffer, 0)), 0u);
    EXPECT_EQ(value_of(rs.seek(0)), 0u);
    EXPECT_EQ(value_of(rs.stream_size()), 7u);
    EXPECT_EQ(two_randoms->mutable_calls, 0);
}

// The providers' const forms read and write through the const object: the
// class's const primitive where it has two. On 7aaf5dfb0 the mutable ran in
// read_all, read_full, async_write and copy_from; write(text) and write(byte)
// call the const write directly and are kept as a control
TEST(IoFamilies_Tests, TheProvidersConstFormsCallTheConstPrimitive) {
    tracked_ptr block = make_tracked<array<byte, 4>>();
    slice<byte> buffer(block, block->data(), block->size());
    tracked_ptr<ProvidedConstAndMutableRead> r = make_tracked<ProvidedConstAndMutableRead>();
    const ProvidedConstAndMutableRead& cr = *r;
    EXPECT_TRUE(value_of(cr.read_all()).empty());
    EXPECT_EQ(value_of(cr.read_full(buffer)), 0u);
    EXPECT_EQ(r->mutable_calls, 0);

    tracked_ptr<ProvidedConstAndMutableWrite> w = make_tracked<ProvidedConstAndMutableWrite>();
    const ProvidedConstAndMutableWrite& cw = *w;
    EXPECT_EQ(value_of(cw.write("four")), 4u);
    EXPECT_EQ(value_of(cw.write(byte{1})), 1u);
    EXPECT_EQ(w->mutable_calls, 0);
    EXPECT_EQ(value_of(async::spawn(cw.async_write("four")).wait()), 4u);
    EXPECT_EQ(w->mutable_calls, 0);
    tracked_ptr<ConstMinReader> source = make_tracked<ConstMinReader>();
    EXPECT_EQ(value_of(cw.copy_from(io::reader(source))), 3u);
    EXPECT_EQ(w->mutable_calls, 0);
}

// A serial port through a pointer to const (DESIGN 774): its primitives
// are const, as every handle's; a port of nothing fails as a closed one
TEST(IoFamilies_Tests, ASerialPortBindsThroughAPointerToConst) {
    tracked_ptr<io::serial_port> held = make_tracked<io::serial_port>();
    tracked_ptr<const io::serial_port> port = held;
    io::stream s(port);
    tracked_ptr block = make_tracked<array<byte, 4>>();
    EXPECT_EQ(error_of(s.read(slice<byte>(block, block->data(), block->size()))).code(), io::errc::closed);
    EXPECT_EQ(error_of(s.write(slice<const byte>(block, block->data(), block->size()))).code(), io::errc::closed);
    EXPECT_TRUE(s.close());
}
