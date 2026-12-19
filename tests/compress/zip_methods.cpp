//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zip's methods past deflate (bzip2 12, LZMA 14, zstd 93, xz 95) and its
// encryptions: WinZip AES (AE-1 and AE-2) both ways, ZipCrypto read. The
// oracles, both ways where they write: 7-Zip (7zz: every method but zstd
// written, all of them read, AES-128/192/256 and ZipCrypto both ways),
// Info-ZIP's zip -P (ZipCrypto, with and without a data descriptor),
// Python's zipfile (stored, deflate, bzip2, LZMA, zstd both ways; ZipCrypto
// read; no AES). Then what no tool shows: the password check before any
// data, the authentication code after it, a byte changed under AES, a cut
// entry, the errors of each case, the async forms, the password's bytes
// gone before the task runs.
#include <sgcl/crypto/pbkdf2.h>
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>
#include <sgcl/crypto/aes.h>
#include <src/compress/zip_state.h>

#include <map>

using namespace compress_test;

namespace {
    namespace io = sgcl::io;
    namespace zip = compress::zip;
    using sgcl::string;

    bool have(const char* tool) {
        return run_status(shell_line("command -v " + std::string(tool)), probe_cap) == 0;
    }

    int run(const std::string& command) {
        return run_status(shell_line(command), convert_cap);
    }

    std::string q(const std::string& path) {
        return "'" + path + "'";
    }

