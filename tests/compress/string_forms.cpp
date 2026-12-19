//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of compress after the string_view migration (DESIGN 962,
// 967): a function that only reads a text takes string_view — the
// compressors' text form (the provider's), snappy's compress_block, an
// archive's find, reader and read by name, the writers' add_file by path,
// 7-Zip's entry names, gzip's file forms, extract and create — and one that
// keeps it takes const string& (an archive opened from a path keeps the
// file, a zip writer's entry its name). What each form takes and what it
// refuses, at compile time and both ways (RULES 7 "Compile-time
// properties"), and that a view is read to its length: a piece of a longer
// text is the piece, at run time.
#include <tests/compress/common.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

using namespace compress_test;

namespace {
    namespace io = sgcl::io;
    namespace zip = compress::zip;
    namespace tar = compress::tar;
    namespace sevenzip = compress::sevenzip;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::span;
    using sgcl::string;
    using sgcl::string_slice;
    using sgcl::vector;

    // A text built on each call (a document node's shape): no view of its
    // own, so a read-only parameter refuses it and the call writes
    // .as_string(); a keeping one takes it through string's constructor
    struct Built : sgcl::mixin::text<Built> {
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const {
            return string("built");
        }
    };

    // A text of the program's with a view of its own: it converts to a
    // string_view (mixin::text's operator view_type)
    struct Viewed : sgcl::mixin::text<Viewed> {
        using families = sgcl::families<sgcl::family::text>;
        std::string_view as_string_view() const noexcept {
            return "viewed";
        }
    };

    // --- the compressors' text form: compress(string_view) beside the
    // class's compress(span<const byte>). Every text converts to the view
    // and none to the span; bytes convert to the span and never to the
    // view, so the two forms never tie and no template is needed (the
    // TextArgument forms of mixin::compressor and snappy are gone)
    template<class T>
    constexpr bool text_only = std::is_convertible_v<const T&, std::string_view> && !std::is_convertible_v<const T&, span<const byte>>;
    template<class T>
    constexpr bool bytes_only = std::is_convertible_v<const T&, span<const byte>> && !std::is_convertible_v<const T&, std::string_view>;

    static_assert(text_only<string> && text_only<string_slice> && text_only<const char*> && text_only<char[4]> && text_only<std::string>
                  && text_only<std::string_view> && text_only<Viewed>);
    static_assert(bytes_only<vector<byte>> && bytes_only<slice<const byte>> && bytes_only<span<const byte>> && bytes_only<std::vector<byte>>);

    template<class C, class T>
    concept Compresses = requires(const T& t) { { C::compress(t) } -> std::same_as<vector<byte>>; };
    template<class C, class T>
    concept CompressesWithOptions = requires(const T& t, const typename C::options& o) { { C::compress(t, o) } -> std::same_as<vector<byte>>; };

    template<class C>
    constexpr bool takes_every_text = Compresses<C, string> && Compresses<C, string_slice> && Compresses<C, const char*> && Compresses<C, char[4]>
                                   && Compresses<C, std::string> && Compresses<C, std::string_view> && Compresses<C, Viewed>;
    template<class C>
    constexpr bool takes_every_bytes = Compresses<C, vector<byte>> && Compresses<C, slice<const byte>> && Compresses<C, span<const byte>>;
    template<class C>
    constexpr bool refuses_the_rest = !Compresses<C, Built> && !Compresses<C, int> && !Compresses<C, double> && !Compresses<C, vector<int>>;

    template<class C>
    constexpr bool text_forms = takes_every_text<C> && takes_every_bytes<C> && refuses_the_rest<C> && Compresses<C, string>;

    static_assert(text_forms<compress::flate> && text_forms<compress::zlib> && text_forms<compress::gzip> && text_forms<compress::bzip2>
                  && text_forms<compress::lzma> && text_forms<compress::xz> && text_forms<compress::lz4> && text_forms<compress::snappy>
                  && text_forms<compress::zstd> && text_forms<compress::brotli>);
    static_assert(CompressesWithOptions<compress::zlib, string> && CompressesWithOptions<compress::zlib, const char*>
                  && CompressesWithOptions<compress::zlib, std::string> && CompressesWithOptions<compress::zlib, vector<byte>>
                  && !CompressesWithOptions<compress::zlib, Built> && !CompressesWithOptions<compress::zlib, int>);
    // a text built per call is compressed through its as_string(), spelled at the call (DESIGN 962)
    static_assert(Compresses<compress::zlib, decltype(std::declval<const Built&>().as_string())>);

