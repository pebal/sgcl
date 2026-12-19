//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The archives and gzip on files, plain functions with options (DESIGN
// 325): tar, zip and sevenzip's extract and create, gzip::compress_file and
// decompress_file. The oracles are the system's
// tools, both ways: bsdtar for tar (.tar, .tar.gz, .tar.xz, and .tar.bz2
// to read), Info-ZIP's zip and unzip, 7-Zip's 7zz, gzip(1). A tree of
// directories, files of several sizes and modes and a symbolic link is
// packed by us and unpacked by the tool, and packed by the tool and
// unpacked by us, and the trees compared: the names, the kinds, the bytes,
// the modes, the links' targets. Then what no tool shows: a name or a
// link that leaves the directory refused with nothing written, max_size,
// keep = false, the async forms.
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <map>
#include <thread>
#if defined(__APPLE__) || defined(__linux__)
#include <fcntl.h>   // AT_FDCWD
#include <stdio.h>   // renamex_np, renameat2
#endif

using namespace compress_test;

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    struct Node {
        char kind;   // d, f, l
        unsigned mode;
        std::string data;   // a file's bytes, a link's target

        bool operator==(const Node&) const = default;
    };

    // The tree under a directory: name -> what it is
    std::map<std::string, Node> tree_of(const std::string& root) {
        std::map<std::string, Node> out;
        namespace fs = std::filesystem;
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
            auto name = fs::relative(it->path(), root).string();
            auto st = fs::symlink_status(it->path());
            unsigned mode = unsigned(st.permissions()) & 0777;
            if (fs::is_symlink(st)) {
                out[name] = Node{'l', 0, fs::read_symlink(it->path()).string()};
            } else if (fs::is_directory(st)) {
                out[name] = Node{'d', mode, {}};
            } else {
                std::ifstream in(it->path(), std::ios::binary);
                std::stringstream ss;
                ss << in.rdbuf();
                out[name] = Node{'f', mode, ss.str()};
            }
        }
        return out;
    }

    void write_file(const std::string& path, const std::string& data, unsigned mode = 0644) {
        std::ofstream(path, std::ios::binary) << data;
        std::filesystem::permissions(path, std::filesystem::perms(mode));
    }

    // A fresh directory of the test's own, removed at the end
    struct Scratch {
        std::string dir;

        Scratch() {
            dir = (sgcl_test::temp_root() / ("sgcl_compress_files_" + std::to_string(::getpid()) + "_" + std::to_string(next()))).string();
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
        }

        ~Scratch() {
            std::filesystem::remove_all(dir);
        }

        static int next() {
            static std::atomic<int> n{0};
            return n++;
        }

        std::string operator/(const std::string& name) const {
            return dir + "/" + name;
        }
    };

    // The tree the tests pack: nested directories, an empty one, files of
    // 0, a few and a hundred thousand bytes, three modes, a link
    std::string make_source(const Scratch& s) {
        std::string src = s / "src";
        std::filesystem::create_directories(src + "/sub/deep");
        std::filesystem::create_directories(src + "/empty");
        write_file(src + "/a.txt", "hello\n");
        write_file(src + "/zero", "");
        std::string big;
        std::mt19937 rng(7);
        for (int i = 0; i < 100000; ++i) {
            big += char('a' + rng() % 7);
        }
        write_file(src + "/sub/big.txt", big, 0600);
        write_file(src + "/sub/run.sh", "#!/bin/sh\necho hi\n", 0755);
        write_file(src + "/sub/deep/x.bin", std::string("\0\1\2\3", 4));
        std::filesystem::create_symlink("../a.txt", src + "/sub/link");
        return src;
    }

    bool have(const char* tool) {
        return run_status(shell_line("command -v " + std::string(tool)), probe_cap) == 0;
    }

    int run(const std::string& command) {
        return run_status(shell_line("COPYFILE_DISABLE=1 " + command), convert_cap);
    }

    std::string q(const std::string& path) {
        return "'" + path + "'";
    }
}


TEST(CompressFiles_Tests, TarBothWaysWithBsdtar) {
    if (!have("tar")) {
        GTEST_SKIP() << "no tar";
    }
    for (std::string ext : {".tar", ".tar.gz", ".tgz", ".tar.xz"}) {
        Scratch s;
        auto src = make_source(s);
        auto want = tree_of(src);
        // ours, unpacked by bsdtar
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("ours" + ext)))) << ext;
        std::filesystem::create_directories(s / "by_tool");
        ASSERT_EQ(run("tar -xf " + q(s / ("ours" + ext)) + " -C " + q(s / "by_tool")), 0) << ext;
        EXPECT_EQ(tree_of(s / "by_tool"), want) << ext;
        // bsdtar's, unpacked by us
        std::string flag = ext == ".tar" ? "" : ext == ".tar.xz" ? "J" : "z";
        ASSERT_EQ(run("tar -c" + flag + "f " + q(s / ("tool" + ext)) + " -C " + q(src) + " ."), 0) << ext;
        auto r = compress::tar::extract(string(s / ("tool" + ext)), string(s / "by_us"));
        ASSERT_TRUE(r) << ext << ": " << std::string_view(r.error().message());
        EXPECT_EQ(tree_of(s / "by_us"), want) << ext;
    }
    // the level in the options: 1 against 9 on the same tree
    Scratch s;
    auto src = make_source(s);
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "one.tar.gz"), {.level = 1}));
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "nine.tar.gz"), {.level = 9}));
    EXPECT_GT(std::filesystem::file_size(s / "one.tar.gz"), std::filesystem::file_size(s / "nine.tar.gz"));
}