    std::string read_file(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    void write_file(const std::string& path, const std::string& data) {
        std::ofstream(path, std::ios::binary) << data;
    }

    struct Scratch {
        std::string dir;

        Scratch() {
            static std::atomic<int> n{0};
            dir = (sgcl_test::temp_root() / ("sgcl_zip_methods_" + std::to_string(::getpid()) + "_" + std::to_string(n++))).string();
            std::filesystem::remove_all(dir);
            std::filesystem::create_directories(dir);
        }

        ~Scratch() {
            std::filesystem::remove_all(dir);
        }

        std::string operator/(const std::string& name) const {
            return dir + "/" + name;
        }
    };

    // Text that compresses, and bytes that do not, of n bytes
    std::string payload(size_t n, uint32_t seed, bool random = false) {
        std::mt19937 rng(seed);
        static const char* words[] = {"alpha ", "beta ", "gamma ", "delta ", "zip ", "entry\n"};
        std::string s;
        while (s.size() < n) {
            if (random) {
                s += char(rng());
            } else {
                s += words[rng() % 6];
            }
        }
        s.resize(n);
        return s;
    }

    const zip::method AllMethods[] = {zip::method::store, zip::method::deflate, zip::method::bzip2, zip::method::lzma, zip::method::zstd, zip::method::xz};
    const zip::encryption AllEncryptions[] = {zip::encryption::none, zip::encryption::aes128, zip::encryption::aes192, zip::encryption::aes256};

    zip::options with(zip::method m, zip::encryption e, const char* password = "correct horse") {
        zip::options o;
        o.method = m;
        if (e != zip::encryption::none) {
            o.password = sgcl::crypto::secret_text(std::string_view(password));
            o.encryption = e;
        }
        return o;
    }

    // An archive of the entries, written by the writer with the options
    std::string archive_of(const std::map<std::string, std::string>& files, const zip::options& o) {
        io::buffer sink;
        zip::writer w(sink, o);
        for (const auto& [name, data] : files) {
            EXPECT_TRUE(w.add(string(name), bytes(data)));
        }
        EXPECT_TRUE(w.close());
        return std::string(reinterpret_cast<const char*>(sink.data().data()), sink.size());
    }

    // Every entry read back, by read() and by a reader a few bytes at a time
    std::map<std::string, std::string> read_all(const std::string& archive, const zip::options& o) {
        std::map<std::string, std::string> out;
        auto a = zip::archive::from(bytes(archive), o);
        EXPECT_TRUE(a) << (a ? "" : std::string(a.error().message().as_string_view()));
        if (!a) {
            return out;
        }
        for (const auto& e : a->entries()) {
            auto whole = a->read(e);
            EXPECT_TRUE(whole) << std::string(e.name.as_string_view()) << ": " << (whole ? "" : std::string(whole.error().message().as_string_view()));
            if (!whole) {
                continue;
            }
            auto r = a->reader(e);
            EXPECT_TRUE(r);
            std::string pieces;
            std::byte buf[7];
            for (;;) {
                auto n = r->read(sgcl::span<std::byte>(buf, sizeof buf));
                EXPECT_TRUE(n);
                if (!n || *n == 0) {
                    break;
                }
                pieces.append(reinterpret_cast<const char*>(buf), *n);
            }
            EXPECT_EQ(pieces, text(*whole)) << std::string(e.name.as_string_view());
            out[std::string(e.name.as_string_view())] = text(*whole);
        }
        return out;
    }

    std::map<std::string, std::string> sample_files() {
        return {{"empty", ""}, {"one", "x"}, {"block", payload(16, 1)}, {"block1", payload(17, 2)}, {"text.txt", payload(70000, 3)},
                {"random.bin", payload(40000, 4, true)}, {"dir/nested.txt", payload(1000, 5)}};
    }

    sgcl::expected<sgcl::vector<std::byte>, compress::error> read_one(const std::string& archive, const zip::options& o, const std::string& name) {
        auto a = zip::archive::from(bytes(archive), o);
        if (!a) {
            return sgcl::unexpected(a.error());
        }
        return a->read(string(name));
    }

    // The offset of the data of the first entry and its compressed size
    std::pair<size_t, size_t> first_data(const std::string& z) {
        auto le16 = [&](size_t at) { return size_t(uint8_t(z[at])) | size_t(uint8_t(z[at + 1])) << 8; };
        size_t at = 30 + le16(26) + le16(28);
        size_t central = z.find(std::string("PK\x01\x02", 4));
        size_t csize = size_t(uint8_t(z[central + 20])) | size_t(uint8_t(z[central + 21])) << 8 | size_t(uint8_t(z[central + 22])) << 16;
        return {at, csize};
    }
}

// Every method with every encryption, written and read back, the entries
// at the edges of an AES block and of the codecs' buffers
TEST(ZipMethods_Tests, EveryMethodAndEncryptionRoundTrips) {
    auto files = sample_files();
    for (auto m : AllMethods) {
        for (auto e : AllEncryptions) {
            auto o = with(m, e);
            auto z = archive_of(files, o);
            EXPECT_EQ(read_all(z, o), files) << unsigned(m) << " " << int(e);
            auto a = zip::archive::from(bytes(z), o);
            ASSERT_TRUE(a);
            for (const auto& entry : a->entries()) {
                // what the directory says: the method (an empty entry stored), the encryption
                EXPECT_EQ(entry.method, entry.size == 0 ? zip::method::store : m) << std::string(entry.name.as_string_view());
                EXPECT_EQ(entry.encryption, e) << std::string(entry.name.as_string_view());
                if (e != zip::encryption::none) {
                    EXPECT_EQ(entry.crc32, 0u);   // AE-2
                }
            }
        }
    }
}

// The levels: none, each method's own default; set, the tool's -N
TEST(ZipMethods_Tests, Levels) {
    std::map<std::string, std::string> files = {{"t", payload(300000, 9)}};
    for (auto m : {zip::method::deflate, zip::method::bzip2, zip::method::lzma, zip::method::zstd, zip::method::xz}) {
        auto o = with(m, zip::encryption::none);
        auto standard = archive_of(files, o);
        o.level = 1;
        auto fast = archive_of(files, o);
        o.level = 9;
        auto small = archive_of(files, o);
        EXPECT_EQ(read_all(fast, o), files);
        EXPECT_EQ(read_all(small, o), files);
        EXPECT_NE(first_data(fast).second, first_data(small).second) << unsigned(m);
        (void)standard;
    }
    // bzip2's block size is its level: "BZh1" after the local header
    auto o = with(zip::method::bzip2, zip::encryption::none);
    o.level = 1;
    auto z = archive_of(files, o);
    EXPECT_EQ(z.substr(first_data(z).first, 4), "BZh1");
    o.level = 0;   // bzip2 has no 0: its 1
    z = archive_of(files, o);
    EXPECT_EQ(z.substr(first_data(z).first, 4), "BZh1");
    o.level = std::nullopt;
    z = archive_of(files, o);
    EXPECT_EQ(z.substr(first_data(z).first, 4), "BZh9");
}

// Our archives tested and unpacked by 7-Zip (every method, every AES strength)
TEST(ZipMethods_Tests, OursReadBy7Zip) {
    if (!have("7zz")) {
        GTEST_SKIP() << "no 7zz";
    }
    auto files = sample_files();
    for (auto m : AllMethods) {
        for (auto e : AllEncryptions) {
            Scratch s;
            write_file(s / "a.zip", archive_of(files, with(m, e)));
            std::string what = std::to_string(unsigned(m)) + " " + std::to_string(int(e));
            ASSERT_EQ(run("7zz x -y -p'correct horse' -o" + q(s / "out") + " " + q(s / "a.zip")), 0) << what;
            for (const auto& [name, data] : files) {
                EXPECT_EQ(read_file(s / ("out/" + name)), data) << what << " " << name;
            }
        }
    }
}

// 7-Zip's archives read by us: its methods (Deflate64 and PPMd aside: the
// one read elsewhere, the other not read), AES-128, 192, 256 (AE-1 for
// its larger files, AE-2 for the small ones) and ZipCrypto, under each
// method it writes; a wrong password for each. (7-Zip deflates or stores
// the small entries its method does not shrink: the method is checked on
// the large one)
TEST(ZipMethods_Tests, SevenZipsArchivesRead) {
    if (!have("7zz")) {
        GTEST_SKIP() << "no 7zz";
    }
    Scratch s;
    auto files = sample_files();
    std::filesystem::create_directories(s / "src/dir");
    for (const auto& [name, data] : files) {
        write_file(s / ("src/" + name), data);
    }
    struct Case {
        const char* method;   // 7-Zip's -mm
        zip::method want;
    };
    for (const Case& c : {Case{"Copy", zip::method::store}, Case{"Deflate", zip::method::deflate}, Case{"BZip2", zip::method::bzip2},
                          Case{"LZMA", zip::method::lzma}, Case{"XZ", zip::method::xz}}) {
        for (std::string em : {"", "AES128", "AES192", "AES256", "ZipCrypto"}) {
            std::string name = std::string(c.method) + em + ".zip";
            std::string cmd = "cd " + q(s / "src") + " && 7zz a -tzip -mm=" + c.method + (em.empty() ? "" : " -p'correct horse' -mem=" + em) + " " + q(s / name) + " .";
            ASSERT_EQ(run(cmd), 0) << name;
            auto z = read_file(s / name);
            auto o = with(zip::method::store, em.empty() ? zip::encryption::none : zip::encryption::aes256);
            auto got = read_all(z, o);
            // 7-Zip lists the directory too
            got.erase("dir/");
            EXPECT_EQ(got, files) << name;
            auto a = zip::archive::from(bytes(z), o);
            ASSERT_TRUE(a);
            for (const auto& e : a->entries()) {
                if (e.is_directory()) {
                    continue;
                }
                auto want_enc = em.empty() ? zip::encryption::none : em == "AES128" ? zip::encryption::aes128 : em == "AES192" ? zip::encryption::aes192 : em == "AES256" ? zip::encryption::aes256 : zip::encryption::zip_crypto;
                EXPECT_EQ(e.encryption, want_enc) << name << " " << std::string(e.name.as_string_view());
                // 7-Zip keeps a small entry its method does not shrink deflated or stored
                if (e.name == "text.txt") {
                    EXPECT_EQ(e.method, c.want) << name;
                }
            }
            if (!em.empty()) {
                auto wrong = read_one(z, with(zip::method::store, zip::encryption::aes256, "wrong horse"), "text.txt");
                ASSERT_FALSE(wrong) << name;
                EXPECT_EQ(wrong.error().code(), compress::errc::wrong_password) << name << ": " << std::string_view(wrong.error().message());
                auto none = read_one(z, zip::options{}, "text.txt");
                ASSERT_FALSE(none) << name;
                EXPECT_EQ(none.error().code(), compress::errc::password_required) << name;
            }
        }
    }
}

// Info-ZIP's ZipCrypto, written to a file (the CRC's byte checks the
// password) and from a pipe (a data descriptor: the time's byte); Python
// reads the same archives
TEST(ZipMethods_Tests, InfoZipCryptoRead) {
    if (!have("zip")) {
        GTEST_SKIP() << "no zip";
    }
    Scratch s;
    std::string data = payload(50000, 11);
    write_file(s / "a.txt", data);
    ASSERT_EQ(run("cd " + q(s.dir) + " && zip -q -P secret file.zip a.txt"), 0);
    ASSERT_EQ(run("cd " + q(s.dir) + " && cat a.txt | zip -q -P secret pipe.zip -"), 0);
    for (std::string name : {"file.zip", "pipe.zip"}) {
        auto z = read_file(s / name);
        auto o = with(zip::method::store, zip::encryption::aes256, "secret");
        auto a = zip::archive::from(bytes(z), o);
        ASSERT_TRUE(a) << name;
        ASSERT_EQ(a->entries().size(), 1u);
        EXPECT_EQ(a->entries()[0].encryption, zip::encryption::zip_crypto);
        auto r = a->read(a->entries()[0]);
        ASSERT_TRUE(r) << name << ": " << std::string_view(r.error().message());
        EXPECT_EQ(text(*r), data) << name;
        auto wrong = zip::archive::from(bytes(z), with(zip::method::store, zip::encryption::aes256, "Secret"));
        ASSERT_TRUE(wrong);
        auto w = wrong->read(wrong->entries()[0]);
        ASSERT_FALSE(w) << name;
        // one byte checks the password: a wrong one passes it once in 256 and fails on the data
        EXPECT_TRUE(w.error().code() == compress::errc::wrong_password || w.error().code() == compress::errc::corrupt || w.error().code() == compress::errc::checksum) << name;
    }
    // what Python reads of them is what we read
    if (have("python3")) {
        ASSERT_EQ(run("cd " + q(s.dir) + " && python3 -c \"import zipfile; d=zipfile.ZipFile('file.zip').read('a.txt', pwd=b'secret'); open('py.txt','wb').write(d)\""), 0);
        EXPECT_EQ(read_file(s / "py.txt"), data);
    }
}

// ZipCrypto checks a password by one byte (APPNOTE 6.1.6): a wrong one
// passes it once in 256 and the entry fails on its data. Past the check
// byte the failure is errc::wrong_password, "wrong password, or corrupt
// data", at the entry's start, as the check byte reports it (DESIGN 741);
// the check byte alone says "wrong password". The archive is Info-ZIP's
// (zip 3.0: zip -X -P 'correct horse' -0 zc.zip stored.txt; zip -X -P
// 'correct horse' -9 zc.zip deflated.txt), its bytes as written; "fum" is
// a wrong password whose check byte is the CRC's high byte of both entries,
// found by a loop over the passwords of up to four letters against the two
// 12-byte headers. The test shows the collision itself first, so that a
// changed fixture cannot pass through the check byte.
TEST(ZipMethods_Tests, ZipCryptoWrongPasswordPastTheCheckByte) {
    static const uint8_t archive[] = {
        0x50, 0x4b, 0x03, 0x04, 0x0a, 0x00, 0x09, 0x00, 0x00, 0x00, 0x46, 0x0b, 0x56, 0x5d, 0xa9, 0x03,
        0x09, 0x53, 0x34, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x73, 0x74,
        0x6f, 0x72, 0x65, 0x64, 0x2e, 0x74, 0x78, 0x74, 0xab, 0xed, 0xb9, 0x5e, 0x98, 0x96, 0x79, 0xb1,
        0x7b, 0xb1, 0xce, 0xe9, 0x03, 0xab, 0xd7, 0x8b, 0x6d, 0xbe, 0xd2, 0x11, 0x4b, 0x31, 0x80, 0x87,
        0xe0, 0xe0, 0x38, 0x21, 0x88, 0x47, 0x36, 0xc8, 0xe3, 0xab, 0x0d, 0x2c, 0xa8, 0xef, 0x32, 0x9c,
        0x61, 0x4b, 0x5f, 0x77, 0x07, 0xd7, 0x2e, 0x4f, 0xb3, 0xe0, 0xd1, 0x94, 0x50, 0x4b, 0x07, 0x08,
        0xa9, 0x03, 0x09, 0x53, 0x34, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x50, 0x4b, 0x03, 0x04,
        0x14, 0x00, 0x0b, 0x00, 0x08, 0x00, 0x46, 0x0b, 0x56, 0x5d, 0x47, 0xb3, 0xa6, 0x4c, 0x78, 0x00,
        0x00, 0x00, 0x7a, 0x03, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x64, 0x65, 0x66, 0x6c, 0x61, 0x74,
        0x65, 0x64, 0x2e, 0x74, 0x78, 0x74, 0x2e, 0xf8, 0xd9, 0xe2, 0x44, 0x73, 0xb5, 0x96, 0xf3, 0x8d,
        0x98, 0xee, 0x89, 0x28, 0xc3, 0x74, 0x38, 0x71, 0xf9, 0x7c, 0x10, 0xe9, 0xc2, 0x34, 0x2c, 0xbd,
        0x4c, 0x5b, 0x5d, 0x52, 0xcb, 0xaa, 0xbe, 0xf8, 0x07, 0x85, 0x95, 0x94, 0x83, 0xf4, 0xc5, 0x02,
        0x80, 0x5a, 0x5c, 0x80, 0xc8, 0x85, 0x79, 0x88, 0xac, 0x1f, 0x81, 0x06, 0x04, 0x81, 0x06, 0x7c,
        0x03, 0x4d, 0xe1, 0xf6, 0x7c, 0xb0, 0xc0, 0xf7, 0xb7, 0xaf, 0xc5, 0x29, 0xe6, 0x16, 0x46, 0x94,
        0x2d, 0x71, 0x00, 0xae, 0x87, 0xdb, 0x26, 0xba, 0x7c, 0x9e, 0xbb, 0x67, 0x7b, 0x77, 0xef, 0xa5,
        0x81, 0x30, 0xc7, 0xfc, 0x88, 0x40, 0x9d, 0xcc, 0x28, 0x6d, 0x66, 0x37, 0xfe, 0xf5, 0xcb, 0x81,
        0x3d, 0x0a, 0xb1, 0x57, 0xd3, 0x51, 0x42, 0xae, 0xf7, 0x7f, 0xbf, 0xcf, 0x34, 0xde, 0x50, 0x4b,
        0x07, 0x08, 0x47, 0xb3, 0xa6, 0x4c, 0x78, 0x00, 0x00, 0x00, 0x7a, 0x03, 0x00, 0x00, 0x50, 0x4b,
        0x01, 0x02, 0x1e, 0x03, 0x0a, 0x00, 0x09, 0x00, 0x00, 0x00, 0x46, 0x0b, 0x56, 0x5d, 0xa9, 0x03,
        0x09, 0x53, 0x34, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x0a, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa4, 0x81, 0x00, 0x00, 0x00, 0x00, 0x73, 0x74, 0x6f, 0x72,
        0x65, 0x64, 0x2e, 0x74, 0x78, 0x74, 0x50, 0x4b, 0x01, 0x02, 0x1e, 0x03, 0x14, 0x00, 0x0b, 0x00,
        0x08, 0x00, 0x46, 0x0b, 0x56, 0x5d, 0x47, 0xb3, 0xa6, 0x4c, 0x78, 0x00, 0x00, 0x00, 0x7a, 0x03,
        0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xa4, 0x81,
        0x6c, 0x00, 0x00, 0x00, 0x64, 0x65, 0x66, 0x6c, 0x61, 0x74, 0x65, 0x64, 0x2e, 0x74, 0x78, 0x74,
        0x50, 0x4b, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00, 0x72, 0x00, 0x00, 0x00,
        0x1e, 0x01, 0x00, 0x00, 0x00, 0x00,
    };
    std::string z(reinterpret_cast<const char*>(archive), sizeof archive);
    const std::map<std::string, std::string> files = {{"stored.txt", "stored entry, ZipCrypto, one check byte\n"}, {"deflated.txt", [] {
        std::string t;
        for (int i : sgcl::range(12)) {
            t += "line " + std::to_string(i) + " of the deflated entry: the quick brown fox jumps over the lazy dog\n";
        }
        return t;
    }()}};
    EXPECT_EQ(read_all(z, with(zip::method::store, zip::encryption::aes256)), files);
    auto le16 = [&](size_t at) { return size_t(uint8_t(z[at])) | size_t(uint8_t(z[at + 1])) << 8; };
    auto o = with(zip::method::store, zip::encryption::aes256, "fum");
    auto a = zip::archive::from(bytes(z), o);
    ASSERT_TRUE(a);
    ASSERT_EQ(a->entries().size(), 2u);
    for (const auto& e : a->entries()) {
        SCOPED_TRACE(std::string(e.name.as_string_view()));
        EXPECT_EQ(e.encryption, zip::encryption::zip_crypto);
        EXPECT_EQ(e.method, e.name == "stored.txt" ? zip::method::store : zip::method::deflate);
        // the collision: the entry's 12-byte header decrypted under "fum" ends in the CRC's high byte
        const size_t start = size_t(e.offset) + 30 + le16(size_t(e.offset) + 26) + le16(size_t(e.offset) + 28);
        uint8_t header[compress::detail::ZipCrypto::HeaderSize];
        std::memcpy(header, z.data() + start, sizeof header);
        const std::string fum = "fum";
        compress::detail::ZipPassword password{sgcl::crypto::secret_text(fum)};
        compress::detail::ZipCrypto zc(password);
        zc.open(header, sizeof header);
        ASSERT_EQ(header[sizeof header - 1], uint8_t(e.crc32 >> 24));
        // the whole read, the stream and the task: wrong_password at the entry's start
        auto r = a->read(e);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), compress::errc::wrong_password);
        EXPECT_EQ(r.error().offset(), start);
        EXPECT_EQ(std::string(r.error().message().as_string_view()), "offset " + std::to_string(start) + ": zip: entry " + std::string(e.name.as_string_view()) + ": wrong password, or corrupt data");
        auto s = a->reader(e);
        ASSERT_TRUE(s);
        std::byte buf[64];
        sgcl::expected<size_t, io::error> n;
        do {
            n = s->read(sgcl::span<std::byte>(buf, sizeof buf));
        } while (n && *n != 0);
        ASSERT_FALSE(n);
        EXPECT_EQ(n.error().code(), sgcl::error_code(compress::errc::wrong_password));
        auto t = sgcl::async::spawn(a->async_read(e)).wait();
        ASSERT_FALSE(t);
        EXPECT_EQ(t.error(), r.error());
    }
    // the check byte itself: "wrong password" alone
    auto wrong = read_one(z, with(zip::method::store, zip::encryption::aes256, "wrong horse"), "stored.txt");
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), compress::errc::wrong_password);
    EXPECT_EQ(std::string(wrong.error().message().as_string_view()), "offset 40: zip: entry stored.txt: wrong password");
}