    template<class T>
    concept BlockTakes = requires(const T& t) { { compress::snappy::compress_block(t) } -> std::same_as<vector<byte>>; };
    static_assert(BlockTakes<string> && BlockTakes<string_slice> && BlockTakes<const char*> && BlockTakes<char[4]> && BlockTakes<std::string>
                  && BlockTakes<std::string_view> && BlockTakes<vector<byte>> && BlockTakes<span<const byte>>);
    static_assert(!BlockTakes<Built> && !BlockTakes<int>);

    // --- the archives: an entry's name read (string_view); the path an
    // archive is opened from kept (const string&: the archive holds the
    // file, the file its name)
    template<class A, class T>
    concept LooksUp = requires(const A& a, const T& t) { a.find(t); a.reader(t); a.read(t); a.read(t, compress::limits{}); };
    template<class A, class T>
    concept Opens = requires(const T& t) { A::open(t); };

    template<class A>
    constexpr bool archive_forms = LooksUp<A, string> && LooksUp<A, string_slice> && LooksUp<A, const char*> && LooksUp<A, std::string>
                                && LooksUp<A, std::string_view> && !LooksUp<A, Built> && !LooksUp<A, int>
                                && Opens<A, string> && Opens<A, string_slice> && Opens<A, const char*> && Opens<A, std::string> && Opens<A, Built>
                                && !Opens<A, int> && !Opens<A, std::nullptr_t>;
    static_assert(archive_forms<zip::archive> && archive_forms<sevenzip::archive>);
    static_assert(sgcl::req::declares<zip::archive, compress::family::archive> && sgcl::req::declares<sevenzip::archive, compress::family::archive>);

    // --- the writers: add_file's path read (the file is closed before the
    // call returns: string_view); a zip or tar entry's name kept (zip's
    // entry writer keeps the entry, tar's entry is a string field: const
    // string&); 7-Zip's names read (copied into its records: string_view)
    template<class W, class T>
    concept AddsFile = requires(W& w, const T& t) { w.add_file(t); w.add_file(t, string("n")); };
    template<class W, class T>
    concept NamesFile = requires(W& w, const T& t) { w.add_file(std::string_view("p"), t); };
    template<class T>
    concept SevenZipNames = requires(sevenzip::writer& w, const T& t) {
        w.create(t);
        w.create(t, sevenzip::entry_info{});
        w.add(t, span<const byte>());
        w.add(t, span<const byte>(), sevenzip::entry_info{});
        w.add_directory(t);
        w.add_directory(t, sevenzip::entry_info{});
        w.add_file(t, t);
    };
    template<class T>
    concept ZipNames = requires(const zip::writer& w, const T& t) { w.create(t); w.add(t, span<const byte>()); };

    template<class W>
    constexpr bool add_file_forms = AddsFile<W, string> && AddsFile<W, string_slice> && AddsFile<W, const char*> && AddsFile<W, std::string>
                                 && AddsFile<W, std::string_view> && !AddsFile<W, Built> && !AddsFile<W, int>;
    static_assert(add_file_forms<zip::writer> && add_file_forms<tar::writer> && add_file_forms<sevenzip::writer>);
    static_assert(NamesFile<zip::writer, string> && NamesFile<zip::writer, const char*> && NamesFile<zip::writer, Built> && !NamesFile<zip::writer, int>);
    static_assert(NamesFile<tar::writer, string> && NamesFile<tar::writer, const char*> && NamesFile<tar::writer, Built> && !NamesFile<tar::writer, int>);
    static_assert(NamesFile<sevenzip::writer, string> && NamesFile<sevenzip::writer, std::string_view> && !NamesFile<sevenzip::writer, Built>);
    static_assert(SevenZipNames<string> && SevenZipNames<string_slice> && SevenZipNames<const char*> && SevenZipNames<std::string>
                  && SevenZipNames<std::string_view> && !SevenZipNames<Built> && !SevenZipNames<int>);
    static_assert(ZipNames<string> && ZipNames<string_slice> && ZipNames<const char*> && ZipNames<std::string> && ZipNames<Built> && !ZipNames<int>);
    static_assert(sgcl::req::declares<zip::writer, compress::family::archive_writer> && sgcl::req::declares<tar::writer, compress::family::archive_writer>
                  && sgcl::req::declares<sevenzip::writer, compress::family::archive_writer>);

