//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The extraction of tar, zip and 7z against archives made to leave the
// directory (DESIGN 540, the audit's compress-a 1, 3, 8, 9, 10, 12 and
// compress-b 1): chains of symbolic links of one archive ("a" -> ".", then
// "t" -> "a/..": t is the directory's parent, and a name under t lands
// beside the directory), a hard link to a symbolic link, links on disk
// before the extraction (a former archive's), set-id bits, a second pass
// that reads other bytes than the first, the number of entries, a forged
// AES strength. Every extraction goes into a directory inside the test's
// own scratch directory, so that what escapes lands in the scratch
// directory, where the test looks for it.
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <limits.h>
#include <sys/stat.h>

#include <filesystem>
#include <string>
#include <vector>

using namespace compress_test;

namespace {
    namespace io = sgcl::io;
    namespace fs = std::filesystem;
    namespace tar = sgcl::compress::tar;
    namespace zip = sgcl::compress::zip;
    namespace sevenzip = sgcl::compress::sevenzip;
    using sgcl::string;

    struct Scratch {
        std::string dir;

        Scratch() {
            static std::atomic<int> n{0};
            dir = (sgcl_test::temp_root() / ("sgcl_extract_safety_" + std::to_string(::getpid()) + "_" + std::to_string(n++))).string();
            fs::remove_all(dir);
            fs::create_directories(dir);
            dir = fs::canonical(dir).string();   // macOS: /var is a link to /private/var
        }

        ~Scratch() {
            std::error_code ec;
            fs::remove_all(dir, ec);   // never throws from here: a deep tree may be past PATH_MAX
        }

        std::string operator/(const std::string& name) const {
            return dir + "/" + name;
        }
    };

    void write_file(const std::string& path, const std::string& data) {
        std::ofstream(path, std::ios::binary) << data;
    }

    std::string contents_of(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // Whether a symbolic link under root resolves outside it
    bool a_link_leaves(const std::string& root) {
        if (!fs::exists(fs::symlink_status(root))) {
            return false;
        }
        const std::string base = fs::canonical(root).string() + "/";
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it) {
            if (!fs::is_symlink(fs::symlink_status(it->path()))) {
                continue;
            }
            std::error_code ec;
            const auto real = fs::weakly_canonical(it->path(), ec).string();
            if (ec || (real + "/").compare(0, base.size(), base) != 0) {
                return true;
            }
        }
        return false;
    }

    tar::entry tar_file(const std::string& name, size_t size = 0, unsigned mode = 0644) {
        tar::entry e;
        e.name = string(name);
        e.size = size;
        e.mode = io::permissions(mode);
        return e;
    }

    tar::entry tar_dir(const std::string& name) {
        tar::entry e = tar_file(name, 0, 0755);
        e.type = tar::kind::directory;
        return e;
    }

    tar::entry tar_link(const std::string& name, const std::string& target, tar::kind k = tar::kind::symlink) {
        tar::entry e;
        e.name = string(name);
        e.type = k;
        e.link_name = string(target);
        e.mode = io::permissions(0777);
        return e;
    }

    // The bytes of a tar of the entries, a file's data 'p' bytes. Each
    // entry by a writer of its own, the archives joined without their two
    // zero blocks of the end: one writer refuses a name or a link through
    // another link of the archive, as extract does, and these tests make
    // such archives on purpose (audit compress-enc 10)
    std::string tar_bytes(const sgcl::vector<tar::entry>& entries) {
        std::string out;
        for (const auto& e : entries) {
            io::buffer sink;
            tar::writer w(sink);
            EXPECT_TRUE(w.write_header(e)) << std::string(e.name.as_string_view());
            if (e.size) {
                std::string data(e.size, 'p');
                EXPECT_TRUE(w.write(bytes(data)));
            }
            EXPECT_TRUE(w.close());
            auto held = sink.data();
            if (held.size() >= 1024) {   // an entry the writer refused: nothing of it (no size_t wrapped below 0)
                out.append(reinterpret_cast<const char*>(held.data()), held.size() - 1024);
            }
        }
        return out + std::string(1024, '\0');
    }