// Python's zipfile both ways: bzip2, LZMA and zstd (3.14), and ours read by it
TEST(ZipMethods_Tests, PythonBothWays) {
    if (!have("python3")) {
        GTEST_SKIP() << "no python3";
    }
    Scratch s;
    std::string data = payload(80000, 13);
    write_file(s / "a.txt", data);
    std::string py = "import zipfile,sys\n"
                     "kinds={'stored':zipfile.ZIP_STORED,'deflate':zipfile.ZIP_DEFLATED,'bzip2':zipfile.ZIP_BZIP2,'lzma':zipfile.ZIP_LZMA}\n"
                     "if hasattr(zipfile,'ZIP_ZSTANDARD'): kinds['zstd']=zipfile.ZIP_ZSTANDARD\n"
                     "for k,v in kinds.items():\n"
                     "    with zipfile.ZipFile('py_'+k+'.zip','w',v) as z: z.write('a.txt'); z.writestr('empty','')\n"
                     "print(' '.join(kinds))\n";
    write_file(s / "make.py", py);
    ASSERT_EQ(run("cd " + q(s.dir) + " && python3 make.py > kinds.txt"), 0);
    std::stringstream kinds(read_file(s / "kinds.txt"));
    std::string k;
    int count = 0;
    while (kinds >> k) {
        auto got = read_all(read_file(s / ("py_" + k + ".zip")), {});
        EXPECT_EQ(got["a.txt"], data) << k;
        EXPECT_EQ(got["empty"], "") << k;
        ++count;
    }
    EXPECT_GE(count, 4);
    // ours, read by Python (no AES: zipfile has none)
    for (auto m : {zip::method::store, zip::method::deflate, zip::method::bzip2, zip::method::lzma, zip::method::zstd}) {
        write_file(s / "ours.zip", archive_of({{"a.txt", data}, {"empty", ""}}, with(m, zip::encryption::none)));
        std::string check = "import zipfile; z=zipfile.ZipFile('ours.zip'); assert z.read('a.txt')==open('a.txt','rb').read(); assert z.read('empty')==b''; z.testzip()";
        if (m == zip::method::zstd) {
            check = "import zipfile\nif hasattr(zipfile,'ZIP_ZSTANDARD'):\n    z=zipfile.ZipFile('ours.zip'); assert z.read('a.txt')==open('a.txt','rb').read()";
        }
        write_file(s / "check.py", check);
        EXPECT_EQ(run("cd " + q(s.dir) + " && python3 check.py"), 0) << unsigned(m);
    }
}

