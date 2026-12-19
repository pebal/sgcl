//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: the interface values (DESIGN 763, MIXINS.md §8–§9): io::reader,
// io::writer, io::stream, io::random_source and io::fs made from a handle,
// a tracked_ptr, a unique_ptr temporary, a temporary, a callable and the
// process's streams; every operation of every family through its value on
// the members of io and on minimal classes of the test's own; the derived
// operation of a class with its own; a value kept in a managed object past
// the call and read after a collection; a cycle through a value collected;
// the boundaries of the functions over values.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/collector.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs_file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/os.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/virtual_fs.h>

#include <algorithm>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <typeinfo>

using namespace sgcl;

namespace {
    namespace F = io::family;

    span<const byte> bytes(std::string_view s) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string chars(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // The minimal reader of a program: the line, read of pieces of at most n bytes
    struct MinReader {
        using families = sgcl::families<F::reader>;

        std::string text;
        size_t n = 3;
        size_t pos = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min({out.size(), n, text.size() - pos});
            std::memcpy(out.data(), text.data() + pos, k);
            pos += k;
            return k;
        }
    };

    // A reader with the async half alone: the value makes read of it
    struct MinAsyncReader {
        using families = sgcl::families<F::reader>;

        std::string text;
        size_t pos = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            size_t k = std::min(out.size(), text.size() - pos);
            std::memcpy(out.data(), text.data() + pos, k);
            pos += k;
            co_return k;
        }
    };

    // The minimal writer, counting its calls (a copy with a write_to source is one call)
    struct MinWriter {
        using families = sgcl::families<F::writer>;

        std::string got;
        int calls = 0;

        expected<size_t, io::error> write(span<const byte> in) {
            ++calls;
            got.append(chars(in));
            return in.size();
        }
    };

    // A writer that fails after n bytes
    struct FailingWriter {
        using families = sgcl::families<F::writer>;

        size_t room;
        std::string got;

        expected<size_t, io::error> write(span<const byte> in) {
            if (in.size() > room) {
                got.append(chars(in.first(room)));
                size_t took = room;
                room = 0;
                return unexpected(io::error(std::make_error_code(std::errc::no_space_on_device), "write", {}, took));
            }
            room -= in.size();
            got.append(chars(in));
            return in.size();
        }
    };

    // A reader whose read throws: the exception reaches the caller of the value
    struct ThrowingReader {
        using families = sgcl::families<F::reader>;

        expected<size_t, io::error> read(span<byte>) {
            throw std::runtime_error("a program's read threw");
        }
    };

    // A class with its own read_all, counted: the value calls it, not the generic
    struct OwnReadAll : io::mixin::reader<OwnReadAll> {
        using families = sgcl::families<F::reader>;

        std::string text = "own";
        size_t pos = 0;
        static inline int own_calls = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min(out.size(), text.size() - pos);
            std::memcpy(out.data(), text.data() + pos, k);
            pos += k;
            return k;
        }

        expected<vector<byte>, io::error> read_all() {
            ++own_calls;
            pos = text.size();
            return vector<byte>(reinterpret_cast<const byte*>(text.data()), reinterpret_cast<const byte*>(text.data()) + text.size());
        }

        // an overload set in the class: the class's own
        expected<vector<byte>, io::error> read_all(size_t) {
            return read_all();
        }
    };

    // The provider's forms alone: the generic runs through the value
    struct ProviderOnly : io::mixin::reader<ProviderOnly> {
        using families = sgcl::families<F::reader>;

        std::string text = "provider";
        size_t pos = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min(out.size(), text.size() - pos);
            std::memcpy(out.data(), text.data() + pos, k);
            pos += k;
            return k;
        }
    };

    // A closer counting its closes; a stream of the program's
    struct MinStream {
        using families = sgcl::families<F::reader, F::writer, F::closer>;

        std::string held;
        size_t pos = 0;
        int closes = 0;

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min(out.size(), held.size() - pos);
            std::memcpy(out.data(), held.data() + pos, k);
            pos += k;
            return k;
        }

        expected<size_t, io::error> write(span<const byte> in) {
            held.append(chars(in));
            return in.size();
        }

        expected<void, io::error> close() {
            ++closes;
            return {};
        }
    };

    // A random source of the program's: read_at, seek and stream_size
    struct MinRandom {
        using families = sgcl::families<F::reader_at, F::seeker>;

        std::string text = "0123456789";
        uint64_t at = 0;

        expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) {
            if (offset >= text.size()) {
                return 0;
            }
            size_t k = std::min<size_t>(out.size(), text.size() - size_t(offset));
            std::memcpy(out.data(), text.data() + offset, k);
            return k;
        }

        expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) {
            int64_t base = from == io::seek_from::begin ? 0 : from == io::seek_from::current ? int64_t(at) : int64_t(text.size());
            if (base + offset < 0) {
                return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "seek", {}));
            }
            at = uint64_t(base + offset);
            return at;
        }

        expected<uint64_t, io::error> stream_size() {
            return text.size();
        }
    };

    // A file system of the program's: one file
    struct MinFs {
        using families = sgcl::families<F::file_system>;

        expected<io::file_info, io::error> stat(std::string_view name) const {
            if (name != "." && name != "one") {
                return unexpected(io::error(std::make_error_code(std::errc::no_such_file_or_directory), "stat", string(name)));
            }
            io::file_info i;
            i.name = string(name);
            i.type = name == "." ? io::file_type::directory : io::file_type::regular;
            i.size = name == "." ? 0 : 3;
            return i;
        }

        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view name) const {
            if (name != ".") {
                return unexpected(io::error(std::make_error_code(std::errc::not_a_directory), "read_dir", string(name)));
            }
            return vector<io::directory_entry>{io::directory_entry{string("one"), string("one"), io::file_type::regular}};
        }

        expected<vector<byte>, io::error> read_file(std::string_view name) const {
            if (name != "one") {
                return unexpected(io::error(std::make_error_code(std::errc::no_such_file_or_directory), "read_file", string(name)));
            }
            return vector<byte>{byte('o'), byte('n'), byte('e')};
        }
    };

    // A type the program cannot change: its families and its adapters in family_traits
    namespace vendor {
        struct source {
            std::string data = "vendor";
            size_t at = 0;

            size_t fetch(void* out, size_t n) {
                n = std::min(n, data.size() - at);
                std::memcpy(out, data.data() + at, n);
                at += n;
                return n;
            }
        };
    }

    // The managed object that keeps a value past the call, and the cycle
    struct Holder {
        io::reader source;
        io::writer sink;
        io::stream duplex;
        io::random_source random;
        io::fs tree;
    };

    struct BackReader {
        using families = sgcl::families<F::reader>;
        tracked_ptr<Holder> back;
        expected<size_t, io::error> read(span<byte>) { return 0; }
    };

    struct BackWriter {
        using families = sgcl::families<F::writer>;
        tracked_ptr<Holder> back;
        expected<size_t, io::error> write(span<const byte> b) { return b.size(); }
    };

    struct BackStream {
        using families = sgcl::families<F::reader, F::writer, F::closer>;
        tracked_ptr<Holder> back;
        expected<size_t, io::error> read(span<byte>) { return 0; }
        expected<size_t, io::error> write(span<const byte> b) { return b.size(); }
        expected<void, io::error> close() { return {}; }
    };

    struct BackRandom {
        using families = sgcl::families<F::reader_at, F::seeker>;
        tracked_ptr<Holder> back;
        expected<size_t, io::error> read_at(span<byte>, uint64_t) { return 0; }
        expected<uint64_t, io::error> seek(int64_t, io::seek_from) { return 0; }
        expected<uint64_t, io::error> stream_size() { return 0; }
    };

    struct BackFs : MinFs {
        tracked_ptr<Holder> back;
    };

    std::string text_of(const expected<vector<byte>, io::error>& r) {
        return chars(slice<const byte>(r.value()));
    }

    // A writer no other test binds: the managed object of its binding is
    // the only one of its type in the process
    struct OnlyHereWriter {
        using families = sgcl::families<F::writer>;
        expected<size_t, io::error> write(span<const byte> b) { return b.size(); }
    };

    // The live objects of one type after a full cycle, by the type's name
    // (RULES §7: types compared by name); a type that only this test makes
    // counts the test's own objects whatever other tests' garbage does
    size_t live_of(const std::type_info& t) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (s.type && !s.buffers && std::string_view(s.type->name()) == std::string_view(t.name())) {
                n += s.live_objects;
            }
        }
        return n;
    }

    vector<byte> room(size_t n) {
        return vector<byte>(n);
    }
}