// bzip2, zstd and lz4 around the archive both ways: ours unpacked by the
// tool's -d into bsdtar, the tool's (bsdtar's tar through it) unpacked by
// us; the name says what create writes, the first bytes what extract reads
TEST(CompressFiles_Tests, TarBothWaysWithBzip2ZstdLz4) {
    if (!have("tar")) {
        GTEST_SKIP() << "no tar";
    }
    struct Wrap {
        std::string ext;
        const char* tool;
    };
    for (const Wrap& w : {Wrap{".tar.bz2", "bzip2"}, Wrap{".tbz2", "bzip2"}, Wrap{".tbz", "bzip2"}, Wrap{".tar.zst", "zstd"},
                          Wrap{".tzst", "zstd"}, Wrap{".tar.lz4", "lz4"}}) {
        if (!have(w.tool)) {
            ADD_FAILURE() << "no " << w.tool << " for " << w.ext;   // Homebrew's zstd and lz4, the system's bzip2
            continue;
        }
        Scratch s;
        auto src = make_source(s);
        auto want = tree_of(src);
        std::string tool = w.tool;
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("ours" + w.ext)))) << w.ext;
        std::filesystem::create_directories(s / "by_tool");
        ASSERT_EQ(run(tool + " -dc < " + q(s / ("ours" + w.ext)) + " | tar -xf - -C " + q(s / "by_tool")), 0) << w.ext;
        EXPECT_EQ(tree_of(s / "by_tool"), want) << w.ext;
        ASSERT_EQ(run("tar -cf - -C " + q(src) + " . | " + tool + " -c > " + q(s / ("tool" + w.ext))), 0) << w.ext;
        auto r = compress::tar::extract(string(s / ("tool" + w.ext)), string(s / "by_us"));
        ASSERT_TRUE(r) << w.ext << ": " << std::string_view(r.error().message());
        EXPECT_EQ(tree_of(s / "by_us"), want) << w.ext;
        // read by the first bytes, whatever the name
        std::filesystem::rename(s / ("tool" + w.ext), s / "renamed.tar");
        auto renamed = compress::tar::extract(string(s / "renamed.tar"), string(s / "by_bytes"));
        ASSERT_TRUE(renamed) << w.ext << ": " << std::string_view(renamed.error().message());
        EXPECT_EQ(tree_of(s / "by_bytes"), want) << w.ext;
    }
}

// What each name writes, by the first bytes of the file, and the levels:
// unset, each tool's default; set, the tool's -N (0 the format's 1)
TEST(CompressFiles_Tests, TarNamesAndLevels) {
    Scratch s;
    auto src = make_source(s);
    auto head = [&](const std::string& name) {
        std::ifstream in(s / name, std::ios::binary);
        std::string h(512, '\0');
        in.read(h.data(), 512);
        return h.substr(0, size_t(in.gcount()));
    };
    struct Name {
        std::string ext;
        std::string magic;
    };
    // a plain tar: "ustar" at 257 of its first header (a pax header first,
    // when a time has nanoseconds)
    for (const Name& n : {Name{".tar", "ustar"}, Name{".tar.gz", "\x1f\x8b"}, Name{".tgz", "\x1f\x8b"},
                          Name{".tar.xz", std::string("\xfd" "7zXZ\0", 6)}, Name{".txz", std::string("\xfd" "7zXZ\0", 6)},
                          Name{".tar.bz2", "BZh9"}, Name{".tbz2", "BZh9"}, Name{".tbz", "BZh9"},
                          Name{".tar.zst", "\x28\xb5\x2f\xfd"}, Name{".tzst", "\x28\xb5\x2f\xfd"},
                          Name{".tar.lz4", "\x04\x22\x4d\x18"}, Name{".tar.zstd", "ustar"}, Name{".tlz4", "ustar"}}) {
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("t" + n.ext)))) << n.ext;
        size_t at = n.magic == "ustar" ? 257 : 0;
        EXPECT_EQ(head("t" + n.ext).substr(at, n.magic.size()), n.magic) << n.ext;
        auto back = compress::tar::extract(string(s / ("t" + n.ext)), string(s / ("x" + n.ext)));
        ASSERT_TRUE(back) << n.ext << ": " << std::string_view(back.error().message());
        EXPECT_EQ(tree_of(s / ("x" + n.ext)), tree_of(src)) << n.ext;
    }
    // bzip2's level is its block size, in the header: BZh1 for 1 and for 0
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "one.tar.bz2"), {.level = 1}));
    EXPECT_EQ(head("one.tar.bz2").substr(0, 4), "BZh1");
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "zero.tar.bz2"), {.level = 0}));
    EXPECT_EQ(head("zero.tar.bz2").substr(0, 4), "BZh1");
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "huff.tar.bz2"), {.level = compress::level::huffman_only}));
    EXPECT_EQ(head("huff.tar.bz2").substr(0, 4), "BZh1");
    // zstd and lz4: unset is their tool's own default, byte for byte the
    // same as the level said; 9 another than 1 (not smaller: on the tree's
    // random letters zstd -1 is smaller than -9, libzstd's too)
    for (std::string ext : {".tar.zst", ".tar.lz4"}) {
        int standard = ext == ".tar.zst" ? 3 : 1;
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("default" + ext))));
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("said" + ext)), {.level = standard}));
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("zero" + ext)), {.level = 0}));
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("one" + ext)), {.level = 1}));
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("nine" + ext)), {.level = 9}));
        auto bytes_of_file = [&](const std::string& name) {
            std::ifstream in(s / name, std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            return ss.str();
        };
        // the tar inside holds the files' times, the same in every archive of the tree
        EXPECT_EQ(bytes_of_file("default" + ext), bytes_of_file("said" + ext)) << ext;
        EXPECT_EQ(bytes_of_file("zero" + ext), bytes_of_file("one" + ext)) << ext;
        EXPECT_NE(bytes_of_file("one" + ext), bytes_of_file("nine" + ext)) << ext;
    }
    // gzip and xz: unset is 6, as before
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "d.tar.gz")));
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "six.tar.gz"), {.level = 6}));
    EXPECT_EQ(std::filesystem::file_size(s / "d.tar.gz"), std::filesystem::file_size(s / "six.tar.gz"));
}