    void tar_to(const std::string& path, const sgcl::vector<tar::entry>& entries) {
        write_file(path, tar_bytes(entries));
    }

    struct ZipItem {
        std::string name;
        std::string data;   // a link's target
        bool symlink = false;
        unsigned mode = 0644;
    };

    // The writer refuses a name through a link of the archive, as extract
    // does (audit compress-enc 10): every name is written with '|' for its
    // '/' (no name then goes through another) and given its '/' back after,
    // in the local header and the central record alike (zip_rename)
    void zip_to(const std::string& path, const std::vector<ZipItem>& items) {
        io::buffer sink;
        zip::writer w(sink);
        for (const auto& i : items) {
            std::string stand_in = i.name;
            std::replace(stand_in.begin(), stand_in.end(), '/', '|');
            zip::entry e;
            e.name = string(stand_in);
            e.symlink = i.symlink;
            e.mode = io::permissions(i.mode);
            e.method = zip::method::store;
            auto out = w.create(e);
            ASSERT_TRUE(out);
            ASSERT_TRUE(out->write(bytes(i.data)));
        }
        ASSERT_TRUE(w.close());
        auto held = sink.data();
        std::string archive(reinterpret_cast<const char*>(held.data()), held.size());
        for (const auto& i : items) {
            if (i.name.find('/') != std::string::npos) {
                std::string stand_in = i.name;
                std::replace(stand_in.begin(), stand_in.end(), '/', '|');
                ASSERT_EQ(zip_rename(archive, stand_in, i.name), 2u) << i.name;
            }
        }
        write_file(path, archive);
    }

    void sevenzip_to(const std::string& path, const std::vector<ZipItem>& items) {
        sevenzip::writer w{string(path)};
        for (const auto& i : items) {
            sevenzip::entry_info info;
            info.symlink = i.symlink;
            info.mode = io::permissions(i.mode);
            w.add(string(i.name), bytes(i.data), info);
        }
        ASSERT_TRUE(w.close());
    }

    template<class R>
    compress::errc code_of(const R& r) {
        return r ? compress::errc{} : r.error().code();
    }

    // A mode made from the archive's `want`: no setuid or setgid, the
    // owner's bits as the archive has them (no umask clears those), no bit
    // the archive does not have; the umask may clear the others'
    void expect_plain(unsigned mode, unsigned want, const std::string& what) {
        EXPECT_EQ(mode & 06000u, 0u) << what;
        EXPECT_EQ(mode & 0700u, want & 0700u) << what;
        EXPECT_EQ(mode & ~want & 0777u, 0u) << what;
    }

    // The AES strength in an entry's 0x9901 field set to v; false without one
    bool set_aes_strength(zip::entry& e, uint8_t v) {
        size_t i = 0;
        while (i + 4 <= e.extra.size()) {
            const unsigned id = unsigned(e.extra[i]) | unsigned(e.extra[i + 1]) << 8;
            const size_t len = size_t(unsigned(e.extra[i + 2]) | unsigned(e.extra[i + 3]) << 8);
            if (id == 0x9901 && len >= 7 && i + 4 + len <= e.extra.size()) {
                e.extra[i + 8] = std::byte{v};
                return true;
            }
            i += 4 + len;
        }
        return false;
    }

    unsigned mode_of(const std::string& path) {
        struct ::stat st;
        EXPECT_EQ(::lstat(path.c_str(), &st), 0) << path;
        return unsigned(st.st_mode) & 07777;
    }
}