// The password: none, wrong (found by the two check bytes before any
// data), the right one; the authentication code after the data
TEST(ZipMethods_Tests, AesPasswordAndCode) {
    std::string data = payload(5000, 17);
    for (auto m : {zip::method::store, zip::method::deflate, zip::method::zstd}) {
        auto z = archive_of({{"a", data}}, with(m, zip::encryption::aes256));
        auto none = read_one(z, {}, "a");
        ASSERT_FALSE(none);
        EXPECT_EQ(none.error().code(), compress::errc::password_required);
        EXPECT_EQ(std::string_view(none.error().message()).find("a: encrypted, no password given") != std::string_view::npos, true);
        auto wrong = read_one(z, with(m, zip::encryption::aes256, "correct horsf"), "a");
        ASSERT_FALSE(wrong);
        EXPECT_EQ(wrong.error().code(), compress::errc::wrong_password);
        auto empty_password = read_one(z, with(m, zip::encryption::aes256, ""), "a");
        ASSERT_FALSE(empty_password);
        EXPECT_EQ(empty_password.error().code(), compress::errc::wrong_password);
        auto [at, csize] = first_data(z);
        // a byte of the encrypted data changed: the code finds it
        auto bad = z;
        bad[at + 18 + (csize - 28) / 2] ^= 1;
        auto b = read_one(bad, with(m, zip::encryption::aes256), "a");
        ASSERT_FALSE(b) << unsigned(m);
        if (m == zip::method::store) {
            EXPECT_EQ(b.error().code(), compress::errc::checksum);
            EXPECT_NE(std::string_view(b.error().message()).find("authentication code mismatch"), std::string_view::npos);
        }
        // the code itself changed
        auto code = z;
        code[at + csize - 1] ^= 0x80;
        auto c = read_one(code, with(m, zip::encryption::aes256), "a");
        ASSERT_FALSE(c) << unsigned(m);
        EXPECT_EQ(c.error().code(), compress::errc::checksum);
        // the salt changed: the keys are others, the check fails (or, once in 65536, the code)
        auto salt = z;
        salt[at] ^= 1;
        auto sa = read_one(salt, with(m, zip::encryption::aes256), "a");
        ASSERT_FALSE(sa);
        EXPECT_TRUE(sa.error().code() == compress::errc::wrong_password || sa.error().code() == compress::errc::checksum);
    }
}