template<>
struct sgcl::family_traits<vendor::source> {
    using families = sgcl::families<io::family::reader>;

    static expected<size_t, io::error> read(vendor::source& s, span<byte> b) {
        return s.fetch(b.data(), b.size());
    }
};

// ---------------------------------------------------------------- what a value is made from
TEST(IoFamiliesValues_Tests, AReaderFromEveryForm) {
    // a handle: its state bound, the handle may go first
    io::reader from_handle;
    {
        io::buffer b(std::string_view("handle"));
        from_handle = b;
    }
    EXPECT_EQ(value_of(from_handle.read_all_text()), "handle");

    // a tracked_ptr: held
    tracked_ptr<MinReader> p = make_tracked<MinReader>(MinReader{.text = "tracked"});
    io::reader from_ptr(p);
    EXPECT_EQ(value_of(from_ptr.read_all_text()), "tracked");

    // a root_ptr: its object held by a tracked_ptr of it
    root_ptr<MinReader> rooted(make_tracked<MinReader>(MinReader{.text = "rooted"}));
    io::reader from_root(rooted);
    EXPECT_EQ(value_of(from_root.read_all_text()), "rooted");

    // a unique_ptr from make_tracked, as a temporary: taken over
    io::reader from_unique(make_tracked<MinReader>(MinReader{.text = "unique"}));
    EXPECT_EQ(value_of(from_unique.read_all_text()), "unique");

    // a temporary: copied into a managed object of its own
    io::reader from_temporary(MinReader{.text = "temporary"});
    EXPECT_EQ(value_of(from_temporary.read_all_text()), "temporary");

    // a callable: copied into a managed object of its own
    int left = 2;
    io::reader from_callable([&left](span<byte> b) -> expected<size_t, io::error> {
        if (!left || b.empty()) {
            return 0;
        }
        --left;
        b[0] = byte('c');
        return 1;
    });
    EXPECT_EQ(value_of(from_callable.read_all_text()), "cc");

    // a type the program cannot change, through its family_traits
    tracked_ptr<vendor::source> v = make_tracked<vendor::source>();
    io::reader from_vendor(v);
    EXPECT_EQ(value_of(from_vendor.read_all_text()), "vendor");

    // the process's streams: no owner
    io::reader from_static(io::stdin);
    EXPECT_TRUE(from_static);
    EXPECT_EQ(from_static.fd(), 0);
    io::writer to_discard(io::discard);
    EXPECT_EQ(value_of(to_discard.write("dropped")), 7u);

    // a null pointer and an empty handle make an empty value
    tracked_ptr<MinReader> none;
    EXPECT_FALSE(io::reader(none));
    EXPECT_FALSE(io::reader(io::file()));
    EXPECT_FALSE(io::reader());
}