    // --- the one-line forms over files: every path read
    template<class T>
    concept GzipFiles = requires(const T& t) {
        compress::gzip::compress_file(t);
        compress::gzip::compress_file(t, compress::gzip::file_options{});
        compress::gzip::decompress_file(t);
        compress::gzip::decompress_file(t, compress::gzip::file_options{});
    };
    template<class T>
    concept Trees = requires(const T& t) {
        zip::extract(t, t);
        zip::create(t, t);
        tar::extract(t, t);
        tar::create(t, t);
        sevenzip::extract(t, t);
        sevenzip::create(t, t);
    };
    static_assert(GzipFiles<string> && GzipFiles<string_slice> && GzipFiles<const char*> && GzipFiles<std::string> && GzipFiles<std::string_view>
                  && !GzipFiles<Built> && !GzipFiles<int>);
    static_assert(Trees<string> && Trees<string_slice> && Trees<const char*> && Trees<std::string> && Trees<std::string_view>
                  && !Trees<Built> && !Trees<int>);

    // A text and a longer text it is the beginning of: a view, a piece of a
    // string, a std::string's view read to their lengths, never to a NUL
    struct Piece {
        string whole;
        size_t n;
        string_slice slice() const {
            return whole.as_slice().subslice(0, n);
        }
        std::string_view view() const {
            return whole.as_string_view().substr(0, n);
        }
    };

    Piece piece_of(const std::string& text, std::string_view tail) {
        return Piece{string(text + std::string(tail)), text.size()};
    }

    void put(const std::filesystem::path& p, std::string_view data) {
        std::ofstream(p, std::ios::binary) << data;
    }
}

// The text form of every compressor and snappy's block form give what the
// bytes of the same text give, from each kind of text; a view and a piece
// of a longer text are compressed to their length
TEST(CompressStringForms_Tests, TextFormsCompressTheTextsBytes) {
    const std::string t = "the text form of compress, the text form of compress";
    const Piece p = piece_of(t, "AND MORE");
    const string kept(t);
    const auto want = compress::zlib::compress(bytes(t));
    EXPECT_EQ(text(compress::zlib::compress("the text form of compress, the text form of compress")), text(want));
    EXPECT_EQ(text(compress::zlib::compress(kept)), text(want));
    EXPECT_EQ(text(compress::zlib::compress(kept.as_slice())), text(want));
    EXPECT_EQ(text(compress::zlib::compress(t)), text(want));
    EXPECT_EQ(text(compress::zlib::compress(std::string_view(t))), text(want));
    EXPECT_EQ(text(compress::zlib::compress(p.slice())), text(want));
    EXPECT_EQ(text(compress::zlib::compress(p.view())), text(want));
    EXPECT_EQ(text(compress::zlib::compress(Viewed())), text(compress::zlib::compress(bytes("viewed"))));
    EXPECT_EQ(text(compress::zlib::compress(Built().as_string())), text(compress::zlib::compress(bytes("built"))));
    EXPECT_EQ(text(compress::zlib::compress(p.view(), {.level = 1})), text(compress::zlib::compress(bytes(t), {.level = 1})));
    EXPECT_EQ(text(compress::snappy::compress_block(p.view())), text(compress::snappy::compress_block(bytes(t))));
    EXPECT_EQ(text(compress::snappy::compress_block(kept)), text(compress::snappy::compress_block(bytes(t))));
    // the empty text, and a view of nothing
    EXPECT_EQ(text(compress::zlib::compress("")), text(compress::zlib::compress(bytes(""))));
    EXPECT_EQ(text(compress::snappy::compress_block(std::string_view())), text(compress::snappy::compress_block(bytes(""))));
    auto back = compress::zlib::decompress(compress::zlib::compress(p.view()));
    ASSERT_TRUE(back);
    EXPECT_EQ(text(*back), t);
}