// AE-1: the CRC kept and checked as well (7-Zip writes it for files past
// 20 bytes); here our AE-2 made AE-1 by hand, the CRC put back
TEST(ZipMethods_Tests, AeOneChecksTheCrc) {
    std::string data = payload(3000, 19);
    auto z = archive_of({{"a", data}}, with(zip::method::deflate, zip::encryption::aes128));
    uint32_t crc = uint32_t(crc32(0, reinterpret_cast<const Bytef*>(data.data()), uInt(data.size())));
    auto set = [&](std::string& s, uint32_t value) {
        size_t central = s.find(std::string("PK\x01\x02", 4));
        for (int i = 0; i < 4; ++i) {
            s[central + 16 + i] = char(value >> (8 * i));
        }
        // the 0x9901 field's version 2 -> 1, in both headers
        for (size_t at = 0; (at = s.find(std::string("\x01\x99\x07\x00\x02\x00", 6), at)) != std::string::npos; at += 6) {
            s[at + 4] = 1;
        }
    };
    auto good = z;
    set(good, crc);
    auto r = read_one(good, with(zip::method::deflate, zip::encryption::aes128), "a");
    ASSERT_TRUE(r) << std::string_view(r.error().message());
    EXPECT_EQ(text(*r), data);
    auto bad = z;
    set(bad, crc ^ 1);
    auto b = read_one(bad, with(zip::method::deflate, zip::encryption::aes128), "a");
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().code(), compress::errc::checksum);
}

