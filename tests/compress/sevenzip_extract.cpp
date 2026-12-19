//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// sevenzip::extract and archive::open with a password in the options, and
// their tasks. An archive written here
// (with and without a password, directories, modes, times, a link) extracted
// and compared file by file; a wrong password and none; names and link
// targets that would leave the directory refused with nothing written; the
// password read when the call is made and not after; the options' password
// a crypto::secret_text (DESIGN 766): a literal sets it, other text is
// spelled, the options copy it with themselves. The archive extract opens
// from a path closed when the call ends, by the call and by its task, on
// success and on failure (DESIGN 967).
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <sgcl/crypto/secret.h>

#include <sys/stat.h>
#if defined(__APPLE__) || defined(__linux__)
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>
#endif

#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace compress_test;
namespace sevenzip = sgcl::compress::sevenzip;
namespace fs = std::filesystem;

namespace {
    fs::path scratch(const std::string& name) {
        auto d = sgcl_test::temp_root() / "sgcl_sevenzip_extract" / name;
        fs::remove_all(d);
        fs::create_directories(d.parent_path());
        return d;
    }

    std::string contents_of(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    sevenzip::options with_password(const char* p) {
        sevenzip::options o;
        o.password = sgcl::crypto::secret_text(std::string_view(p));
        return o;
    }

    // `{.password = x}` compiles for an x of type P
    template<class O, class P>
    concept password_from = requires { O{.password = std::declval<P>()}; };

    // The password forms of an options struct, zip's and 7z's alike
    template<class O>
    void password_forms() {
        static_assert(password_from<O, const char (&)[14]>);   // a literal
        static_assert(password_from<O, sgcl::crypto::secret_text&&>);   // a secret moved in, clone() included
        static_assert(!password_from<O, const sgcl::crypto::secret_text&>);   // a secret is copied by name only
        static_assert(!password_from<O, const sgcl::string&>);   // text is spelled: crypto::secret_text(s)
        static_assert(!password_from<O, std::string_view>);
        static_assert(!password_from<O, const std::string&>);
        static_assert(!password_from<O, sgcl::slice<const std::byte>>);   // the old form
        static_assert(!password_from<O, sgcl::crypto::secret_bytes&&>);   // bytes are spelled: crypto::secret_text(std::move(b))
        static_assert(std::is_copy_constructible_v<O> && std::is_copy_assignable_v<O>);
        O a{.password = "correct horse"};
        O b = a;   // the options copied: the secret with them, in storage of its own
        ASSERT_TRUE(a.password && b.password);
        EXPECT_TRUE(*a.password == *b.password);
        EXPECT_NE(a.password->as_string_view().data(), b.password->as_string_view().data());
        EXPECT_TRUE(b.password->equals("correct horse"));
        O c;
        c = a;
        EXPECT_TRUE(c.password->equals("correct horse"));
        O moved = std::move(a);   // a move leaves the source's secret empty, its bytes zeroed
        EXPECT_TRUE(moved.password->equals("correct horse"));
        ASSERT_TRUE(a.password);
        EXPECT_TRUE(a.password->empty());
        const sgcl::string s("correct horse");
        O from_string{.password = sgcl::crypto::secret_text(s)};
        EXPECT_TRUE(*from_string.password == *b.password);
        sgcl::crypto::secret_bytes bytes(13);
        std::memcpy(bytes.as_span().data(), "correct horse", 13);
        O from_bytes{.password = sgcl::crypto::secret_text(std::move(bytes))};
        EXPECT_TRUE(*from_bytes.password == *b.password);
        EXPECT_TRUE(bytes.empty());   // taken over, no copy
        O none;
        EXPECT_FALSE(none.password);
        O empty{.password = ""};   // an empty password is a password (7-Zip's -p"", zip's empty one)
        ASSERT_TRUE(empty.password);
        EXPECT_TRUE(empty.password->empty());
    }
}

TEST(SevenZipExtract_Tests, TheOptionsPasswordIsASecretText) {
    password_forms<sevenzip::options>();
    password_forms<sgcl::compress::zip::options>();
}

namespace {