// ---------------------------------------------------------------- every operation through the value
TEST(IoFamiliesValues_Tests, EveryOperationOfAReaderThroughTheValue) {
    // own_read and own_async: which halves are the class's own (has_read.md:
    // false for a class with async_read alone, whose read waits for the task)
    auto check = [](const io::reader& r, std::string_view all, bool own_read, bool own_async) {
        EXPECT_TRUE(r);
        EXPECT_EQ(r.has_read(), own_read);
        EXPECT_EQ(r.has_async_read(), own_async);
        auto first = room(2);
        ASSERT_EQ(value_of(r.read(first.as_slice())), 2u);
        EXPECT_EQ(chars(slice<const byte>(first)), all.substr(0, 2));
        auto next = room(3);
        ASSERT_EQ(value_of(r.read_full(next.as_slice())), 3u);
        EXPECT_EQ(chars(slice<const byte>(next)), all.substr(2, 3));
        EXPECT_EQ(value_of(r.read_all_text()), all.substr(5));
        EXPECT_EQ(value_of(r.read(first.as_slice())), 0u);   // the end
        EXPECT_TRUE(r.close());   // nothing to close: success
    };
    check(io::reader(make_tracked<MinReader>(MinReader{.text = "0123456789", .n = 4})), "0123456789", true, false);
    check(io::reader(make_tracked<MinAsyncReader>(MinAsyncReader{.text = "0123456789"})), "0123456789", false, true);
    check(io::reader(io::buffer(std::string_view("0123456789"))), "0123456789", true, true);
    io::buffer src(std::string_view("0123456789"));
    check(io::reader(io::buffered_reader(src)), "0123456789", true, true);
    check(io::reader(io::limit_reader(io::buffer(std::string_view("0123456789xx")), 10)), "0123456789", true, true);

    // read_all, copy_to, and the async forms
    io::reader r(make_tracked<MinReader>(MinReader{.text = "copy this"}));
    tracked_ptr<MinWriter> w = make_tracked<MinWriter>();
    ASSERT_EQ(value_of(r.copy_to(w)), 9u);
    EXPECT_EQ(w->got, "copy this");
    io::reader r2(make_tracked<MinReader>(MinReader{.text = "all of it"}));
    EXPECT_EQ(text_of(r2.read_all()), "all of it");
    io::reader r3(make_tracked<MinReader>(MinReader{.text = "async forms"}));
    auto t = async::spawn(r3.async_read_all_text());
    EXPECT_EQ(value_of(t.wait()), "async forms");
    io::reader r4(make_tracked<MinReader>(MinReader{.text = "async copy"}));
    tracked_ptr<MinWriter> w2 = make_tracked<MinWriter>();
    auto t2 = async::spawn(r4.async_copy_to(w2));
    EXPECT_EQ(value_of(t2.wait()), 10u);
    EXPECT_EQ(w2->got, "async copy");
    io::reader r5(make_tracked<MinReader>(MinReader{.text = "full"}));
    auto buf = room(4);
    auto t3 = async::spawn(r5.async_read_full(buf.as_slice()));
    EXPECT_EQ(value_of(t3.wait()), 4u);
    EXPECT_EQ(chars(slice<const byte>(buf)), "full");
    io::reader r6(make_tracked<MinReader>(MinReader{.text = "async all"}));
    auto t4 = async::spawn(r6.async_read_all());
    EXPECT_EQ(text_of(t4.wait()), "async all");
    async::scheduler::stop();
}