// An archive's entries looked up by every kind of name: the same entry; a
// piece of a longer name is the piece; a name not there, and the empty
// name, nothing (an error for reader and read)
TEST(CompressStringForms_Tests, ArchivesFindByAView) {
    io::buffer zout;
    {
        zip::writer w(zout);
        ASSERT_TRUE(w.add("dir/a.txt", bytes("alpha")));
        ASSERT_TRUE(w.add("dir/a.txt.bak", bytes("beta")));
        ASSERT_TRUE(w.close());
    }
    io::buffer sout;
    {
        sevenzip::writer w(sout);
        w.add("dir/a.txt", bytes("alpha"));
        w.add(std::string_view("dir/a.txt.bak"), bytes("beta"));
        ASSERT_TRUE(w.close());
    }
    auto z = zip::archive::from(zout.data());
    ASSERT_TRUE(z);
    auto s = sevenzip::archive::from(sout.data());
    ASSERT_TRUE(s);
    const Piece p = piece_of("dir/a.txt", ".bak");
    const string kept("dir/a.txt");
    const std::string std_name("dir/a.txt");
    auto check = [&](const auto& a) {
        for (auto data : {a.read("dir/a.txt"), a.read(kept), a.read(kept.as_slice()), a.read(std_name), a.read(p.view()), a.read(p.slice()),
                          a.read(p.view(), compress::limits{})}) {
            ASSERT_TRUE(data);
            EXPECT_EQ(text(*data), "alpha");
        }
        auto whole = a.read(p.whole);
        ASSERT_TRUE(whole);
        EXPECT_EQ(text(*whole), "beta");
        auto e = a.find(p.view());
        ASSERT_TRUE(e);
        EXPECT_EQ(std::string(e->name.as_string_view()), "dir/a.txt");
        auto r = a.reader(p.slice());
        ASSERT_TRUE(r);
        auto all = r->read_all();
        ASSERT_TRUE(all);
        EXPECT_EQ(text(*all), "alpha");
        EXPECT_FALSE(a.find(""));
        EXPECT_FALSE(a.find(std::string_view("dir/a.tx")));
        auto missing = a.read(std::string_view("missing"));
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code(), compress::errc::invalid_argument);
        EXPECT_NE(std::string(missing.error().message().as_string_view()).find("missing"), std::string::npos);
        auto none = a.reader(std::string_view());
        ASSERT_FALSE(none);
        EXPECT_EQ(none.error().code(), compress::errc::invalid_argument);
    };
    check(*z);
    check(*s);
}

// add_file of the three writers by every kind of path: the file's bytes
// under its own name; a piece of a longer path opens the piece (the view's
// length, not a NUL); a path not there is the call's error and the archive
// goes on; the empty path is refused
TEST(CompressStringForms_Tests, WritersAddFilesByAView) {
    scratch_dir dir("sgcl-forms");
    const std::string path = (dir.path() / "f.txt").string();
    put(path, "the file");
    put(path + "X", "another file");   // what a read past the piece's end would open
    const Piece p = piece_of(path, "X");
    const string kept(path);
    auto add_every = [&](auto& w) {
        ASSERT_TRUE(w.add_file(path.c_str()));
        ASSERT_TRUE(w.add_file(kept));
        ASSERT_TRUE(w.add_file(path));
        ASSERT_TRUE(w.add_file(p.view()));
        ASSERT_TRUE(w.add_file(p.slice(), "named.txt"));
        auto missing = w.add_file(std::string_view(path).substr(0, path.size() - 1));
        ASSERT_FALSE(missing);
        EXPECT_EQ(missing.error().code(), compress::errc::io);
        EXPECT_FALSE(w.add_file(std::string_view()));
        EXPECT_FALSE(w.last_error());   // none of them is the archive's
    };
    const std::vector<std::string> want_names{"f.txt", "f.txt", "f.txt", "f.txt", "named.txt"};
    {
        io::buffer out;
        zip::writer w(out);
        add_every(w);
        ASSERT_TRUE(w.close());
        auto a = zip::archive::from(out.data());
        ASSERT_TRUE(a);
        std::vector<std::string> names;
        for (const auto& e : a->entries()) {
            names.emplace_back(e.name.as_string_view());
            auto data = a->read(e);
            ASSERT_TRUE(data);
            EXPECT_EQ(text(*data), "the file");
        }
        EXPECT_EQ(names, want_names);
    }
    {
        io::buffer out;
        sevenzip::writer w(out);
        add_every(w);
        ASSERT_TRUE(w.close());
        auto a = sevenzip::archive::from(out.data());
        ASSERT_TRUE(a);
        std::vector<std::string> names;
        for (const auto& e : a->entries()) {
            names.emplace_back(e.name.as_string_view());
            auto data = a->read(e);
            ASSERT_TRUE(data);
            EXPECT_EQ(text(*data), "the file");
        }
        EXPECT_EQ(names, want_names);
    }
    {
        io::buffer out;
        tar::writer w(out);
        add_every(w);
        ASSERT_TRUE(w.close());
        tar::reader r{io::reader(out)};
        std::vector<std::string> names;
        while (auto e = r.next()) {
            if (!*e) {
                break;
            }
            names.emplace_back((*e)->name.as_string_view());
        }
        EXPECT_EQ(names, want_names);
    }
}