    // An archive of a tree: two files (one of mode 0600 and a time), a
    // directory, an empty file, a link to a file beside it
    std::string archive_of(const fs::path& where, const sevenzip::options& o) {
        const std::string path = (where.parent_path() / (where.filename().string() + ".7z")).string();
        sevenzip::writer w(sgcl::string(path), o);
        sevenzip::entry_info mode;
        mode.mode = sgcl::io::permissions(0600);
        mode.modified = sgcl::time::datetime::from_unix_nano(int64_t(1700000000) * 1000000000);
        w.add("top.txt", compress_test::bytes(std::string(7000, 't')), mode);
        w.add_directory("dir/inner");
        w.add("dir/file.bin", compress_test::bytes(std::string("\x01\x02\x03", 3)));
        w.add("dir/empty", compress_test::bytes(std::string()));
        sevenzip::entry_info link;
        link.symlink = true;
        w.add("dir/link", compress_test::bytes(std::string("file.bin")), link);
        EXPECT_TRUE(w.close());
        return path;
    }

    void check_tree(const fs::path& out) {
        EXPECT_EQ(contents_of(out / "top.txt"), std::string(7000, 't'));
        EXPECT_EQ(contents_of(out / "dir/file.bin"), std::string("\x01\x02\x03", 3));
        EXPECT_TRUE(fs::is_directory(out / "dir/inner"));
        EXPECT_TRUE(fs::exists(out / "dir/empty"));
        EXPECT_EQ(fs::file_size(out / "dir/empty"), 0u);
        EXPECT_TRUE(fs::is_symlink(out / "dir/link"));
        EXPECT_EQ(fs::read_symlink(out / "dir/link").string(), "file.bin");
        struct ::stat st;
        ASSERT_EQ(::stat((out / "top.txt").c_str(), &st), 0);
        EXPECT_EQ(st.st_mode & 0777, 0600u);
        EXPECT_EQ(int64_t(st.st_mtime), int64_t(1700000000));
    }

    sgcl::compress::errc code_of(const sgcl::expected<void, sgcl::compress::error>& r) {
        return r ? sgcl::compress::errc{} : r.error().code();
    }
}

TEST(SevenZipExtract_Tests, ATreeWithAndWithoutAPassword) {
    const auto plain = scratch("plain");
    const std::string a = archive_of(plain, {});
    auto r = sevenzip::extract(sgcl::string(a), sgcl::string((plain / "out").string()));
    ASSERT_TRUE(r) << r.error().message();
    check_tree(plain / "out");

    const auto enc = scratch("encrypted");
    const std::string b = archive_of(enc, with_password("correct horse"));
    // the password as a literal, a string, a secret_bytes taken over
    auto x = sevenzip::extract(sgcl::string(b), sgcl::string((enc / "out1").string()), sevenzip::options{.password = "correct horse"});
    ASSERT_TRUE(x) << x.error().message();
    check_tree(enc / "out1");
    auto y = sevenzip::extract(sgcl::string(b), sgcl::string((enc / "out2").string()), sevenzip::options{.password = sgcl::crypto::secret_text(sgcl::string("correct horse"))});
    ASSERT_TRUE(y) << y.error().message();
    sgcl::crypto::secret_bytes bytes(13);
    std::memcpy(bytes.as_span().data(), "correct horse", 13);
    sgcl::crypto::secret_text secret(std::move(bytes));
    auto z = sevenzip::extract(sgcl::string(b), sgcl::string((enc / "out3").string()), sevenzip::options{.password = secret.clone()});
    ASSERT_TRUE(z) << z.error().message();
    check_tree(enc / "out3");
    // an archive opened, read by name
    auto opened = sevenzip::archive::open(sgcl::string(b), sevenzip::options{.password = std::move(secret)});
    ASSERT_TRUE(opened);
    auto data = opened->read("dir/file.bin");
    ASSERT_TRUE(data);
    EXPECT_EQ(data->size(), 3u);
}

TEST(SevenZipExtract_Tests, AWrongPasswordAndNone) {
    const auto enc = scratch("wrong");
    const std::string b = archive_of(enc, with_password("correct horse"));
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(b), sgcl::string((enc / "out").string()), sevenzip::options{.password = "battery staple"})),
              sgcl::compress::errc::wrong_password);
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(b), sgcl::string((enc / "none").string()))),
              sgcl::compress::errc::password_required);
    // the header plain, the data encrypted: the error at the first file
    auto o = with_password("correct horse");
    o.encrypt_header = false;
    const auto half = scratch("half");
    const std::string c = archive_of(half, o);
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(c), sgcl::string((half / "out").string()))),
              sgcl::compress::errc::password_required);
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(c), sgcl::string((half / "out2").string()), sevenzip::options{.password = "nope"})),
              sgcl::compress::errc::wrong_password);
}