TEST(IoFamiliesValues_Tests, EveryOperationOfAWriterThroughTheValue) {
    auto check = [](const io::writer& w, auto got) {
        EXPECT_TRUE(w);
        EXPECT_TRUE(w.has_write());
        ASSERT_EQ(value_of(w.write(bytes("ab"))), 2u);          // bytes
        ASSERT_EQ(value_of(w.write("cd")), 2u);                 // a literal
        ASSERT_EQ(value_of(w.write(string("ef"))), 2u);         // a string
        ASSERT_EQ(value_of(w.write(std::string_view("gh"))), 2u);
        ASSERT_EQ(value_of(w.write(byte('i'))), 1u);            // one byte
        ASSERT_EQ(value_of(w.copy_from(io::buffer(std::string_view("jk")))), 2u);
        ASSERT_EQ(value_of(io::write(w, "lm")), 2u);            // the free function over the value
        ASSERT_EQ(value_of(io::copy(w, io::buffer(std::string_view("no")))), 2u);
        EXPECT_EQ(got(), "abcdefghijklmno");
        EXPECT_TRUE(w.close());
    };
    tracked_ptr<MinWriter> m = make_tracked<MinWriter>();
    check(io::writer(m), [&] { return m->got; });
    io::buffer b;
    check(io::writer(b), [&] { return std::string(b.text().as_string_view()); });
    io::buffer under;
    io::buffered_writer bw(under);
    check(io::writer(bw), [&] { (void)bw.close(); return std::string(under.text().as_string_view()); });
    std::string lambda_got;
    check(io::writer([&](span<const byte> d) { lambda_got.append(chars(d)); }), [&] { return lambda_got; });

    // the async forms keep what they write: a string by its owner, a literal copied on entry
    io::buffer out;
    io::writer w(out);
    string kept("held by the task");
    auto t = async::spawn(w.async_write(kept));
    EXPECT_EQ(value_of(t.wait()), 16u);
    auto t2 = async::spawn(w.async_write("and a literal"));
    EXPECT_EQ(value_of(t2.wait()), 13u);
    auto t3 = async::spawn(io::async_write(w, byte('!')));
    EXPECT_EQ(value_of(t3.wait()), 1u);
    auto t4 = async::spawn(w.async_copy_from(io::buffer(std::string_view(" copied"))));
    EXPECT_EQ(value_of(t4.wait()), 7u);
    EXPECT_EQ(out.text(), "held by the taskand a literal! copied");
    async::scheduler::stop();
}

TEST(IoFamiliesValues_Tests, EveryOperationOfAStreamThroughTheValue) {
    tracked_ptr<MinStream> m = make_tracked<MinStream>();
    io::stream s(m);
    EXPECT_TRUE(s && s.has_read() && s.has_write() && !s.has_async_read() && !s.has_async_write());
    ASSERT_EQ(value_of(s.write("ping")), 4u);
    ASSERT_EQ(value_of(s.write(bytes("-pong"))), 5u);
    auto buf = room(4);
    ASSERT_EQ(value_of(s.read(buf.as_slice())), 4u);
    EXPECT_EQ(chars(slice<const byte>(buf)), "ping");
    EXPECT_EQ(value_of(s.read_all_text()), "-pong");
    EXPECT_TRUE(s.close());
    EXPECT_EQ(m->closes, 1);

    // the halves share the owner and the object
    io::reader r = s.as_reader();
    io::writer w = s.as_writer();
    EXPECT_TRUE(r && w && r.has_close() && w.has_close());
    ASSERT_EQ(value_of(w.write("x")), 1u);
    EXPECT_EQ(value_of(r.read_all_text()), "x");
    io::reader converted = s;   // a stream is a reader
    EXPECT_TRUE(converted == r);
    EXPECT_EQ(value_of(io::copy(s, io::buffer(std::string_view("yz")))), 2u);   // the functions take it as either half
    EXPECT_EQ(value_of(io::read_all_text(s)), "yz");
    EXPECT_TRUE(async::spawn(s.async_close()).wait());
    EXPECT_EQ(m->closes, 2);

    // a file is a stream (reader, writer, closer); a buffer is not (no close).
    // Opened to read and write: io::create opens for writing alone (create.md)
    sgcl_test::TempDir dir("sgcl-families-values");
    io::file f = io::open(dir.str() + "/s", io::open_flags::read | io::open_flags::write | io::open_flags::create | io::open_flags::truncate).value();
    io::stream fs(f);
    ASSERT_EQ(value_of(fs.write("on disk")), 7u);
    EXPECT_TRUE(f.seek(0));
    EXPECT_EQ(value_of(fs.read_all_text()), "on disk");
    EXPECT_EQ(fs.fd(), f.fd());
    EXPECT_TRUE(fs.close());
    EXPECT_TRUE(f.is_closed());
    static_assert(!std::is_constructible_v<io::stream, io::buffer>);

    // the derived forms of both halves, and the async forms
    tracked_ptr<MinStream> m2 = make_tracked<MinStream>();
    io::stream s2(m2);
    ASSERT_EQ(value_of(s2.copy_from(io::buffer(std::string_view("abcdef")))), 6u);
    auto two = room(2);
    ASSERT_EQ(value_of(s2.read_full(two.as_slice())), 2u);
    EXPECT_EQ(text_of(s2.read_all()), "cdef");
    auto t = async::spawn(s2.async_write("gh"));
    EXPECT_EQ(value_of(t.wait()), 2u);
    auto t2 = async::spawn(s2.async_read_all_text());
    EXPECT_EQ(value_of(t2.wait()), "gh");
    tracked_ptr<MinWriter> sink = make_tracked<MinWriter>();
    ASSERT_EQ(value_of(s2.write("ij")), 2u);
    auto t3 = async::spawn(s2.async_copy_to(sink));
    EXPECT_EQ(value_of(t3.wait()), 2u);
    EXPECT_EQ(sink->got, "ij");
    async::scheduler::stop();
}