// What the reader refuses: strong encryption, an AES field it cannot read,
// an encrypted entry shorter than its header, the flag that differs
// between the two headers; and what the writer refuses
TEST(ZipMethods_Tests, Refusals) {
    auto z = archive_of({{"a", "data data data"}}, with(zip::method::store, zip::encryption::aes256));
    // the strength 7 (no such): not read
    auto strength = z;
    for (size_t at = 0; (at = strength.find(std::string("\x01\x99\x07\x00\x02\x00" "AE", 8), at)) != std::string::npos; at += 8) {
        strength[at + 8] = 7;
    }
    auto sa = zip::archive::from(bytes(strength), with(zip::method::store, zip::encryption::aes256));
    ASSERT_TRUE(sa);
    EXPECT_EQ(sa->entries()[0].encryption, zip::encryption::other);
    auto sr = sa->read(sa->entries()[0]);
    ASSERT_FALSE(sr);
    EXPECT_EQ(sr.error().code(), compress::errc::unsupported);
    // strong encryption (bit 6) in both headers
    auto strong = z;
    strong[6] |= 0x40;
    size_t central = strong.find(std::string("PK\x01\x02", 4));
    strong[central + 8] |= 0x40;
    auto st = zip::archive::from(bytes(strong), with(zip::method::store, zip::encryption::aes256));
    ASSERT_TRUE(st);
    EXPECT_EQ(st->entries()[0].encryption, zip::encryption::other);
    auto str = st->read(st->entries()[0]);
    ASSERT_FALSE(str);
    EXPECT_EQ(str.error().code(), compress::errc::unsupported);
    // the encryption flag off in the local header only
    auto flag = z;
    flag[6] &= ~1;
    auto fr = read_one(flag, with(zip::method::store, zip::encryption::aes256), "a");
    ASSERT_FALSE(fr);
    EXPECT_EQ(fr.error().code(), compress::errc::corrupt);
    // the writer: ZipCrypto, none and other are not written; nor deflate64
    for (auto e : {zip::encryption::zip_crypto, zip::encryption::none, zip::encryption::other}) {
        io::buffer sink;
        auto o = with(zip::method::deflate, zip::encryption::aes256);
        o.encryption = e;
        zip::writer w(sink, o);
        auto r = w.add("a", bytes("x"));
        ASSERT_FALSE(r) << int(e);
        EXPECT_EQ(r.error().code(), e == zip::encryption::zip_crypto ? compress::errc::unsupported : compress::errc::invalid_argument);
        EXPECT_FALSE(w.close());
    }
    io::buffer sink;
    zip::writer w(sink, with(zip::method::deflate64, zip::encryption::none));
    auto d64 = w.add("a", bytes("x"));
    ASSERT_FALSE(d64);
    EXPECT_EQ(d64.error().code(), compress::errc::unsupported);
    EXPECT_EQ(std::string_view(d64.error().message()), "zip: deflate64 is read, not written");
}

// Cut short: in the salt, in the data, in the code
TEST(ZipMethods_Tests, CutEntries) {
    std::string data = payload(4000, 23);
    for (auto e : {zip::encryption::none, zip::encryption::aes256}) {
        for (auto m : AllMethods) {
            auto z = archive_of({{"a", data}}, with(m, e));
            auto [at, csize] = first_data(z);
            for (size_t keep : {size_t(3), csize / 2, csize - 3}) {
                // the compressed size made smaller in the central record: the entry ends early
                auto cut = z;
                size_t central = cut.find(std::string("PK\x01\x02", 4));
                uint32_t k = uint32_t(keep);
                for (int i = 0; i < 4; ++i) {
                    cut[central + 20 + i] = char(k >> (8 * i));
                }
                auto r = read_one(cut, with(m, e), "a");
                EXPECT_FALSE(r) << unsigned(m) << " " << int(e) << " " << keep;
            }
        }
    }
}

// The options' password is copied: the caller's bytes changed or gone
// after the open, the writer's making, and the async calls
TEST(ZipMethods_Tests, ThePasswordIsCopied) {
    std::string data = payload(2000, 29);
    std::string z;
    {
        std::string pw = "sesame";
        io::buffer sink;
        zip::options o = with(zip::method::deflate, zip::encryption::aes192, pw.c_str());
        zip::writer w(sink, o);
        pw.assign(pw.size(), 'x');
        ASSERT_TRUE(w.add("a", bytes(data)));
        ASSERT_TRUE(w.close());
        z = std::string(reinterpret_cast<const char*>(sink.data().data()), sink.size());
    }
    std::string pw = "sesame";
    auto a = zip::archive::from(bytes(z), with(zip::method::store, zip::encryption::aes256, pw.c_str()));
    pw.assign(pw.size(), 'x');
    ASSERT_TRUE(a);
    auto r = a->read(string("a"));
    ASSERT_TRUE(r);
    EXPECT_EQ(text(*r), data);
    // the async forms: the bytes gone before the task runs
    Scratch s;
    std::filesystem::create_directories(s / "src");
    write_file(s / "src/a.txt", data);
    auto made = [&] {
        std::string temp = "open sesame";
        auto t = zip::async_create(string(s / "src"), string(s / "t.zip"), with(zip::method::xz, zip::encryption::aes256, temp.c_str()));
        temp.assign(temp.size(), '?');
        return t;
    }();
    auto c = sgcl::async::spawn(std::move(made)).wait();
    ASSERT_TRUE(c) << std::string_view(c.error().message());
    auto unpacked = [&] {
        std::string temp = "open sesame";
        auto t = zip::async_extract(string(s / "t.zip"), string(s / "out"), with(zip::method::store, zip::encryption::aes256, temp.c_str()));
        temp.assign(temp.size(), '?');
        return t;
    }();
    auto x = sgcl::async::spawn(std::move(unpacked)).wait();
    ASSERT_TRUE(x) << std::string_view(x.error().message());
    EXPECT_EQ(read_file(s / "out/a.txt"), data);
    auto opened = [&] {
        std::string temp = "open sesame";
        auto t = zip::archive::async_open(string(s / "t.zip"), with(zip::method::store, zip::encryption::aes256, temp.c_str()));
        temp.assign(temp.size(), '?');
        return t;
    }();
    auto ao = sgcl::async::spawn(std::move(opened)).wait();
    ASSERT_TRUE(ao);
    auto ar = sgcl::async::spawn(ao->async_read(*ao->find(string("a.txt")))).wait();
    ASSERT_TRUE(ar) << std::string_view(ar.error().message());
    EXPECT_EQ(text(*ar), data);
    ASSERT_TRUE(ao->close());
}