// Concatenated frames, members and streams read on as one archive, as
// zstd -d, lz4 -d, gunzip, xz -d and bunzip2 read them; a wrapper cut short
// is an error and writes nothing; a byte changed is found by the wrapper's
// checksum at its end, read past the archive's end blocks
TEST(CompressFiles_Tests, TarWrappersCutShortOrConcatenated) {
    Scratch s;
    auto src = make_source(s);
    for (std::string ext : {".tar.gz", ".tar.xz", ".tar.bz2", ".tar.zst", ".tar.lz4"}) {
        ASSERT_TRUE(compress::tar::create(string(src), string(s / ("t" + ext))));
        std::ifstream in(s / ("t" + ext), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        std::string whole = ss.str();
        // the archive split in two frames: what the writer of each format reads on
        std::string tarred;
        {
            ASSERT_TRUE(compress::tar::create(string(src), string(s / "plain.tar")));
            std::ifstream t(s / "plain.tar", std::ios::binary);
            std::stringstream ts;
            ts << t.rdbuf();
            tarred = ts.str();
        }
        auto wrap = [&](std::string_view part) -> std::string {
            auto data = sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(part.data()), part.size());
            sgcl::vector<std::byte> out;
            if (ext == ".tar.gz") {
                out = compress::gzip::compress(data);
            } else if (ext == ".tar.xz") {
                out = compress::xz::compress(data);
            } else if (ext == ".tar.bz2") {
                out = compress::bzip2::compress(data);
            } else if (ext == ".tar.zst") {
                out = compress::zstd::compress(data);
            } else {
                out = compress::lz4::compress(data);
            }
            return std::string(reinterpret_cast<const char*>(out.data()), out.size());
        };
        std::string two = wrap(std::string_view(tarred).substr(0, 1000)) + wrap(std::string_view(tarred).substr(1000));
        write_file(s / ("two" + ext), two);
        auto r = compress::tar::extract(string(s / ("two" + ext)), string(s / ("two_out" + ext)));
        ASSERT_TRUE(r) << ext << ": " << std::string_view(r.error().message());
        EXPECT_EQ(tree_of(s / ("two_out" + ext)), tree_of(src)) << ext;
        // cut short: an error, and nothing written
        write_file(s / ("cut" + ext), whole.substr(0, whole.size() / 2));
        auto cut = compress::tar::extract(string(s / ("cut" + ext)), string(s / ("cut_out" + ext)));
        EXPECT_FALSE(cut) << ext;
        EXPECT_FALSE(std::filesystem::exists(s / ("cut_out" + ext))) << ext;
        // a byte of the data changed: the check of the format, or tar's, refuses it
        std::string bad = whole;
        bad[bad.size() / 2] = char(bad[bad.size() / 2] ^ 0x40);
        write_file(s / ("bad" + ext), bad);
        auto broken = compress::tar::extract(string(s / ("bad" + ext)), string(s / ("bad_out" + ext)));
        EXPECT_FALSE(broken) << ext;
    }
}