// The audit's chain: "a" -> ".", "t" -> "a/.." (each local as text), a hard
// link under t, and the file it names. Before: t/.bashrc was the scratch
// directory's .bashrc, and t a link out of the directory
TEST(CompressExtractSafety_Tests, TarLinkChainLeavesNothingOutside) {
    Scratch s;
    tar_to(s / "chain.tar", {tar_link("a", "."), tar_link("t", "a/.."), tar_link("t/.bashrc", "payload", tar::kind::hardlink), tar_file("payload", 5)});
    auto r = tar::extract(string(s / "chain.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / ".bashrc")));
    EXPECT_FALSE(fs::exists(s / "x")) << "nothing written";
    EXPECT_FALSE(a_link_leaves(s / "x"));

    // the links alone: t would be a link to the scratch directory
    tar_to(s / "links.tar", {tar_link("a", "."), tar_link("t", "a/..")});
    r = tar::extract(string(s / "links.tar"), string(s / "y"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "y"));

    // in the other order: the target names a link the archive lists after it
    tar_to(s / "late.tar", {tar_link("x", "b/.."), tar_link("b", "a"), tar_link("a", ".")});
    r = tar::extract(string(s / "late.tar"), string(s / "z"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(a_link_leaves(s / "z"));

    // compress-b's: d/l -> ".." is the directory, x goes on from there with ".."
    tar_to(s / "deep.tar", {tar_link("d/l", ".."), tar_link("x", "d/l/../escaped")});
    r = tar::extract(string(s / "deep.tar"), string(s / "w"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(a_link_leaves(s / "w"));
}

// Chains that stay inside, and a link that names another link whole: made
TEST(CompressExtractSafety_Tests, TarLinksInsideAreMade) {
    Scratch s;
    tar_to(s / "ok.tar", {tar_file("sub/f", 3), tar_link("sub/l", "f"), tar_link("m", "sub/l"), tar_link("up", "sub/../sub/f"), tar_link("h", "sub/f", tar::kind::hardlink)});
    auto r = tar::extract(string(s / "ok.tar"), string(s / "x"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(contents_of(s / "x/m"), "ppp");
    EXPECT_EQ(contents_of(s / "x/up"), "ppp");
    EXPECT_EQ(contents_of(s / "x/h"), "ppp");
    EXPECT_EQ(fs::read_symlink(s / "x/m").string(), "sub/l");
    EXPECT_FALSE(a_link_leaves(s / "x"));
}

// A hard link to a symbolic link would be a second link whose text is read
// from another directory: refused
TEST(CompressExtractSafety_Tests, TarHardLinkToASymbolicLink) {
    Scratch s;
    tar_to(s / "h.tar", {tar_link("sub/l", "../f"), tar_file("f", 1), tar_link("h", "sub/l", tar::kind::hardlink)});
    auto r = tar::extract(string(s / "h.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "x/h")));
}

// A name through a link on disk is not followed; a new link through a
// former archive's link is resolved as the kernel would and refused
TEST(CompressExtractSafety_Tests, TarLinksOnDiskBeforeTheExtraction) {
    Scratch s;
    fs::create_directories(s / "x");
    fs::create_directories(s / "elsewhere");
    fs::create_directory_symlink(s / "elsewhere", s / "x/p");
    tar_to(s / "through.tar", {tar_file("p/planted", 4)});
    auto r = tar::extract(string(s / "through.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "elsewhere/planted"));

    // two archives into one directory: the first's a -> "." is inside, the second's t -> a/.. is not
    tar_to(s / "first.tar", {tar_link("a", ".")});
    ASSERT_TRUE(tar::extract(string(s / "first.tar"), string(s / "y")));
    tar_to(s / "second.tar", {tar_link("t", "a/..")});
    r = tar::extract(string(s / "second.tar"), string(s / "y"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "y/t")));
    EXPECT_FALSE(a_link_leaves(s / "y"));
    // through the same link, a target that stays inside is made
    tar_to(s / "third.tar", {tar_link("u", "a/a")});
    EXPECT_TRUE(tar::extract(string(s / "third.tar"), string(s / "y")));
}

// A file there already is replaced: its name unlinked, nothing written
// through a hard link or a symbolic link that was there
TEST(CompressExtractSafety_Tests, TarReplacesAndDoesNotWriteThrough) {
    Scratch s;
    fs::create_directories(s / "x");
    write_file(s / "victim", "keep");
    write_file(s / "victim2", "keep2");
    fs::create_hard_link(s / "victim", s / "x/f");
    fs::create_symlink(s / "victim2", s / "x/g");
    tar_to(s / "r.tar", {tar_file("f", 2), tar_file("g", 3)});
    auto r = tar::extract(string(s / "r.tar"), string(s / "x"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(contents_of(s / "victim"), "keep");
    EXPECT_EQ(contents_of(s / "victim2"), "keep2");
    EXPECT_EQ(contents_of(s / "x/f"), "pp");
    EXPECT_EQ(contents_of(s / "x/g"), "ppp");
    EXPECT_FALSE(fs::is_symlink(fs::symlink_status(s / "x/g")));
}

// setuid, setgid: never; a directory keeps its sticky bit
TEST(CompressExtractSafety_Tests, TarSetIdBitsDropped) {
    Scratch s;
    tar::entry dir = tar_file("d/", 0, 07755);
    dir.type = tar::kind::directory;
    tar_to(s / "m.tar", {dir, tar_file("d/run", 2, 06755), tar_file("plain", 1, 04711)});
    auto r = tar::extract(string(s / "m.tar"), string(s / "x"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    expect_plain(mode_of(s / "x/d/run"), 0755, "d/run");
    expect_plain(mode_of(s / "x/plain"), 0711, "plain");
    EXPECT_EQ(mode_of(s / "x/d") & 06000u, 0u);
    EXPECT_EQ(mode_of(s / "x/d") & 01000u, 01000u) << "the sticky bit kept";
}

// The second pass reads other bytes than the first (the file changed
// between them): every entry is checked again
TEST(CompressExtractSafety_Tests, TarSecondPassCheckedAgain) {
    Scratch s;
    auto passes = [](std::string first, std::string second) {
        return [first, second](int pass) -> sgcl::expected<compress::detail::TarPass, compress::error> {
            const std::string& b = pass == 0 ? first : second;
            return compress::detail::TarPass{io::reader(io::buffer(bytes(b))), false};
        };
    };
    const std::string clean = tar_bytes({tar_file("fine.txt", 3)});
    // "../x", which the writer refuses: written as "xx/x", changed after
    std::string up = tar_bytes({tar_file("fine.txt", 3), tar_file("xx/x", 3)});
    ASSERT_EQ(tar_patch(up, "xx/x", "../x"), 1u);
    auto r = compress::detail::tar_extract_passes(passes(clean, up), string(s / "out"), 0, 0);
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "x"));
    // a chain the first pass did not have: no link made
    r = compress::detail::tar_extract_passes(passes(clean, tar_bytes({tar_link("a", "."), tar_link("t", "a/..")})), string(s / "out2"), 0, 0);
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "out2/t")));
    // more entries or bytes than the bounds the first pass met
    r = compress::detail::tar_extract_passes(passes(clean, tar_bytes({tar_file("a", 1), tar_file("b", 1)})), string(s / "out3"), 0, 1);
    EXPECT_EQ(code_of(r), compress::errc::too_large);
    r = compress::detail::tar_extract_passes(passes(clean, tar_bytes({tar_file("a", 10)})), string(s / "out4"), 5, 0);
    EXPECT_EQ(code_of(r), compress::errc::too_large);
    EXPECT_FALSE(fs::exists(s / "out4/a"));
    // a name through a link the second pass alone has: only the second
    // pass's own check refuses it (without it, t would be made a directory
    // with f in it, and the link t fail over it: errc::io)
    r = compress::detail::tar_extract_passes(passes(clean, tar_bytes({tar_link("t", "sub"), tar_file("t/f", 2)})), string(s / "out6"), 0, 0);
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "out6/t")));
    // the same bytes twice: written
    r = compress::detail::tar_extract_passes(passes(clean, clean), string(s / "out5"), 0, 0);
    ASSERT_TRUE(r);
    EXPECT_EQ(contents_of(s / "out5/fine.txt"), "ppp");
}

// options::max_entries: past it nothing is written; 0 is no bound
TEST(CompressExtractSafety_Tests, TarMaxEntries) {
    EXPECT_EQ(tar::options{}.max_entries, compress::limits{}.max_entries);
    Scratch s;
    sgcl::vector<tar::entry> entries;
    for (int i = 0; i < 11; ++i) {
        entries.push_back(tar_file("e" + std::to_string(i)));
    }
    tar_to(s / "n.tar", entries);
    auto r = tar::extract(string(s / "n.tar"), string(s / "x"), {.max_entries = 10});
    EXPECT_EQ(code_of(r), compress::errc::too_large);
    EXPECT_FALSE(fs::exists(s / "x"));
    EXPECT_TRUE(tar::extract(string(s / "n.tar"), string(s / "y"), {.max_entries = 11}));
    EXPECT_TRUE(fs::exists(s / "y/e10"));
    EXPECT_TRUE(tar::extract(string(s / "n.tar"), string(s / "z"), {.max_entries = 0}));
}

TEST(CompressExtractSafety_Tests, ZipLinkChainWritesNothing) {
    Scratch s;
    zip_to(s / "chain.zip", {{"payload", "evil"}, {"a", ".", true}, {"t", "a/..", true}, {"t/f", "x", true}});
    auto r = zip::extract(string(s / "chain.zip"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "x/payload")) << "nothing written";
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "f")));
    EXPECT_FALSE(a_link_leaves(s / "x"));

    zip_to(s / "links.zip", {{"a", ".", true}, {"t", "a/..", true}});
    r = zip::extract(string(s / "links.zip"), string(s / "y"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(a_link_leaves(s / "y"));
}

// compress-a 9: a link's target checked before the files are written
TEST(CompressExtractSafety_Tests, ZipLinkTargetCheckedBeforeWriting) {
    Scratch s;
    zip_to(s / "late.zip", {{"a", "data"}, {"l", "../x", true}});
    auto r = zip::extract(string(s / "late.zip"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "x/a"));
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "x/l")));
}

TEST(CompressExtractSafety_Tests, ZipSetIdBitsAndMaxEntries) {
    EXPECT_EQ(zip::options{}.max_entries, compress::limits{}.max_entries);
    Scratch s;
    zip_to(s / "m.zip", {{"run", "#!", false, 06755}});
    ASSERT_TRUE(zip::extract(string(s / "m.zip"), string(s / "x")));
    expect_plain(mode_of(s / "x/run"), 0755, "run");

    std::vector<ZipItem> many;
    for (int i = 0; i < 11; ++i) {
        many.push_back({"e" + std::to_string(i), ""});
    }
    zip_to(s / "n.zip", many);
    auto r = zip::extract(string(s / "n.zip"), string(s / "y"), {.max_entries = 10});
    EXPECT_EQ(code_of(r), compress::errc::too_large);
    EXPECT_FALSE(fs::exists(s / "y"));
    EXPECT_TRUE(zip::extract(string(s / "n.zip"), string(s / "z"), {.max_entries = 11}));
    EXPECT_TRUE(zip::extract(string(s / "n.zip"), string(s / "w"), {.max_entries = 0}));
}

// compress-a 10: an entry whose AES field says strength 9, handed to
// read(): the salt it sizes does not fit the reader's buffer
TEST(CompressExtractSafety_Tests, ZipForgedAesStrength) {
    io::buffer sink;
    {
        zip::writer w(sink, zip::options{.password = "pw"});
        ASSERT_TRUE(w.add("a.txt", bytes("secret data")));
        ASSERT_TRUE(w.close());
    }
    auto held = sink.data();
    auto a = zip::archive::from(held, zip::options{.password = "pw"});
    ASSERT_TRUE(a);
    zip::entry e = a->entries()[0];
    ASSERT_TRUE(a->read(e));
    ASSERT_TRUE(set_aes_strength(e, 9));
    auto r = a->read(e);
    EXPECT_EQ(code_of(r), compress::errc::invalid_header);
    for (uint8_t strength : {uint8_t(0), uint8_t(4), uint8_t(255)}) {
        ASSERT_TRUE(set_aes_strength(e, strength));
        EXPECT_EQ(code_of(a->read(e)), compress::errc::invalid_header) << int(strength);
    }
}

TEST(CompressExtractSafety_Tests, SevenZipLinkChains) {
    Scratch s;
    sevenzip_to(s / "deep.7z", {{"d/l", "..", true}, {"x", "d/l/../escaped", true}});
    auto r = sevenzip::extract(string(s / "deep.7z"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "x/x")));
    EXPECT_FALSE(a_link_leaves(s / "x"));

    // made by hand: the writer refuses t/f, a name through the archive's link t (audit compress-enc 10)
    write_file(s / "chain.7z", sevenzip_by_hand({{"payload", "evil"}, {"a", ".", true}, {"t", "a/..", true}, {"t/f", "evil"}}));
    r = sevenzip::extract(string(s / "chain.7z"), string(s / "y"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "y/payload")) << "a name through a link of the archive: nothing written";
    EXPECT_FALSE(fs::exists(s / "f"));
    EXPECT_FALSE(a_link_leaves(s / "y"));

    sevenzip_to(s / "links.7z", {{"a", ".", true}, {"t", "a/..", true}});
    r = sevenzip::extract(string(s / "links.7z"), string(s / "z"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(a_link_leaves(s / "z"));
}

TEST(CompressExtractSafety_Tests, SevenZipModesAndLinksOnDisk) {
    Scratch s;
    sevenzip_to(s / "m.7z", {{"run", "#!", false, 06755}});
    ASSERT_TRUE(sevenzip::extract(string(s / "m.7z"), string(s / "x")));
    expect_plain(mode_of(s / "x/run"), 0755, "run");

    fs::create_directories(s / "y");
    fs::create_directories(s / "elsewhere");
    fs::create_directory_symlink(s / "elsewhere", s / "y/p");
    sevenzip_to(s / "through.7z", {{"p/planted", "evil"}});
    auto r = sevenzip::extract(string(s / "through.7z"), string(s / "y"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "elsewhere/planted"));
}

// A name of PATH_MAX bytes or more is the system's ENAMETOOLONG, as the
// whole path was before the extraction walked it part by part: the walk of an
// entry stays bounded. One byte less is made. (A link on disk deep in a tree
// past PATH_MAX made by another is still found: IoBeneath_Tests'
// LinkResolvesBeneathPastPathMax, each part looked up in its directory.)
TEST(CompressExtractSafety_Tests, TarNamesPastPathMax) {
    Scratch s;
    std::string name;   // parts of 200 bytes, then one to make PATH_MAX - 1 bytes
    while (name.size() + 201 < size_t(PATH_MAX) - 1) {
        name += std::string(200, char('a' + name.size() % 26)) + "/";
    }
    name += std::string(size_t(PATH_MAX) - 1 - name.size(), 'f');
    ASSERT_EQ(name.size(), size_t(PATH_MAX) - 1);
    tar_to(s / "fits.tar", {tar_file(name, 1)});
    auto r = tar::extract(string(s / "fits.tar"), string(s / "x"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());

    for (const auto& entry : {tar_file(name + "g", 1), tar_dir(name + "g/"), tar_link(name + "g", "f"), tar_link(name + "g", "ok", tar::kind::hardlink)}) {
        tar_to(s / "long.tar", {tar_file("ok", 1), entry});
        r = tar::extract(string(s / "long.tar"), string(s / "y"));
        ASSERT_FALSE(r) << int(entry.type);
        EXPECT_EQ(r.error().code(), compress::errc::io);
        ASSERT_TRUE(r.error().io_error());
        EXPECT_EQ(r.error().io_error()->code(), std::errc::filename_too_long) << std::string_view(r.error().message());
        std::error_code ec;
        fs::remove_all(s / "y", ec);
    }
    // a hard link's target of PATH_MAX bytes: the same
    tar_to(s / "target.tar", {tar_link("h", name + "g", tar::kind::hardlink)});
    r = tar::extract(string(s / "target.tar"), string(s / "z"));
    ASSERT_FALSE(r);
    ASSERT_TRUE(r.error().io_error());
    EXPECT_EQ(r.error().io_error()->code(), std::errc::filename_too_long);
}

// A symbolic link's target of more than 4096 bytes: refused by the first
// pass (errc::too_large, as zip's and 7z's), nothing written; it was resolved
// on disk part by part and then refused by symlink, the files before it written
TEST(CompressExtractSafety_Tests, TarLinkTargetPast4096) {
    Scratch s;
    std::string target;
    while (target.size() < 4097) {
        target += "a/";
    }
    target.resize(4097);   // "a/a/.../a": local, 4097 bytes
    tar_to(s / "t.tar", {tar_file("ok", 1), tar_link("l", target)});
    auto r = tar::extract(string(s / "t.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::too_large);
    EXPECT_FALSE(fs::exists(s / "x")) << "nothing written";
    // 4096 bytes pass the bound (no system makes a link that long: its own error then)
    target.resize(4096);
    tar_to(s / "t2.tar", {tar_link("l", target)});
    r = tar::extract(string(s / "t2.tar"), string(s / "y"));
    EXPECT_NE(code_of(r), compress::errc::too_large);
}

// What a file system takes for one name in other bytes (case on APFS and
// HFS+), and links made later: a link checked now is not turned outward by
// what is made after it
TEST(CompressExtractSafety_Tests, TarLinkNotTurnedOutwardLater) {
    Scratch s;
    // one archive: "a" is missing when t is checked, A -> "." is "a" on a case-insensitive disk
    tar_to(s / "case.tar", {tar_link("t", "a/.."), tar_link("A", ".")});
    auto r = tar::extract(string(s / "case.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "x/t")));
    EXPECT_FALSE(a_link_leaves(s / "x"));
    // the other order: A -> "." is on disk when t is checked
    tar_to(s / "case2.tar", {tar_link("A", "."), tar_link("t", "a/..")});
    r = tar::extract(string(s / "case2.tar"), string(s / "x2"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(a_link_leaves(s / "x2"));

    // two extractions: a file x, then a link through x/..; a later x -> "." would turn it out
    tar_to(s / "file.tar", {tar_file("x", 1)});
    ASSERT_TRUE(tar::extract(string(s / "file.tar"), string(s / "y")));
    tar_to(s / "through.tar", {tar_link("t", "x/../y")});
    r = tar::extract(string(s / "through.tar"), string(s / "y"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(fs::symlink_status(s / "y/t")));

    // an empty directory x and a link through it: made; a later link x is not made over the directory
    tar::entry dir = tar_file("x/", 0, 0755);
    dir.type = tar::kind::directory;
    tar_to(s / "dir.tar", {dir, tar_link("t", "x/../y")});
    r = tar::extract(string(s / "dir.tar"), string(s / "z"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    tar_to(s / "over.tar", {tar_link("x", ".")});
    r = tar::extract(string(s / "over.tar"), string(s / "z"));
    EXPECT_FALSE(r);
    EXPECT_TRUE(fs::is_directory(fs::symlink_status(s / "z/x")));
    EXPECT_FALSE(a_link_leaves(s / "z"));
}

// A hard link to itself (or to the file its name is already): nothing
// unlinked, the file kept
TEST(CompressExtractSafety_Tests, TarHardLinkToItself) {
    Scratch s;
    tar_to(s / "self.tar", {tar_file("h", 3), tar_link("h", "h", tar::kind::hardlink), tar_link("./h", "h", tar::kind::hardlink)});
    auto r = tar::extract(string(s / "self.tar"), string(s / "x"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(contents_of(s / "x/h"), "ppp");
}

// A directory there already that may be searched and written but not
// listed (0311): walked as the kernel walks it, the directory itself too
TEST(CompressExtractSafety_Tests, TarIntoASearchOnlyDirectory) {
    Scratch s;
    fs::create_directories(s / "x/locked");
    tar_to(s / "l.tar", {tar_file("locked/f", 2)});
    fs::permissions(s / "x/locked", fs::perms(0311));
    auto r = tar::extract(string(s / "l.tar"), string(s / "x"));
    fs::permissions(s / "x/locked", fs::perms(0755));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(contents_of(s / "x/locked/f"), "pp");

    tar_to(s / "top.tar", {tar_file("g", 1)});
    fs::create_directories(s / "y");
    fs::permissions(s / "y", fs::perms(0311));
    r = tar::extract(string(s / "top.tar"), string(s / "y"));
    fs::permissions(s / "y", fs::perms(0755));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(contents_of(s / "y/g"), "p");
}

// A symbolic link there already is never replaced by another one: three
// extractions, the second's link checked through the first's, the third's
// would turn it out of the directory
TEST(CompressExtractSafety_Tests, TarSymlinkNeverReplacedByAnother) {
    Scratch s;
    tar::entry sub = tar_file("sub/", 0, 0755);
    sub.type = tar::kind::directory;
    tar_to(s / "one.tar", {sub, tar_link("a", "sub")});
    ASSERT_TRUE(tar::extract(string(s / "one.tar"), string(s / "x")));
    tar_to(s / "two.tar", {tar_link("t", "a/..")});   // a -> sub, so t is the directory itself
    auto r = tar::extract(string(s / "two.tar"), string(s / "x"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    tar_to(s / "three.tar", {tar_link("a", ".")});
    r = tar::extract(string(s / "three.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_EQ(fs::read_symlink(s / "x/a").string(), "sub");
    EXPECT_FALSE(a_link_leaves(s / "x"));
    // the same archive again: the same links, made already
    EXPECT_TRUE(tar::extract(string(s / "one.tar"), string(s / "x")));
}

// A name listed before the link it goes through: refused by the first pass,
// nothing written (the first pass checks each symbolic link against the
// names listed before it)
TEST(CompressExtractSafety_Tests, TarNameBeforeItsLink) {
    Scratch s;
    tar_to(s / "early.tar", {tar_file("ok", 1), tar_file("t/f", 2), tar_link("t", "sub")});
    auto r = tar::extract(string(s / "early.tar"), string(s / "x"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "x")) << "nothing written";
    // through the link with "." and "..", a directory under it, a hard link's
    // name, a link deeper: the same
    const sgcl::vector<tar::entry> through{tar_file("t/./f", 1), tar_file("t/x/../f", 1), tar_dir("t/a/"), tar_link("t/h", "ok", tar::kind::hardlink), tar_file("d/t/f", 1)};
    int i = 0;
    for (const auto& e : through) {
        const std::string link = e.name.as_string_view().starts_with("d/") ? "d/t" : "t";
        const std::string out = "y" + std::to_string(i++);
        tar_to(s / "through.tar", {tar_file("ok", 1), e, tar_link(link, "sub")});
        r = tar::extract(string(s / "through.tar"), string(s / out));
        EXPECT_EQ(code_of(r), compress::errc::insecure_path) << std::string_view(e.name.as_string_view());
        EXPECT_FALSE(fs::exists(s / out)) << std::string_view(e.name.as_string_view());
    }
    // a link whose own name goes through it ("d/l/.." is the link d): as zip
    // and 7z. The writer refuses that name too: written as "d/l/xx", changed after
    std::string own = tar_bytes({tar_file("ok", 1), tar_link("d/l/xx", "sub")});
    ASSERT_EQ(tar_patch(own, "d/l/xx", "d/l/.."), 1u);
    write_file(s / "own.tar", own);
    r = tar::extract(string(s / "own.tar"), string(s / "v"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_FALSE(fs::exists(s / "v"));
    // names that do not go through t, whose bytes begin like it: made
    tar_to(s / "beside.tar", {tar_file("tt/f", 1), tar_file("t.d/f", 1), tar_dir("u/t/"), tar_link("t", "tt")});
    r = tar::extract(string(s / "beside.tar"), string(s / "z"));
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(contents_of(s / "z/t/f"), "p");
    // the link listed first: refused at the name, with its own words
    tar_to(s / "late.tar", {tar_link("t", "sub"), tar_file("t/f", 1)});
    r = tar::extract(string(s / "late.tar"), string(s / "w"));
    EXPECT_EQ(code_of(r), compress::errc::insecure_path);
    EXPECT_NE(std::string_view(r.error().message()).find("goes through a symbolic link of the archive: t/f"), std::string_view::npos)
        << std::string_view(r.error().message());
    EXPECT_FALSE(fs::exists(s / "w"));
}