// extract and create with a password and a method; without the password,
// extract writes nothing
TEST(ZipMethods_Tests, ExtractAndCreate) {
    Scratch s;
    std::filesystem::create_directories(s / "src/sub");
    write_file(s / "src/a.txt", payload(9000, 31));
    write_file(s / "src/sub/b.bin", payload(3000, 37, true));
    write_file(s / "src/empty", "");
    for (auto m : AllMethods) {
        std::string z = s / ("t" + std::to_string(unsigned(m)) + ".zip");
        ASSERT_TRUE(zip::create(string(s / "src"), string(z), with(m, zip::encryption::aes256))) << unsigned(m);
        auto none = zip::extract(string(z), string(s / "none"));
        ASSERT_FALSE(none);
        EXPECT_EQ(none.error().code(), compress::errc::password_required);
        EXPECT_FALSE(std::filesystem::exists(s / "none"));
        std::string out = s / ("out" + std::to_string(unsigned(m)));
        auto r = zip::extract(string(z), string(out), with(m, zip::encryption::aes256));
        ASSERT_TRUE(r) << unsigned(m) << ": " << std::string_view(r.error().message());
        EXPECT_EQ(read_file(out + "/a.txt"), read_file(s / "src/a.txt"));
        EXPECT_EQ(read_file(out + "/sub/b.bin"), read_file(s / "src/sub/b.bin"));
        EXPECT_TRUE(std::filesystem::exists(out + "/empty"));
        auto wrong = zip::extract(string(z), string(s / "wrong"), with(m, zip::encryption::aes256, "nope"));
        ASSERT_FALSE(wrong);
        EXPECT_EQ(wrong.error().code(), compress::errc::wrong_password);
    }
}

// A task's reads of an archive in a file: the local header, the salt and
// the code read on the pool into managed memory
TEST(ZipMethods_Tests, AsyncReadsOfAFile) {
    Scratch s;
    std::string data = payload(200000, 41);
    for (auto m : AllMethods) {
        write_file(s / "a.zip", archive_of({{"a", data}}, with(m, zip::encryption::aes128)));
        auto task = [&]() -> sgcl::async::task<std::string> {
            auto a = co_await zip::archive::async_open(string(s / "a.zip"), with(m, zip::encryption::aes128));
            if (!a) {
                co_return "open: " + std::string(a.error().message().as_string_view());
            }
            auto r = a->reader(string("a"));
            std::string got;
            sgcl::vector<std::byte> buf(1000);
            for (;;) {
                auto n = co_await r->async_read(buf.as_slice());
                if (!n) {
                    co_return "read: " + std::string(n.error().message().as_string_view());
                }
                if (*n == 0) {
                    break;
                }
                got.append(reinterpret_cast<const char*>(buf.data()), *n);
            }
            (void)a->close();
            co_return got;
        };
        EXPECT_EQ(sgcl::async::spawn(task()).wait(), data) << unsigned(m);
    }
}

// The keystream of WinZip's counter mode: the AES instructions' eight
// blocks at a time, the portable cipher, and a block at a time through
// crypto::aes from the definition (the counter from 1, little-endian),
// the same bytes at every length and every split of the data
TEST(ZipMethods_Tests, CounterModeOnBothPaths) {
    const char* pw = "correct horse";
    compress::detail::ZipPassword password{sgcl::crypto::secret_text(std::string_view(pw))};
    for (uint8_t strength : {uint8_t(1), uint8_t(2), uint8_t(3)}) {
        uint8_t salt[16];
        for (int i = 0; i < 16; ++i) {
            salt[i] = uint8_t(i * 7 + strength);
        }
        uint8_t check_fast[2], check_portable[2];
        compress::detail::ZipAes fast(password, salt, strength, check_fast);
        compress::detail::ZipAes portable(password, salt, strength, check_portable, true);
        EXPECT_EQ(std::memcmp(check_fast, check_portable, 2), 0);
        // the reference: the keys by PBKDF2 from crypto, AES a block at a time
        const size_t k = compress::detail::aes_key_size(strength);
        auto keys = sgcl::crypto::pbkdf2<sgcl::crypto::sha1>::derive(password.bytes(), sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(salt), k / 2), 1000, 2 * k + 2);
        auto key_bytes = keys.as_span();
        sgcl::crypto::aes aes(key_bytes.first(k));
        EXPECT_EQ(uint8_t(key_bytes[2 * k]), check_fast[0]);
        EXPECT_EQ(uint8_t(key_bytes[2 * k + 1]), check_fast[1]);
        std::string data = payload(5000, strength);
        std::string want = data;
        for (size_t b = 0; b * 16 < want.size(); ++b) {
            sgcl::array<std::byte, 16> counter{};
            for (int i = 0; i < 8; ++i) {
                counter[size_t(i)] = std::byte(uint8_t((b + 1) >> (8 * i)));
            }
            auto s = aes.encrypt_block(counter);
            for (size_t i = 0; i < 16 && b * 16 + i < want.size(); ++i) {
                want[b * 16 + i] = char(uint8_t(want[b * 16 + i]) ^ uint8_t(s[i]));
            }
        }
        // the data sealed in pieces of 1, 15, 16, 17 and 300 bytes in turn
        std::string a = data, p = data;
        size_t sizes[] = {1, 15, 16, 17, 300};
        for (size_t at = 0, i = 0; at < data.size(); ++i) {
            size_t n = std::min(sizes[i % 5], data.size() - at);
            fast.seal(reinterpret_cast<uint8_t*>(a.data()) + at, n);
            portable.seal(reinterpret_cast<uint8_t*>(p.data()) + at, n);
            at += n;
        }
        EXPECT_EQ(a, want) << int(strength);
        EXPECT_EQ(p, want) << int(strength);
        uint8_t ca[10], cp[10];
        fast.code(ca);
        portable.code(cp);
        EXPECT_EQ(std::memcmp(ca, cp, 10), 0);
        auto mac = sgcl::crypto::hmac<sgcl::crypto::sha1>::of(bytes(want), key_bytes.subspan(k, k));
        EXPECT_EQ(std::memcmp(ca, mac.data(), 10), 0);
    }
}