TEST(IoFamiliesValues_Tests, EveryOperationOfARandomSourceThroughTheValue) {
    auto check = [](const io::random_source& src, std::string_view all) {
        EXPECT_TRUE(src);
        EXPECT_EQ(value_of(src.stream_size()), all.size());
        auto buf = room(4);
        ASSERT_EQ(value_of(src.read_at(buf.as_slice(), 6)), 4u);
        EXPECT_EQ(chars(slice<const byte>(buf)), all.substr(6, 4));
        EXPECT_EQ(value_of(src.read_at(buf.as_slice(), all.size())), 0u);   // the end
        EXPECT_EQ(value_of(src.seek(3, io::seek_from::begin)), 3u);
        EXPECT_EQ(value_of(src.tell()), 3u);
        EXPECT_EQ(value_of(src.stream_size()), all.size());   // the position kept
        EXPECT_EQ(value_of(src.tell()), 3u);
        EXPECT_TRUE(src.rewind());
        EXPECT_EQ(value_of(src.tell()), 0u);
        auto t = async::spawn(src.async_read_at(buf.as_slice(), 2));   // the class's own, or read_at on the pool
        ASSERT_EQ(value_of(t.wait()), 4u);
        EXPECT_EQ(chars(slice<const byte>(buf)), all.substr(2, 4));
    };
    tracked_ptr<MinRandom> m = make_tracked<MinRandom>();
    io::random_source from_program(m);
    EXPECT_FALSE(from_program.has_async_read_at());
    check(from_program, "0123456789");
    check(io::random_source(MinRandom{}), "0123456789");

    sgcl_test::TempDir dir("sgcl-families-values");
    // opened to read and write: io::create opens for writing alone (create.md)
    io::file f = io::open(dir.str() + "/r", io::open_flags::read | io::open_flags::write | io::open_flags::create | io::open_flags::truncate).value();
    ASSERT_TRUE(f.write("0123456789"));
    io::random_source from_file(f);
    EXPECT_TRUE(from_file.has_async_read_at());
    check(from_file, "0123456789");
    EXPECT_EQ(value_of(f.stream_size()), 10u);   // the handle's own: fstat
    EXPECT_EQ(value_of(f.tell()), 0u);
    (void)f.close();
    async::scheduler::stop();
}

TEST(IoFamiliesValues_Tests, EveryOperationOfAFileSystemThroughTheValue) {
    auto check = [](const io::fs& fs) {
        EXPECT_TRUE(fs);
        EXPECT_TRUE(fs.stat("one"));
        EXPECT_EQ(value_of(fs.stat("one")).size, 3u);
        EXPECT_EQ(value_of(fs.read_dir(".")).size(), 1u);
        EXPECT_EQ(chars(slice<const byte>(value_of(fs.read_file("one")))), "one");
        EXPECT_EQ(value_of(fs.read_text("one")), "one");
        EXPECT_EQ(value_of(io::read_all_text(fs.open("one").value())), "one");   // open made of read_file
        EXPECT_EQ(fs.write_file("x", "y").error().code(), std::errc::read_only_file_system);
        EXPECT_TRUE(fs.exists("one") && !fs.exists("two"));
    };
    tracked_ptr<MinFs> m = make_tracked<MinFs>();
    io::fs from_ptr(m);
    check(from_ptr);
    check(io::fs(MinFs{}));
    check(io::fs(make_tracked<MinFs>()));
    EXPECT_TRUE(from_ptr == io::fs(m));
    EXPECT_FALSE(from_ptr == io::fs(MinFs{}));
    io::fs empty;
    EXPECT_FALSE(empty);
    EXPECT_THROW((void)empty.stat("one"), std::logic_error);   // an empty value (DESIGN 781)
}