TEST(SevenZipExtract_Tests, NamesAndLinksThatLeaveTheDirectory) {
    for (const char* bad : {"../evil.txt", "a/../../evil.txt", "/abs/evil.txt"}) {
        const auto d = scratch("names");
        const std::string path = (d.parent_path() / "names.7z").string();
        {
            // made by hand: the writer refuses such a name (audit compress-enc 10)
            std::ofstream(path, std::ios::binary) << sevenzip_by_hand({{"fine.txt", "fine"}, {bad, "evil"}});
            sevenzip::writer w{sgcl::string((d.parent_path() / "refused.7z").string())};
            w.add(sgcl::string(bad), compress_test::bytes(std::string("evil")));
            auto refused = w.close();
            ASSERT_FALSE(refused) << bad;
            EXPECT_EQ(refused.error().code(), sgcl::compress::errc::invalid_argument) << bad;
        }
        auto r = sevenzip::extract(sgcl::string(path), sgcl::string((d / "out").string()));
        EXPECT_EQ(code_of(r), sgcl::compress::errc::insecure_path) << bad;
        EXPECT_FALSE(fs::exists(d / "out/fine.txt")) << bad << ": nothing written";
        EXPECT_FALSE(fs::exists(d / "evil.txt")) << bad;
    }
    // a link out: refused where it comes; a link inside through ".." is fine
    for (auto [target, ok] : {std::pair{"../../outside", false}, std::pair{"/etc/passwd", false}, std::pair{"../top.txt", true}}) {
        const auto d = scratch("links");
        const std::string path = (d.parent_path() / "links.7z").string();
        {
            sevenzip::writer w{sgcl::string(path)};
            w.add("top.txt", compress_test::bytes(std::string("top")));
            sevenzip::entry_info link;
            link.symlink = true;
            w.add("dir/link", compress_test::bytes(std::string(target)), link);
            ASSERT_TRUE(w.close());
        }
        auto r = sevenzip::extract(sgcl::string(path), sgcl::string((d / "out").string()));
        if (ok) {
            EXPECT_TRUE(r) << target;
            EXPECT_EQ(contents_of(d / "out/dir/link"), "top");
        } else {
            EXPECT_EQ(code_of(r), sgcl::compress::errc::insecure_path) << target;
            EXPECT_FALSE(fs::is_symlink(d / "out/dir/link")) << target;
        }
    }
}

TEST(SevenZipExtract_Tests, InATaskThePasswordReadAtTheCall) {
    const auto enc = scratch("task");
    const std::string b = archive_of(enc, with_password("correct horse"));
    std::string pw = "correct horse";
    // the tasks made, then the caller's bytes overwritten: the keys were made at the call
    auto extracting = sevenzip::async_extract(sgcl::string(b), sgcl::string((enc / "out").string()), sevenzip::options{.password = sgcl::crypto::secret_text(pw)});
    auto opening = sevenzip::archive::async_open(sgcl::string(b), sevenzip::options{.password = sgcl::crypto::secret_text(pw)});
    std::fill(pw.begin(), pw.end(), 'x');
    auto r = sgcl::async::spawn(std::move(extracting)).wait();
    ASSERT_TRUE(r) << r.error().message();
    check_tree(enc / "out");
    auto a = sgcl::async::spawn(std::move(opening)).wait();
    ASSERT_TRUE(a) << a.error().message();
    EXPECT_GE(a->entries().size(), 5u);
}