// The writer's copy of the password is let go when its work ends (RULES
// 3.17, DESIGN 766): at close() and async_close(), zeroed then and not when
// the collector sweeps the writer's state; the archive written reads back
// with the password, and a writer without one holds none
TEST(ZipMethods_Tests, AWritersPasswordLetGoAtClose) {
    using Access = compress::zip::detail::WriterAccess;
    for (bool task : {false, true}) {
        SCOPED_TRACE(task);
        io::buffer sink;
        zip::writer w(sink, zip::options{.password = "correct horse"});
        EXPECT_TRUE(Access::holds_password(w));
        const std::string data = "secret data";
        ASSERT_TRUE(w.add(string("a.txt"), bytes(data)));
        EXPECT_TRUE(Access::holds_password(w));
        if (task) {
            ASSERT_TRUE(sgcl::async::spawn(w.async_close()).wait());
        } else {
            ASSERT_TRUE(w.close());
        }
        EXPECT_FALSE(Access::holds_password(w));
        auto a = zip::archive::from(sink.data(), zip::options{.password = "correct horse"});
        ASSERT_TRUE(a) << a.error().message();
        auto r = a->read(string("a.txt"));
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(r->data()), r->size()), data);
    }
    io::buffer sink;
    zip::writer plain(sink, zip::options{});
    EXPECT_FALSE(Access::holds_password(plain));
}

// An archive's copy of the password let go at close() (RULES 3.17), of an
// archive in memory, of a file the caller gave and of a path: the copy
// shared by the archive's copies, held from the open, cleared by close();
// an encrypted entry read after it answers the closed error, as the read of
// a closed file does, a plain entry of bytes in memory is still read
TEST(ZipMethods_Tests, AnArchivesPasswordLetGoAtClose) {
    using Access = compress::zip::detail::ArchiveAccess;
    io::buffer sink;
    {
        zip::writer w(sink, zip::options{.password = "correct horse"});
        ASSERT_TRUE(w.add(string("a.txt"), bytes("secret data")));
        ASSERT_TRUE(w.add(string("d/"), bytes("")));
        ASSERT_TRUE(w.close());
    }
    Scratch s;
    const std::string path = s.dir + "/a.zip";
    write_file(path, std::string(reinterpret_cast<const char*>(sink.data().data()), sink.data().size()));
    auto file = io::open(string(path));
    ASSERT_TRUE(file) << file.error().message();
    for (int source : {0, 1, 2}) {
        SCOPED_TRACE(source);
        const zip::options o{.password = "correct horse"};
        auto a = source == 0 ? zip::archive::from(sink.data(), o) : source == 1 ? zip::archive::open(*file, o) : zip::archive::open(string(path), o);
        ASSERT_TRUE(a) << a.error().message();
        const zip::archive copy = *a;
        EXPECT_TRUE(Access::holds_password(copy));
        auto r = a->read(string("a.txt"));
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(r->data()), r->size()), "secret data");
        EXPECT_TRUE(Access::holds_password(copy));
        ASSERT_TRUE(a->close());
        EXPECT_FALSE(Access::holds_password(copy));
        auto after = copy.read(string("a.txt"));
        ASSERT_FALSE(after);
        EXPECT_EQ(after.error().code(), compress::errc::io) << after.error().message();
        ASSERT_TRUE(after.error().io_error());
        EXPECT_EQ(after.error().io_error()->code(), sgcl::error_code(io::errc::closed));
        // a directory's entry: nothing decrypted, read as before (the bytes
        // in memory, the caller's file still open; the path's file closed)
        auto plain = copy.read(string("d/"));
        EXPECT_EQ(bool(plain), source != 2);
        ASSERT_TRUE(a->close());   // a second close: nothing more to let go
        EXPECT_FALSE(Access::holds_password(copy));
    }
    // an archive with no password: nothing held, close() as before
    auto none = zip::archive::from(sink.data());
    ASSERT_TRUE(none);
    EXPECT_FALSE(Access::holds_password(*none));
    ASSERT_TRUE(none->close());
    EXPECT_FALSE(Access::holds_password(*none));
    (void)file->close();
}

// The password of zip::async_create and zip::async_extract let go when the
// call on the pool returns (RULES 3.17), not when the collector sweeps the
// job that ran it (a managed object that keeps its closure): with the
// collector parked, so that no sweep runs, the count of ZipPassword objects
// that still hold their password is back at its start once each task is
// done, on success and on an error (a wrong password, a directory that is
// not there); the archive zip_extract opens on the pool is closed by it,
// which clears that copy too
TEST(ZipMethods_Tests, AnAsyncCallsPasswordLetGoWhenTheCallReturns) {
    const std::atomic<long>& live = compress::detail::zip_passwords_live;
    Scratch s;
    std::filesystem::create_directories(s.dir + "/tree/sub");
    write_file(s.dir + "/tree/a.txt", std::string(5000, 'a'));
    write_file(s.dir + "/tree/sub/b.txt", std::string(300, 'b'));
    const string tree(s.dir + "/tree"), zipped(s.dir + "/t.zip");
    {
        sgcl::collector::stepper parked(true);
        parked.advance_to(sgcl::collector::stepper::phase::start);
        const long start = live.load();
        auto c = sgcl::async::spawn(zip::async_create(tree, zipped, zip::options{.password = "correct horse"}));
        auto cr = c.wait();
        EXPECT_TRUE(cr) << cr.error().message();
        EXPECT_EQ(live.load(), start) << "async_create";
        auto x = sgcl::async::spawn(zip::async_extract(zipped, string(s.dir + "/out"), zip::options{.password = "correct horse"}));
        auto xr = x.wait();
        EXPECT_TRUE(xr) << xr.error().message();
        EXPECT_EQ(live.load(), start) << "async_extract";
        auto w = sgcl::async::spawn(zip::async_extract(zipped, string(s.dir + "/out2"), zip::options{.password = "wrong"}));
        auto wr = w.wait();
        ASSERT_FALSE(wr);
        EXPECT_EQ(wr.error().code(), compress::errc::wrong_password) << wr.error().message();
        EXPECT_EQ(live.load(), start) << "async_extract, a wrong password";
        auto m = sgcl::async::spawn(zip::async_create(string(s.dir + "/none"), string(s.dir + "/n.zip"), zip::options{.password = "correct horse"}));
        auto mr = m.wait();
        EXPECT_FALSE(mr);
        EXPECT_EQ(live.load(), start) << "async_create, no directory";
        parked.finish_cycle();
        parked.finish_cycle();
    }
    EXPECT_EQ(std::filesystem::file_size(s.dir + "/out/sub/b.txt"), 300u);
}