// 7-Zip's entry names by every kind of text, a piece of a longer one the
// piece; a name it refuses (empty, one that leaves the directory) the
// archive's first error, as before
TEST(CompressStringForms_Tests, SevenZipNamesAreViews) {
    const Piece p = piece_of("b.txt", "/../../x");
    const string kept("c.txt");
    io::buffer out;
    sevenzip::writer w(out);
    w.add("a.txt", bytes("1"));
    w.add(p.view(), bytes("2"));
    {
        auto e = w.create(kept);
        ASSERT_TRUE(e);
        ASSERT_TRUE(e->write(bytes("3")));
    }
    w.add_directory(std::string_view("d/"));
    w.add(p.slice(), bytes("4"), sevenzip::entry_info{});
    EXPECT_FALSE(w.last_error());
    ASSERT_TRUE(w.close());
    auto a = sevenzip::archive::from(out.data());
    ASSERT_TRUE(a);
    std::vector<std::string> names;
    for (const auto& e : a->entries()) {
        names.emplace_back(e.name.as_string_view());
    }
    EXPECT_EQ(names, (std::vector<std::string>{"a.txt", "b.txt", "c.txt", "d", "b.txt"}));
    io::buffer bad_out;
    sevenzip::writer bad(bad_out);
    bad.add(std::string_view(p.whole.as_string_view()).substr(0, p.whole.size() - 1), bytes("x"));   // "b.txt/../../" leaves the directory
    ASSERT_TRUE(bad.last_error());
    EXPECT_EQ(bad.last_error()->code(), compress::errc::invalid_argument);
    io::buffer empty_out;
    sevenzip::writer empty(empty_out);
    empty.add(std::string_view(), bytes("x"));
    ASSERT_TRUE(empty.last_error());
    EXPECT_EQ(empty.last_error()->code(), compress::errc::invalid_argument);
}

// gzip's file forms, create and extract by views: pieces of longer paths
// name the files and directories they are the pieces of
TEST(CompressStringForms_Tests, FileFormsTakeViews) {
    scratch_dir dir("sgcl-forms-files");
    const std::filesystem::path root = dir.path();
    put(root / "plain.txt", "plain text, plain text, plain text");
    {
        const Piece p = piece_of((root / "plain.txt").string(), "-nothing");
        ASSERT_TRUE(compress::gzip::compress_file(p.view()));
        EXPECT_TRUE(std::filesystem::exists(root / "plain.txt.gz"));
        std::filesystem::remove(root / "plain.txt");
        const Piece gz = piece_of((root / "plain.txt.gz").string(), ".gz");
        ASSERT_TRUE(compress::gzip::decompress_file(gz.slice()));
        EXPECT_EQ(slurp(root / "plain.txt"), "plain text, plain text, plain text");
        auto bad = compress::gzip::decompress_file(std::string_view(gz.whole.as_string_view()).substr(0, gz.n - 1));   // "….g": no .gz
        ASSERT_FALSE(bad);
        EXPECT_EQ(bad.error().code(), compress::errc::invalid_argument);
        EXPECT_FALSE(compress::gzip::compress_file(std::string_view()));
    }
    std::filesystem::create_directories(root / "tree" / "sub");
    put(root / "tree" / "sub" / "one.txt", "one");
    put(root / "tree" / "two.txt", "two");
    const Piece tree = piece_of((root / "tree").string(), "/sub");
    for (const char* ext : {".zip", ".tar", ".7z"}) {
        SCOPED_TRACE(ext);
        const Piece archive = piece_of((root / (std::string("out") + ext)).string(), ".tmp");
        const Piece out = piece_of((root / (std::string("x") + ext)).string(), "-not");
        std::string e(ext);
        auto made = e == ".zip" ? zip::create(tree.view(), archive.slice()) : e == ".tar" ? tar::create(tree.slice(), archive.view())
                                                                             : sevenzip::create(tree.view(), archive.view());
        ASSERT_TRUE(made);
        EXPECT_TRUE(std::filesystem::exists(std::string(archive.view())));
        EXPECT_FALSE(std::filesystem::exists(std::string(archive.whole.as_string_view())));
        auto unpacked = e == ".zip" ? zip::extract(archive.view(), out.view()) : e == ".tar" ? tar::extract(archive.slice(), out.slice())
                                                                                : sevenzip::extract(archive.view(), out.slice());
        ASSERT_TRUE(unpacked);
        EXPECT_EQ(slurp(std::filesystem::path(std::string(out.view())) / "sub" / "one.txt"), "one");
        EXPECT_EQ(slurp(std::filesystem::path(std::string(out.view())) / "two.txt"), "two");
        EXPECT_FALSE(std::filesystem::exists(std::string(out.whole.as_string_view())));
    }
    EXPECT_FALSE(zip::create(std::string_view(), (root / "never.zip").string()));
    EXPECT_FALSE(tar::extract(std::string_view(), (root / "never").string()));
}