TEST(SevenZipExtract_Tests, MaxSizeFromTheOptions) {
    const auto d = scratch("max");
    const std::string a = archive_of(d, {});
    sevenzip::options small;
    small.limit.max_size = 2;
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(a), sgcl::string((d / "out").string()), small)), sgcl::compress::errc::too_large);
    EXPECT_FALSE(fs::exists(d / "out/dir/file.bin")) << "nothing written";
    sevenzip::options none;
    none.limit.max_size = 0;
    EXPECT_TRUE(sevenzip::extract(sgcl::string(a), sgcl::string((d / "all").string()), none));
}

namespace {
    // How many descriptors of the process name the file at path: each one
    // asked for its file's path (macOS F_GETPATH; Linux /proc/self/fd/N,
    // UNTESTED here), against the file's real path. Other descriptors, and a
    // sweep closing one of them, change nothing. -1: no way to ask here
    int descriptors_naming(const std::string& path) {
#if defined(__APPLE__) || defined(__linux__)
        char real[PATH_MAX];
        if (!::realpath(path.c_str(), real)) {
            return -1;
        }
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        int n = 0;
        while (const dirent* e = ::readdir(dir)) {
            if (e->d_name[0] < '0' || e->d_name[0] > '9') {
                continue;
            }
            const int fd = std::atoi(e->d_name);
            if (fd == ::dirfd(dir)) {
                continue;
            }
            char named[PATH_MAX];
#if defined(__APPLE__)
            if (::fcntl(fd, F_GETPATH, named) == -1) {
                continue;
            }
#else
            const std::string link = "/proc/self/fd/" + std::to_string(fd);
            const ssize_t len = ::readlink(link.c_str(), named, sizeof(named) - 1);
            if (len < 0) {
                continue;
            }
            named[len] = '\0';
#endif
            n += std::strcmp(named, real) == 0;
        }
        ::closedir(dir);
        return n;
#else
        (void)path;
        return -1;
#endif
    }
}

// extract opened the archive from its path and left it open: its descriptor
// (and the keys made from the password) waited for the collector's sweep.
// Now the call closes it on every way out: after an extract, an extract
// refused by archive::open (a wrong password, the header encrypted), one
// refused by extract_into (a wrong password, the header plain: the error at
// the first file) and the task's, no descriptor of the process names the
// archive, whatever else the process opens or the sweep closes (RULES 3.13;
// DESIGN 967)
TEST(SevenZipExtract_Tests, ExtractClosesTheArchiveItOpened) {
    const auto d = scratch("closed");
    const std::string a = archive_of(d, {});
    const std::string b = archive_of(scratch("closed_enc"), with_password("correct horse"));
    auto half = with_password("correct horse");
    half.encrypt_header = false;
    const std::string c = archive_of(scratch("closed_half"), half);
    if (descriptors_naming(a) < 0) {
        GTEST_SKIP() << "no way to ask a descriptor for its path on this system";
    }
    ASSERT_EQ(descriptors_naming(a), 0);
    ASSERT_TRUE(sevenzip::extract(sgcl::string(a), sgcl::string((d / "out").string())));
    EXPECT_EQ(descriptors_naming(a), 0) << "the archive's file still open after extract";
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(b), sgcl::string((d / "wrong").string()), with_password("wrong horse"))),
              sgcl::compress::errc::wrong_password);
    EXPECT_EQ(descriptors_naming(b), 0) << "the archive's file still open after an extract refused by its open";
    EXPECT_EQ(code_of(sevenzip::extract(sgcl::string(c), sgcl::string((d / "half").string()), with_password("wrong horse"))),
              sgcl::compress::errc::wrong_password);
    EXPECT_EQ(descriptors_naming(c), 0) << "the archive's file still open after an extract refused at its first file";
    ASSERT_TRUE(sgcl::async::spawn(sevenzip::async_extract(sgcl::string(a), sgcl::string((d / "task").string()))).wait());
    EXPECT_EQ(descriptors_naming(a), 0) << "the archive's file still open after async_extract";
    check_tree(d / "out");
    check_tree(d / "task");
    fs::remove_all(d);
    fs::remove(a);
    fs::remove(b);
    fs::remove(c);
}