// ---------------------------------------------------------------- stream_size of the members (DESIGN 722, 732)
TEST(IoFamiliesValues_Tests, StreamSizeOfEveryMember) {
    sgcl_test::TempDir dir("sgcl-families-values");
    io::file f = io::create(dir.str() + "/size").value();
    ASSERT_TRUE(f.write("twelve bytes"));
    ASSERT_TRUE(f.seek(5));
    EXPECT_EQ(value_of(f.stream_size()), 12u);
    EXPECT_EQ(value_of(f.tell()), 5u);           // the position kept
    (void)f.close();

    io::buffer b(std::string_view("five!"));
    EXPECT_EQ(value_of(b.stream_size()), 5u);    // mixin::seeker: the bytes held
    EXPECT_EQ(b.size(), 5u);                     // the class's own, in its own form

    io::fs m = io::memory_fs();
    ASSERT_TRUE(m.write_file("f", "seven b"));
    io::fs_file ff = m.open_file("f").value();
    EXPECT_EQ(value_of(ff.stream_size()), 7u);   // the tree's stat
    (void)ff.close();

    io::random_source empty;
    EXPECT_FALSE(empty);
}

// ---------------------------------------------------------------- the class's own derived operation
TEST(IoFamiliesValues_Tests, TheClassesOwnDerivedOperationIsCalled) {
    OwnReadAll::own_calls = 0;
    io::reader own(make_tracked<OwnReadAll>());
    EXPECT_EQ(text_of(own.read_all()), "own");
    EXPECT_EQ(OwnReadAll::own_calls, 1);         // the value took the class's own, an overload set
    io::reader generic(make_tracked<ProviderOnly>());
    EXPECT_EQ(text_of(generic.read_all()), "provider");
    EXPECT_EQ(OwnReadAll::own_calls, 1);         // the provider's forwarder is not the class's own: the generic ran
    tracked_ptr<OwnReadAll> by_name = make_tracked<OwnReadAll>();
    EXPECT_EQ(text_of(by_name->read_all()), "own");
    EXPECT_EQ(OwnReadAll::own_calls, 2);
    tracked_ptr<ProviderOnly> provider = make_tracked<ProviderOnly>();
    EXPECT_EQ(value_of(provider->read_all_text()), "provider");   // the provider's form, by name, over a value of the object
    static_assert(io::detail::own_read_all<OwnReadAll>() && !io::detail::own_read_all<ProviderOnly>() && !io::detail::own_read_all<MinReader>());

    // a buffer as the source of a copy hands over what it holds in one
    // write (its own write_to), where the loop would write 32 KB blocks
    io::buffer big(slice<const byte>(vector<byte>(100000, byte('b'))));
    tracked_ptr<MinWriter> one = make_tracked<MinWriter>();
    ASSERT_EQ(value_of(io::copy(one, big)), 100000u);
    EXPECT_EQ(one->calls, 1);
    tracked_ptr<MinWriter> four = make_tracked<MinWriter>();
    ASSERT_EQ(value_of(io::copy(four, make_tracked<MinReader>(MinReader{.text = std::string(100000, 'r'), .n = 100000}))), 100000u);
    EXPECT_EQ(four->calls, 4);                   // 32 KB blocks: 3 full and the rest
}