// A name that leaves the directory, or a link whose target does, is
// refused before anything is written
TEST(CompressFiles_Tests, TarInsecurePathsWriteNothing) {
    Scratch s;
    // the writer refuses such names and links (audit compress-enc 10): a
    // stand-in written, the header's field changed after (tar_patch)
    auto tar_with = [&](const std::string& path, const sgcl::vector<compress::tar::entry>& entries, std::string_view from, std::string_view to,
                        size_t field) {
        io::buffer sink;
        compress::tar::writer w(sink);
        for (auto& e : entries) {
            ASSERT_TRUE(w.write_header(e));
            if (e.size) {
                std::string data(e.size, 'x');
                ASSERT_TRUE(w.write(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(data.data()), data.size())));
            }
        }
        ASSERT_TRUE(w.close());
        auto held = sink.data();
        std::string archive(reinterpret_cast<const char*>(held.data()), held.size());
        ASSERT_EQ(compress_test::tar_patch(archive, from, to, field), 1u);
        write_file(path, archive);
    };
    compress::tar::entry ok;
    ok.name = "fine.txt";
    ok.size = 3;
    ok.mode = io::permissions(0644);
    compress::tar::entry up = ok;
    up.name = "xx/evil.txt";
    tar_with(s / "up.tar", sgcl::vector<compress::tar::entry>{ok, up}, "xx/evil.txt", "../evil.txt", 0);
    auto r = compress::tar::extract(string(s / "up.tar"), string(s / "out1"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::insecure_path);
    EXPECT_FALSE(std::filesystem::exists(s / "out1/fine.txt"));
    EXPECT_FALSE(std::filesystem::exists(s / "evil.txt"));

    compress::tar::entry link;
    link.name = "sub/link";
    link.type = compress::tar::kind::symlink;
    link.link_name = "xx/xx/outside";
    tar_with(s / "link.tar", sgcl::vector<compress::tar::entry>{ok, link}, "xx/xx/outside", "../../outside", 157);
    r = compress::tar::extract(string(s / "link.tar"), string(s / "out2"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::insecure_path);
    EXPECT_FALSE(std::filesystem::exists(s / "out2/fine.txt"));
}

TEST(CompressFiles_Tests, TarMaxSize) {
    Scratch s;
    auto src = make_source(s);
    ASSERT_TRUE(compress::tar::create(string(src), string(s / "t.tar.gz")));
    auto r = compress::tar::extract(string(s / "t.tar.gz"), string(s / "a"), {.max_size = 50000});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::too_large);
    EXPECT_FALSE(std::filesystem::exists(s / "a/a.txt"));
    EXPECT_TRUE(compress::tar::extract(string(s / "t.tar.gz"), string(s / "c"), {.max_size = 200000}));
    EXPECT_TRUE(compress::tar::extract(string(s / "t.tar.gz"), string(s / "d"), {.max_size = 0}));   // 0: no bound
}

TEST(CompressFiles_Tests, TarAsyncForms) {
    Scratch s;
    auto src = make_source(s);
    auto want = tree_of(src);
    auto t = [](string src, string dir) -> sgcl::async::task<bool> {
        bool ok = true;
        ok = ok && co_await compress::tar::async_create(src, dir + "/t.tar.xz", {.level = 9});
        ok = ok && co_await compress::tar::async_extract(dir + "/t.tar.xz", dir + "/t");
        co_return ok;
    }(string(src), string(s.dir));
    ASSERT_TRUE(t.wait());
    EXPECT_EQ(tree_of(s / "t"), want);
}