// ---------------------------------------------------------------- kept past the call, and a cycle collected (DoD 10)
TEST(IoFamiliesValues_Tests, AValueKeepsItsObjectPastTheCallAndACycleIsCollected) {
    tracked_ptr<Holder> h;
    off_frame([&] {
        tracked_ptr<MinReader> src = make_tracked<MinReader>(MinReader{.text = "kept past the call"});
        tracked_ptr<MinFs> tree = make_tracked<MinFs>();
        h = make_tracked<Holder>(Holder{.source = io::reader(src), .sink = io::writer(MinWriter{}), .duplex = io::stream(MinStream{}), .random = io::random_source(MinRandom{}), .tree = io::fs(tree)});
    });
    collector::force_collect(true);
    // the objects touched only inside off_frame (RULES §7 "Counting objects"):
    // a string read here would leave a dead word in this frame, counted alive
    // below and gone by the final count
    off_frame([&] {
        EXPECT_EQ(value_of(h->source.read_all_text()), "kept past the call");
        EXPECT_EQ(value_of(h->sink.write("still writes")), 12u);
        EXPECT_EQ(value_of(h->duplex.write("still a stream")), 14u);
        EXPECT_EQ(value_of(h->random.stream_size()), 10u);
        EXPECT_EQ(value_of(h->tree.read_text("one")), "one");
    });

    // a cycle through each value: the program's object holds the value, the
    // value's object holds the program's object; nothing of either survives.
    // Watched by weak pointers to the cycle's own objects, not by the
    // process's live count, which other tests' garbage dying meanwhile moves
    // (DESIGN 947 point 4: 5896 against 5899 in the net test of this form)
    weak_ptr<Holder> holder_gone;
    weak_ptr<BackReader> reader_gone;
    weak_ptr<BackWriter> writer_gone;
    weak_ptr<BackStream> stream_gone;
    weak_ptr<BackRandom> random_gone;
    weak_ptr<BackFs> fs_gone;
    off_frame([&] {
        h = nullptr;
        tracked_ptr<Holder> holder = make_tracked<Holder>();
        tracked_ptr<BackReader> r = make_tracked<BackReader>();
        tracked_ptr<BackWriter> w = make_tracked<BackWriter>();
        tracked_ptr<BackStream> s = make_tracked<BackStream>();
        tracked_ptr<BackRandom> rs = make_tracked<BackRandom>();
        tracked_ptr<BackFs> fs = make_tracked<BackFs>();
        r->back = holder;
        w->back = holder;
        s->back = holder;
        rs->back = holder;
        fs->back = holder;
        holder->source = io::reader(r);
        holder->sink = io::writer(w);
        holder->duplex = io::stream(s);
        holder->random = io::random_source(rs);
        holder->tree = io::fs(fs);
        EXPECT_EQ(value_of(holder->sink.write("in the cycle")), 12u);
        holder_gone = holder;
        reader_gone = r;
        writer_gone = w;
        stream_gone = s;
        random_gone = rs;
        fs_gone = fs;
    });
    collector::force_collect(true);
    EXPECT_TRUE(holder_gone.expired());
    EXPECT_TRUE(reader_gone.expired());
    EXPECT_TRUE(writer_gone.expired());
    EXPECT_TRUE(stream_gone.expired());
    EXPECT_TRUE(random_gone.expired());
    EXPECT_TRUE(fs_gone.expired());

    // a binding of a callable or a temporary is one managed object, the
    // copy's (io/detail/bind.h: its only allocation, a Boxed of the type);
    // of a handle or a tracked_ptr none. Counted by the types of the
    // test's own: a lambda's and OnlyHereWriter, which nothing else makes,
    // and the boxes a handle or a pointer would need were they copied
    auto callable = [](span<byte>) -> expected<size_t, io::error> { return 0; };
    using CallableBox = io::detail::Boxed<decltype(callable)>;
    using WriterBox = io::detail::Boxed<OnlyHereWriter>;
    using ReaderBox = io::detail::Boxed<MinReader>;
    using BufferBox = io::detail::Boxed<io::buffer>;
    ASSERT_EQ(live_of(typeid(CallableBox)), 0u);
    ASSERT_EQ(live_of(typeid(WriterBox)), 0u);
    off_frame([&] {
        io::reader a(decltype(callable){callable});   // a copy of the lambda, a temporary
        io::writer b(OnlyHereWriter{});
        EXPECT_EQ(live_of(typeid(CallableBox)), 1u);
        EXPECT_EQ(live_of(typeid(WriterBox)), 1u);
        EXPECT_TRUE(a && b);                          // both used past the counts: held by this frame for them
    });
    off_frame([&] {
        tracked_ptr<MinReader> p = make_tracked<MinReader>();
        io::buffer buf;
        const size_t readers = live_of(typeid(ReaderBox));
        const size_t buffers = live_of(typeid(BufferBox));
        io::reader a(p);
        io::reader c(a);
        io::writer d(buf);
        EXPECT_LE(live_of(typeid(ReaderBox)), readers);   // the object held, none made (other tests' garbage may only go)
        EXPECT_LE(live_of(typeid(BufferBox)), buffers);   // the buffer's own state bound, none made
        EXPECT_TRUE(a == c && bool(d));                   // used past the counts
    });
}

// ---------------------------------------------------------------- the destructor zeroes the object word (RULES 3.5)
// A value destroyed in a slot the collector still reads (a dead frame, a
// reset optional in a managed object) must root nothing: its object word is
// zeroed by the destructor. Looked at through the raw storage (the probe's
// own way, not the library's). Fails on fb9ee35e0: the word stood after the
// destructor (DESIGN 734 named the defect for io::reader, io::writer, io::fs)
TEST(IoFamiliesValues_Tests, TheDestructorZeroesTheObjectWord) {
    auto word_after_death = []<class V, class X>(std::type_identity<V>, const X& x) {
        alignas(V) unsigned char room[sizeof(V)];
        V* v = new (room) V(x);
        void* alive = nullptr;
        std::memcpy(&alive, room + sizeof(void*), sizeof alive);
        v->~V();
        void* dead = nullptr;
        std::memcpy(&dead, room + sizeof(void*), sizeof dead);
        EXPECT_NE(alive, nullptr);
        EXPECT_EQ(dead, nullptr);
    };
    io::buffer b;
    io::fs m = io::memory_fs();
    tracked_ptr<MinStream> s = make_tracked<MinStream>();
    tracked_ptr<MinRandom> r = make_tracked<MinRandom>();
    word_after_death(std::type_identity<io::reader>(), b);
    word_after_death(std::type_identity<io::writer>(), b);
    word_after_death(std::type_identity<io::fs>(), m);
    word_after_death(std::type_identity<io::stream>(), s);
    word_after_death(std::type_identity<io::random_source>(), r);
}