TEST(CompressFiles_Tests, ZipBothWaysWithInfoZip) {
    if (!have("zip") || !have("unzip")) {
        GTEST_SKIP() << "no zip or unzip";
    }
    Scratch s;
    auto src = make_source(s);
    auto want = tree_of(src);
    ASSERT_TRUE(compress::zip::create(string(src), string(s / "ours.zip")));
    ASSERT_EQ(run("unzip -q " + q(s / "ours.zip") + " -d " + q(s / "by_tool")), 0);
    EXPECT_EQ(tree_of(s / "by_tool"), want);
    ASSERT_EQ(run("cd " + q(src) + " && zip -q -r -y " + q(s / "tool.zip") + " ."), 0);
    auto r = compress::zip::extract(string(s / "tool.zip"), string(s / "by_us"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(tree_of(s / "by_us"), want);
    // stored, not deflated: the same tree, a larger file
    ASSERT_TRUE(compress::zip::create(string(src), string(s / "stored.zip"), {.method = compress::zip::method::store}));
    EXPECT_GT(std::filesystem::file_size(s / "stored.zip"), std::filesystem::file_size(s / "ours.zip"));
    ASSERT_EQ(run("unzip -q " + q(s / "stored.zip") + " -d " + q(s / "stored")), 0);
    EXPECT_EQ(tree_of(s / "stored"), want);
}

TEST(CompressFiles_Tests, ZipInsecurePathWritesNothing) {
    Scratch s;
    {
        auto f = io::create(string(s / "up.zip"));
        ASSERT_TRUE(f);
        compress::zip::writer w(*f);
        ASSERT_TRUE(w.add("fine.txt", bytes("abc")));
        ASSERT_TRUE(w.add("xx/evil.txt", bytes("abc")));   // "../evil.txt", which the writer refuses: changed after
        ASSERT_TRUE(w.close());
        ASSERT_TRUE(f->close());
    }
    {
        std::string archive = compress_test::slurp(s / "up.zip");
        ASSERT_EQ(compress_test::zip_rename(archive, "xx/evil.txt", "../evil.txt"), 2u);   // the local header and the central record
        write_file(s / "up.zip", archive);
    }
    auto r = compress::zip::extract(string(s / "up.zip"), string(s / "out"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::insecure_path);
    EXPECT_FALSE(std::filesystem::exists(s / "out/fine.txt"));
}

TEST(CompressFiles_Tests, ZipMaxSizeAndAsync) {
    Scratch s;
    auto src = make_source(s);
    auto want = tree_of(src);
    ASSERT_TRUE(compress::zip::create(string(src), string(s / "t.zip")));
    auto r = compress::zip::extract(string(s / "t.zip"), string(s / "b"), {.max_size = 50000});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::too_large);
    EXPECT_FALSE(std::filesystem::exists(s / "b/a.txt"));
    EXPECT_TRUE(compress::zip::extract(string(s / "t.zip"), string(s / "d"), {.max_size = 0}));   // 0: no bound
    auto t = [](string src, string dir) -> sgcl::async::task<bool> {
        bool ok = true;
        ok = ok && co_await compress::zip::async_create(src, dir + "/z.zip", {.method = compress::zip::method::store});
        ok = ok && co_await compress::zip::async_extract(dir + "/z.zip", dir + "/z");
        co_return ok;
    }(string(src), string(s.dir));
    ASSERT_TRUE(t.wait());
    EXPECT_EQ(tree_of(s / "z"), want);
}

TEST(CompressFiles_Tests, SevenZipBothWaysWith7zz) {
    if (!have("7zz")) {
        GTEST_SKIP() << "no 7zz";
    }
    Scratch s;
    auto src = make_source(s);
    auto want = tree_of(src);
    ASSERT_TRUE(compress::sevenzip::create(string(src), string(s / "ours.7z")));
    ASSERT_EQ(run("7zz x -snl -snld " + q(s / "ours.7z") + " -o" + q(s / "by_tool")), 0);
    EXPECT_EQ(tree_of(s / "by_tool"), want);
    ASSERT_EQ(run("cd " + q(src) + " && 7zz a -snl " + q(s / "tool.7z") + " ."), 0);
    auto r = compress::sevenzip::extract(string(s / "tool.7z"), string(s / "by_us"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(tree_of(s / "by_us"), want);
    ASSERT_TRUE(compress::sevenzip::create(string(src), string(s / "nine.7z"), {.level = 9, .solid = false}));
    ASSERT_EQ(run("7zz t " + q(s / "nine.7z")), 0);
    // a password: the whole tree encrypted, the names too
    ASSERT_TRUE(compress::sevenzip::create(string(src), string(s / "secret.7z"), {.password = "correct horse"}));
    ASSERT_EQ(run("7zz t -pcorrect\\ horse " + q(s / "secret.7z")), 0);
    ASSERT_TRUE(compress::sevenzip::extract(string(s / "secret.7z"), string(s / "opened"), {.password = "correct horse"}));
    EXPECT_EQ(tree_of(s / "opened"), want);
}

TEST(CompressFiles_Tests, SevenZipAsyncForms) {
    Scratch s;
    auto src = make_source(s);
    auto want = tree_of(src);
    auto t = [](string src, string dir) -> sgcl::async::task<bool> {
        bool ok = true;
        ok = ok && co_await compress::sevenzip::async_create(src, dir + "/s.7z", {.level = 1});
        ok = ok && co_await compress::sevenzip::async_extract(dir + "/s.7z", dir + "/s");
        // a password: the key made at the call, the caller's bytes overwritten before the task runs
        std::string pw = "pw";
        auto creating = compress::sevenzip::async_create(src, dir + "/p.7z", {.password = sgcl::crypto::secret_text(pw)});
        std::fill(pw.begin(), pw.end(), 'x');
        ok = ok && co_await std::move(creating);
        ok = ok && co_await compress::sevenzip::async_extract(dir + "/p.7z", dir + "/p", {.password = "pw"});
        co_return ok;
    }(string(src), string(s.dir));
    ASSERT_TRUE(t.wait());
    EXPECT_EQ(tree_of(s / "s"), want);
    EXPECT_EQ(tree_of(s / "p"), want);
}

TEST(CompressFiles_Tests, GzipFilesWithGzip) {
    if (!have("gzip")) {
        GTEST_SKIP() << "no gzip";
    }
    Scratch s;
    std::string text;
    for (int i = 0; i < 5000; ++i) {
        text += "line " + std::to_string(i) + "\n";
    }
    write_file(s / "log.txt", text, 0640);
    ASSERT_TRUE(compress::gzip::compress_file(string(s / "log.txt")));
    EXPECT_TRUE(std::filesystem::exists(s / "log.txt"));   // kept
    EXPECT_EQ(unsigned(std::filesystem::status(s / "log.txt.gz").permissions()) & 0777, 0640u);
    ASSERT_EQ(run("gzip -dc " + q(s / "log.txt.gz") + " > " + q(s / "back.txt")), 0);
    EXPECT_EQ(tree_of(s.dir)["back.txt"].data, text);
    // the name in the header, as gzip -l shows it
    ASSERT_EQ(run("gzip -lN " + q(s / "log.txt.gz") + " | grep -q 'log.txt$'"), 0);
    // gzip's, decompressed by us
    write_file(s / "g.txt", text);
    ASSERT_EQ(run("gzip -k -9 " + q(s / "g.txt")), 0);
    std::filesystem::remove(s / "g.txt");
    ASSERT_TRUE(compress::gzip::decompress_file(string(s / "g.txt.gz")));
    EXPECT_EQ(tree_of(s.dir)["g.txt"].data, text);
    EXPECT_TRUE(std::filesystem::exists(s / "g.txt.gz"));   // kept
    // keep = false: the original removed once the other is whole
    ASSERT_TRUE(compress::gzip::compress_file(string(s / "g.txt"), {.level = 9, .keep = false}));
    EXPECT_FALSE(std::filesystem::exists(s / "g.txt"));
    ASSERT_TRUE(compress::gzip::decompress_file(string(s / "g.txt.gz"), {.keep = false}));
    EXPECT_FALSE(std::filesystem::exists(s / "g.txt.gz"));
    EXPECT_EQ(tree_of(s.dir)["g.txt"].data, text);
    // a name without .gz; a file that is not gzip, and nothing left of it
    auto bad = compress::gzip::decompress_file(string(s / "g.txt"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), compress::errc::invalid_argument);
    write_file(s / "junk.gz", "not gzip at all");
    EXPECT_FALSE(compress::gzip::decompress_file(string(s / "junk.gz")));
    EXPECT_FALSE(std::filesystem::exists(s / "junk"));
}

// A .gz whose data is damaged fails where the damage is, with the words
// the reader gives (as gzip::decompress gives them for the same bytes),
// never at offset 0
TEST(CompressFiles_Tests, GzipFileErrorsSayWhere) {
    Scratch s;
    std::string text;
    for (int i = 0; i < 5000; ++i) {
        text += "line " + std::to_string(i) + "\n";
    }
    auto gz = compress::gzip::compress(bytes(text));
    std::string good(reinterpret_cast<const char*>(gz.data()), gz.size());
    std::string crc = good;
    crc[crc.size() - 8] ^= 1;   // the trailer's CRC-32
    std::string data = good;
    data[data.size() / 2] ^= 0x55;   // the middle of the DEFLATE data
    for (auto& damaged : {crc, data}) {
        write_file(s / "d.txt.gz", damaged);
        auto in_memory = compress::gzip::decompress(bytes(damaged));
        ASSERT_FALSE(in_memory);
        auto r = compress::gzip::decompress_file(string(s / "d.txt.gz"));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), in_memory.error().code());
        EXPECT_GT(r.error().offset(), 0u);
        EXPECT_EQ(r.error().message(), in_memory.error().message());
        EXPECT_FALSE(std::filesystem::exists(s / "d.txt"));
    }
}

namespace {
    // An error that did not come from the data: offset 0, and no place in
    // its message, which is the words alone
    void expect_no_place(const compress::error& e, const std::string& message) {
        EXPECT_EQ(e.offset(), 0u) << message;
        EXPECT_EQ(std::string(e.message().as_string_view()), message);
    }

    // The same for a failure of a file: the io error's words after the code's
    void expect_file_error(const compress::error& e) {
        ASSERT_TRUE(e.io_error());
        expect_no_place(e, "input/output error: " + std::string(e.io_error()->message().as_string_view()));
    }
}

// A file that does not open or cannot be made, a name refused, a usage
// mistake: no place in the data, so the message is the words alone
// ("input/output error: open missing.zip: ...", not "offset 0: ...");
// an error of the data keeps its offset
TEST(CompressFiles_Tests, ErrorsNotFromTheDataHaveNoPlace) {
    Scratch s;
    const string missing(s / "missing");
    const string nowhere(s / "no-such-directory/out");
    auto z = compress::zip::archive::open(missing + ".zip");
    ASSERT_FALSE(z);
    expect_file_error(z.error());
    EXPECT_NE(z.error(), compress::error(z.error().io_error().value(), 0));   // no place is not offset 0
    auto seven = compress::sevenzip::archive::open(missing + ".7z");
    ASSERT_FALSE(seven);
    expect_file_error(seven.error());
    auto zx = compress::zip::extract(missing + ".zip", string(s / "out"));
    ASSERT_FALSE(zx);
    expect_file_error(zx.error());
    auto tx = compress::tar::extract(missing + ".tar", string(s / "out"));
    ASSERT_FALSE(tx);
    expect_file_error(tx.error());
    auto sx = compress::sevenzip::extract(missing + ".7z", string(s / "out"));
    ASSERT_FALSE(sx);
    expect_file_error(sx.error());
    std::filesystem::create_directories(s / "src");
    write_file(s / "src/a.txt", "a\n");
    auto zc = compress::zip::create(string(s / "src"), nowhere + ".zip");
    ASSERT_FALSE(zc);
    expect_file_error(zc.error());
    auto tc = compress::tar::create(string(s / "src"), nowhere + ".tar");
    ASSERT_FALSE(tc);
    expect_file_error(tc.error());
    auto sc = compress::sevenzip::create(string(s / "src"), nowhere + ".7z");
    ASSERT_FALSE(sc);
    expect_file_error(sc.error());
    for (std::string ext : {".tar.bz2", ".tar.zst", ".tar.lz4"}) {
        auto tw = compress::tar::create(string(s / "src"), nowhere + ext);
        ASSERT_FALSE(tw) << ext;
        expect_file_error(tw.error());
    }
    {
        compress::sevenzip::writer w(nowhere + ".7z");
        w.add("a.txt", bytes("a"));
        auto r = w.close();
        ASSERT_FALSE(r);
        expect_file_error(r.error());
    }
    // gzip's file functions
    auto gc = compress::gzip::compress_file(missing);
    ASSERT_FALSE(gc);
    expect_file_error(gc.error());
    auto gd = compress::gzip::decompress_file(missing + ".gz");
    ASSERT_FALSE(gd);
    expect_file_error(gd.error());
    auto gn = compress::gzip::decompress_file(string(s / "src/a.txt"));
    ASSERT_FALSE(gn);
    expect_no_place(gn.error(), "gzip: a name that does not end in .gz: " + (s / "src/a.txt"));
    // what the archive does not hold, what the caller's limit refuses
    write_file(s / "big.txt", std::string(100, 'x'));
    ASSERT_TRUE(compress::zip::create(string(s / "src"), string(s / "a.zip")));
    auto za = compress::zip::archive::open(string(s / "a.zip"));
    ASSERT_TRUE(za);
    auto none = za->read(string("none.txt"));
    ASSERT_FALSE(none);
    expect_no_place(none.error(), "zip: no entry none.txt");
    ASSERT_TRUE(za->close());
    ASSERT_TRUE(compress::sevenzip::create(string(s / "src"), string(s / "a.7z")));
    auto sa = compress::sevenzip::archive::open(string(s / "a.7z"));
    ASSERT_TRUE(sa);
    auto snone = sa->read(string("none.txt"));
    ASSERT_FALSE(snone);
    expect_no_place(snone.error(), "7z: no entry none.txt");
    auto slimit = sa->read(string("a.txt"), compress::limits{1});
    ASSERT_FALSE(slimit);
    expect_no_place(slimit.error(), "7z: entry a.txt: larger than the limit");
    ASSERT_TRUE(sa->close());
    auto tl = compress::tar::create(string(s / "src"), string(s / "a.tar"));
    ASSERT_TRUE(tl);
    auto tm = compress::tar::extract(string(s / "a.tar"), string(s / "out"), {.max_size = 1});
    ASSERT_FALSE(tm);
    expect_no_place(tm.error(), "tar: the files are larger than max_size");
    // an error of the data keeps its place
    auto bad = compress::zip::archive::from(bytes("not a zip at all"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(std::string(bad.error().message().as_string_view()).rfind("offset ", 0), 0u) << bad.error().message();
}

// A writer's mistake, or a failure of what it writes into, is not a place
// in any data: the words alone
TEST(CompressFiles_Tests, WriterMistakesHaveNoPlace) {
    {
        sgcl::io::buffer b;
        compress::zip::writer w(b);
        ASSERT_TRUE(w.add("a.txt", bytes("abc")));
        auto r = w.set_comment(string(std::string(70000, 'c')));
        ASSERT_FALSE(r);
        expect_no_place(r.error(), "zip: comment longer than 65535 bytes");
        expect_no_place(*w.last_error(), "zip: comment longer than 65535 bytes");
    }
    {
        sgcl::io::buffer b;
        compress::zip::writer w(b);
        ASSERT_TRUE(w.close());
        auto r = w.create(string("late.txt"));
        ASSERT_FALSE(r);
        expect_file_error(r.error());   // io::errc::closed, as 7z and tar answer (DESIGN 1023)
        ASSERT_TRUE(r.error().io_error());
        EXPECT_TRUE(r.error().io_error()->is_closed());
    }
    {
        sgcl::io::buffer b;
        compress::tar::writer w(b);
        compress::tar::entry e;
        e.name = "a.txt";
        e.size = 3;
        ASSERT_TRUE(w.write_header(e));
        ASSERT_TRUE(w.write(bytes("abc")));
        compress::tar::entry nameless;
        auto r = w.write_header(nameless);
        ASSERT_FALSE(r);
        expect_no_place(r.error(), "tar: an entry with no name");
    }
    {
        sgcl::io::buffer b;
        compress::sevenzip::writer w(b);
        w.add("a.txt", bytes("abc"));
        w.add("", bytes("x"));
        auto r = w.close();
        ASSERT_FALSE(r);
        expect_no_place(r.error(), "7z: an entry name that is empty, has a NUL or is not UTF-8");
    }
}

// The file at `path` made a directory in one step: a directory made beside
// it and the two exchanged, atomically where the system can (macOS's
// renamex_np, Linux's renameat2), so that a reader opens the file or the
// directory and never a name with nothing behind it. A remove and a create
// in two steps left that window: on a loaded machine the 7z create opened
// b.txt between them and failed with ENOENT, not EISDIR
static bool make_directory_in_place(const std::string& path) {
    namespace fs = std::filesystem;
    std::error_code ec;
#if defined(__APPLE__) || defined(__linux__)
    const std::string dir = path + ".dir";
    if (!fs::create_directory(dir, ec)) {
        return false;
    }
#if defined(__APPLE__)
    return renamex_np(dir.c_str(), path.c_str(), RENAME_SWAP) == 0;
#else
    return renameat2(AT_FDCWD, dir.c_str(), AT_FDCWD, path.c_str(), RENAME_EXCHANGE) == 0;
#endif
#else
    return fs::remove(path, ec) && fs::create_directory(path, ec);
#endif
}

// A source file whose read fails stops the create with the read's error,
// without a place, and the archive is removed: zip, tar and 7z alike. The
// failure: b.txt, a file when the tree is listed, is made a directory
// once the archive exists (the listing is over by then), while the
// encoder is still at a.bin, random bytes that keep it ~150 ms (eight
// megabytes for deflate, one for xz and LZMA2); b.txt then opens and
// its read fails (EISDIR). 7z's create ignored that read and wrote the
// archive without b.txt's bytes, with no error. Nothing tells the test
// when the encoder reaches b.txt, so on a loaded machine the swap may come
// after b.txt was read: a round whose create succeeded is read back, and
// b.txt whole in it says the swap came late (another round), b.txt
// missing or short is 7z's old fault
TEST(CompressFiles_Tests, CreateStopsAtAFailedRead) {
    namespace fs = std::filesystem;
    Scratch s;
    std::string noise(size_t(8) << 20, '\0');
    std::mt19937 rng(11);
    for (auto& c : noise) {
        c = char(rng());
    }
    auto attempt = [&](const std::string& name, size_t size, auto create, auto extract) {
        SCOPED_TRACE(name);
        constexpr int Rounds = 20;
        for (int round = 0; round < Rounds; ++round) {
            const std::string tag = name + "-" + std::to_string(round);
            const std::string src = s / ("src-" + tag);
            const std::string archive = s / (tag + "-" + name);
            fs::create_directories(src);
            write_file(src + "/a.bin", noise.substr(0, size));
            write_file(src + "/b.txt", "b\n");
            std::atomic<bool> done{false};
            std::atomic<bool> swapped{false};
            std::thread swap([&] {
                while (!done.load() && !fs::exists(archive)) {
                }
                if (!done.load() && make_directory_in_place(src + "/b.txt")) {
                    swapped = true;
                }
            });
            auto r = create(string(src), string(archive));
            done = true;
            swap.join();
            if (r) {
                // the swap came after the create had read b.txt (or never
                // came): b.txt must then be in the archive whole
                const std::string out = s / ("out-" + tag);
                ASSERT_TRUE(extract(string(archive), string(out)));
                std::ifstream in(out + "/b.txt", std::ios::binary);
                const std::string b((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                ASSERT_EQ(b, "b\n") << "the create succeeded without b.txt's bytes";
                continue;
            }
            ASSERT_TRUE(swapped.load());
            expect_file_error(r.error());
            EXPECT_EQ(r.error().io_error()->code(), std::errc::is_a_directory) << std::string_view(r.error().message());
            EXPECT_FALSE(fs::exists(archive));
            return;
        }
        FAIL() << "the swap never came while the encoder was at a.bin, in " << Rounds << " rounds";
    };
    attempt("a.zip", size_t(8) << 20,
            [](const string& d, const string& a) { return compress::zip::create(d, a); },
            [](const string& a, const string& d) { return compress::zip::extract(a, d); });
    attempt("a.tar.xz", size_t(1) << 20,
            [](const string& d, const string& a) { return compress::tar::create(d, a); },
            [](const string& a, const string& d) { return compress::tar::extract(a, d); });
    attempt("a.7z", size_t(1) << 20,
            [](const string& d, const string& a) { return compress::sevenzip::create(d, a); },
            [](const string& a, const string& d) { return compress::sevenzip::extract(a, d); });
}

// A name past ISO 8859-1 is written as the bytes of the file's name, as
// gzip(1) writes it: the same header as gzip's own, gunzip -N restoring
// the name from it; read back, the header's name is the file's, and
// decompress_file makes the file of that name again
TEST(CompressFiles_Tests, GzipFileNamePastLatin1AsGzip) {
    Scratch s;
    const std::string euro = "\xE2\x82\xAC.txt";   // €.txt
    write_file(s / euro, "euro\n");
    auto done = compress::gzip::compress_file(string(s / euro), {.keep = false});
    ASSERT_TRUE(done) << std::string(done.error().message().as_string_view());
    EXPECT_FALSE(std::filesystem::exists(s / euro));
    std::string gz = tree_of(s.dir)[euro + ".gz"].data;
    ASSERT_GT(gz.size(), 10u);
    EXPECT_EQ(gz[3] & 8, 8);   // FNAME
    EXPECT_EQ(gz.substr(10, euro.size() + 1), euro + std::string(1, '\0'));
    {
        io::reader file = *io::open(string(s / (euro + ".gz")));
        compress::gzip::reader r(file);
        auto h = r.header();
        ASSERT_TRUE(h);
        EXPECT_EQ(std::string(h->name.as_string_view()), euro);
        (void)r.close();
    }
    ASSERT_TRUE(compress::gzip::decompress_file(string(s / (euro + ".gz")), {.keep = false}));
    EXPECT_EQ(tree_of(s.dir)[euro].data, "euro\n");
    if (!have("gzip")) {
        GTEST_SKIP() << "no gzip";
    }
    // gzip's header for the same file names it with the same bytes
    ASSERT_EQ(run("gzip -k " + q(s / euro)), 0);
    std::string theirs = tree_of(s.dir)[euro + ".gz"].data;
    ASSERT_GT(theirs.size(), 10u);
    EXPECT_EQ(theirs.substr(10, euro.size() + 1), euro + std::string(1, '\0'));
    // and gunzip -N takes the name from ours
    std::filesystem::remove(s / (euro + ".gz"));
    ASSERT_TRUE(compress::gzip::compress_file(string(s / euro), {.keep = false}));
    std::filesystem::rename(s / (euro + ".gz"), s / "renamed.gz");
    ASSERT_EQ(run("cd " + q(s.dir) + " && gzip -dN renamed.gz"), 0);
    EXPECT_EQ(tree_of(s.dir)[euro].data, "euro\n");
}

TEST(CompressFiles_Tests, GzipAsyncForms) {
    Scratch s;
    write_file(s / "a.txt", "hello\n");
    auto t = [](string dir) -> sgcl::async::task<bool> {
        bool ok = bool(co_await compress::gzip::async_compress_file(dir + "/a.txt", {.level = 1, .keep = false}));
        ok = ok && co_await compress::gzip::async_decompress_file(dir + "/a.txt.gz");
        co_return ok;
    }(string(s.dir));
    ASSERT_TRUE(t.wait());
    EXPECT_EQ(tree_of(s.dir)["a.txt"].data, "hello\n");
    EXPECT_TRUE(std::filesystem::exists(s / "a.txt.gz"));
}