// ---------------------------------------------------------------- the boundaries of the functions over values
TEST(IoFamiliesValues_Tests, BoundariesOfTheFunctionsOverValues) {
    // an empty buffer is 0 at once; one byte; the end before the first byte
    // is 0; the end part way is unexpected_eof with the count
    io::reader r(make_tracked<MinReader>(MinReader{.text = "abcde", .n = 2}));
    auto none = room(0);
    EXPECT_EQ(value_of(io::read_full(r, none.as_slice())), 0u);
    auto one = room(1);
    ASSERT_EQ(value_of(io::read_full(r, one.as_slice())), 1u);
    EXPECT_EQ(one[0], byte('a'));
    auto six = room(6);
    auto part = io::read_full(r, six.as_slice());
    ASSERT_FALSE(part);
    EXPECT_EQ(part.error().code(), io::errc::unexpected_eof);
    EXPECT_EQ(part.error().count(), 4u);
    EXPECT_EQ(chars(slice<const byte>(six).first(4)), "bcde");
    EXPECT_EQ(value_of(io::read_full(r, six.as_slice())), 0u);   // the end
    EXPECT_EQ(value_of(io::read_all(r)).size(), 0u);
    EXPECT_EQ(value_of(io::read_all_text(r)), "");

    // a writer that fails after partial progress: the error, with what went through
    tracked_ptr<FailingWriter> failing = make_tracked<FailingWriter>(FailingWriter{.room = 3});
    auto put = io::copy(failing, io::buffer(std::string_view("abcdef")));
    ASSERT_FALSE(put);
    EXPECT_EQ(put.error().code(), std::make_error_code(std::errc::no_space_on_device));
    EXPECT_EQ(failing->got, "abc");

    // an exception from a program's read reaches the caller of the value
    io::reader throwing(make_tracked<ThrowingReader>());
    auto buf = room(4);
    EXPECT_THROW((void)throwing.read(buf.as_slice()), std::runtime_error);
    EXPECT_THROW((void)io::read_all(throwing), std::runtime_error);

    // the empty value: every operation but bool and == throws logic_error
    // (DESIGN 781; the full set in empty_values.cpp), the functions too
    io::reader empty;
    io::writer empty_w;
    EXPECT_FALSE(empty);
    EXPECT_THROW((void)empty.has_read(), std::logic_error);
    EXPECT_THROW((void)empty.fd(), std::logic_error);
    EXPECT_THROW((void)empty.close(), std::logic_error);
    EXPECT_THROW((void)empty_w.close(), std::logic_error);
    EXPECT_THROW((void)empty.async_close(), std::logic_error);
    EXPECT_THROW((void)io::read_all(empty), std::logic_error);
    EXPECT_THROW((void)io::copy(empty_w, r), std::logic_error);
    EXPECT_THROW((void)io::copy(io::writer(failing), empty), std::logic_error);

    // == by object: two values of one handle are equal, of two states not
    io::buffer b1, b2;
    EXPECT_TRUE(io::reader(b1) == io::reader(b1));
    EXPECT_FALSE(io::reader(b1) == io::reader(b2));
    io::reader copy = io::reader(b1);
    EXPECT_TRUE(copy == io::reader(b1));
    async::scheduler::stop();
}

// The half the class lacks is made by the value and only there: a task's
// copy of a source with read alone runs the read on the blocking pool; a
// thread's read of a source with async_read alone waits for its task
TEST(IoFamiliesValues_Tests, TheHalfTheClassLacksIsMadeByTheValue) {
    io::reader sync_only(make_tracked<MinReader>(MinReader{.text = "read on the pool", .n = 5}));
    EXPECT_TRUE(sync_only.has_read() && !sync_only.has_async_read());
    io::buffer out;
    auto t = async::spawn(io::async_copy(out, sync_only));
    EXPECT_EQ(value_of(t.wait()), 16u);
    EXPECT_EQ(out.text(), "read on the pool");

    io::reader async_only(make_tracked<MinAsyncReader>(MinAsyncReader{.text = "waited for"}));
    EXPECT_TRUE(!async_only.has_read() && async_only.has_async_read());
    EXPECT_EQ(value_of(io::read_all_text(async_only)), "waited for");

    // a read on the pool into a buffer that has its owner (a slice always
    // has one, DESIGN 825)
    io::reader again(make_tracked<MinReader>(MinReader{.text = "into a managed buffer"}));
    vector<byte> held(21);
    auto t2 = async::spawn(again.async_read_full(held.as_slice()));
    EXPECT_EQ(value_of(t2.wait()), 21u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(held.data()), 21), "into a managed buffer");
    async::scheduler::stop();
}
