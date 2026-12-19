//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The office module review's defects (DESIGN 1012), each with the shape of
// the reviewer's probe:
//   C1  one answer after a decryption nothing authenticated: an ODF entry's
//       padding byte (p3, p7), blocks appended after its stream, OOXML's
//       standard encryption and agile without dataIntegrity;
//   C2  decrypt_package's pass-through entry within the bound of every part (p4);
//   C3  arrow_column::to_json's parts bounded by the bytes its batch holds (p6);
//   D1  every operation of an empty office handle a std::logic_error at the
//       call, a moved-from handle the same handle (p1);
//   D2  sheet::read_all's cells bounded by the bytes of the sheet's part (p5).
// office::detail's part_bound and inflate_exact at their limits:
// module_review_detail.cpp (white box).
#include <tests/office/common.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/encoding/compound_file.h>
#include <tests/common/memory_meter.h>

#include <cstring>
#include <functional>
#include <set>
#include <sys/stat.h>
#include <stdexcept>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    const std::string Pw = "Password1234_";

    sgcl::crypto::secret_text pw(const std::string& s) {
        return sgcl::crypto::secret_text(std::string_view(s));
    }

    std::string str(const sgcl::vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    // A workbook of `rows` rows of numbers no deflate shortens much (the
    // sheet's part well past ODF's checksum of 1 KiB), written as asked
    std::string book(office::workbook_format f, size_t rows, const sgcl::optional<std::string>& password, uint32_t spin = 1000) {
        sgcl::io::buffer out;
        {
            office::workbook_write_options o{.format = f};
            if (password) {
                o.password = pw(*password);
                o.spin_count = spin;
            }
            auto w = office::workbook_writer::create(sgcl::io::writer(out), o);
            EXPECT_TRUE(w);
            EXPECT_TRUE(w->add_sheet("Data"));
            uint32_t x = 2463534242u;
            for (size_t i = 0; i < rows; ++i) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                EXPECT_TRUE(w->write_row({int64_t(i), double(x % 100000) / 7.0, sgcl::string("r" + std::to_string(x))}));
            }
            EXPECT_TRUE(w->close());
        }
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // A zip's entries as they are stored (an encrypted ODF entry's
    // ciphertext; the others' plain bytes)
    std::vector<std::pair<std::string, std::string>> entries(const std::string& file) {
        auto z = sgcl::compress::zip::archive::from(bytes(file));
        EXPECT_TRUE(z);
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& e : z->entries()) {
            out.emplace_back(std::string(e.name.as_string_view()), str(*z->read(e)));
        }
        return out;
    }

    std::string with_entry(const std::string& file, const std::string& name, const std::string& data) {
        auto parts = entries(file);
        for (auto& [n, d] : parts) {
            if (n == name) {
                d = data;
            }
        }
        return package(parts, true);
    }

    // What a call answers: "ok", or the reason and the message
    struct Answer {
        bool ok = false;
        office::error::reason why{};
        std::string message;

        std::string text() const {
            return ok ? "ok" : std::to_string(int(why)) + " " + message;
        }
    };

    Answer of(const office::error& e) {
        return Answer{false, e.why(), std::string(e.message().as_string_view())};
    }

    Answer decrypted(const std::string& file) {
        auto d = office::decrypt_package(bytes(file), pw(Pw));
        return d ? Answer{true} : of(d.error());
    }

    // The workbook opened and read whole: every sheet's rows, read_all, the
    // properties, the merges
    Answer read_whole(const sgcl::expected<office::workbook, office::error>& w) {
        if (!w) {
            return of(w.error());
        }
        if (auto p = w->properties(); !p) {
            return of(p.error());
        }
        for (size_t i = 0; i < w->sheet_count(); ++i) {
            auto s = w->sheet_at(i);
            if (!s) {
                return of(s.error());
            }
            if (auto m = s->merged(); !m) {
                return of(m.error());
            }
            for (auto& r : s->rows()) {
                if (!r) {
                    return of(r.error());
                }
            }
            if (auto all = s->read_all(); !all) {
                return of(all.error());
            }
        }
        return Answer{true};
    }

    Answer opened(const std::string& file, const std::string& password = Pw) {
        return read_whole(office::workbook::from_bytes(bytes(file), {.password = pw(password)}));
    }

    Answer opened_path(const fs::path& path, const std::string& file) {
        put(path, file);
        return read_whole(office::workbook::open(sgcl::string(path.string()), {.password = pw(Pw)}));
    }

    const std::string OdfAnswer = "content.xml: the password does not open the package (or the entry is damaged)";
    const std::string OoxmlAnswer = "EncryptionInfo: the password does not open the package (or the package is damaged)";
}

// ---- C1: an ODF entry under AES-CBC (ODF 1.3 Part 3, 4.16: a checksum of
// its first 1 KiB of plaintext at most, nothing more): the padding byte of
// content.xml (C_{n-1}[15], which sets the last plaintext byte) given each of
// its 256 values, the checksummed bytes untouched. Before the fix 240 values
// were wrong_password and 16 a padding that read, the garbage of the block
// before it then an inflate's corrupt quoting the inflater, or a package
// that opened (probes p3, p7). Now every value but the file's own is the one
// answer — reason and message — of decrypt_package, workbook::from_bytes and
// workbook::open, the message holding no byte of the plaintext
TEST(OfficeModuleReview, AnOdfEntrysPaddingTellsNothing) {
    const std::string file = book(office::workbook_format::ods, 300, Pw);
    std::string ct;
    for (const auto& [n, d] : entries(file)) {
        if (n == "content.xml") {
            ct = d;
        }
    }
    ASSERT_GE(ct.size(), size_t(1024 + 64));   // the block before the last past the checksum's 1 KiB
    ASSERT_EQ(ct.size() % 16, 0u);
    ASSERT_TRUE(decrypted(file).ok);
    ASSERT_TRUE(opened(file).ok) << opened(file).text();
    sgcl_test::TempDir dir("office-review-c1");
    const size_t at = ct.size() - 17;
    std::set<std::string> answers;
    for (int v = 0; v < 256; ++v) {
        if (uint8_t(ct[at]) == v) {
            continue;
        }
        std::string changed = ct;
        changed[at] = char(v);
        auto f = with_entry(file, "content.xml", changed);
        for (const Answer& a : {decrypted(f), opened(f), opened_path(dir.path() / "c1.ods", f)}) {
            answers.insert(a.text());
            EXPECT_FALSE(a.ok) << v;
            EXPECT_EQ(a.why, office::error::reason::wrong_password) << v << ": " << a.message;
            EXPECT_EQ(a.message, OdfAnswer) << v;
        }
    }
    EXPECT_EQ(answers.size(), 1u);
}

// The same entry with two blocks after its ciphertext: R, then one of the
// entry's own blocks (C_3) — a padding oracle on any block of the entry, as
// the last plaintext block is D(C_3) xor R. Its last byte given each of 256
// values: a padding that reads leaves the whole deflate stream and bytes
// after it, which the one-shot inflate passed over, so that before the fix
// those values opened the package and the others were wrong_password (the
// fix: the stream must end at the entry's last byte, inflate_exact). Every
// value is now the one answer
TEST(OfficeModuleReview, BlocksAfterAnOdfEntrysStreamTellNothing) {
    const std::string file = book(office::workbook_format::ods, 300, Pw);
    std::string ct;
    for (const auto& [n, d] : entries(file)) {
        if (n == "content.xml") {
            ct = d;
        }
    }
    ASSERT_GE(ct.size(), size_t(64));
    std::set<std::string> answers;
    for (int v = 0; v < 256; ++v) {
        std::string r(16, '\x5A');
        r[15] = char(v);
        auto f = with_entry(file, "content.xml", ct + r + ct.substr(48, 16));
        for (const Answer& a : {decrypted(f), opened(f)}) {
            answers.insert(a.text());
            EXPECT_EQ(a.why, office::error::reason::wrong_password) << v << ": " << a.text();
            EXPECT_EQ(a.message, OdfAnswer) << v;
        }
    }
    EXPECT_EQ(answers.size(), 1u);
}

// Review R1: a second entry damaged (meta.xml, a byte of its first block:
// its checksum fails), content.xml's padding byte given its 255 other
// values. decrypt_package decrypted every entry first and inflated them only
// after, so a padding that read went on to meta.xml's key and named it: 16
// values "meta.xml", 240 "content.xml", the part and the message a padding
// oracle (probe p2). Now content.xml is inflated exactly at its decryption,
// its failure ends the call there: one part and one message over every
// value, through decrypt_package and from_bytes alike
TEST(OfficeModuleReview, ASecondDamagedEntryTellsNothing) {
    const std::string file = book(office::workbook_format::ods, 300, Pw);
    std::string ct, meta;
    for (const auto& [n, d] : entries(file)) {
        if (n == "content.xml") {
            ct = d;
        } else if (n == "meta.xml") {
            meta = d;
        }
    }
    ASSERT_GE(ct.size(), size_t(1024 + 64));
    ASSERT_GE(meta.size(), 16u);
    meta[3] = char(meta[3] ^ 0x41);
    const std::string damaged = with_entry(file, "meta.xml", meta);
    // content.xml intact: the call goes on to meta.xml and names it
    EXPECT_EQ(decrypted(damaged).message, "meta.xml: the password does not open the package (or the entry is damaged)");
    const size_t at = ct.size() - 17;
    std::set<std::string> parts, messages;
    for (int v = 0; v < 256; ++v) {
        if (uint8_t(ct[at]) == v) {
            continue;
        }
        std::string changed = ct;
        changed[at] = char(v);
        auto parts_of = entries(damaged);
        for (auto& [n, d] : parts_of) {
            if (n == "content.xml") {
                d = changed;
            }
        }
        const std::string f = package(parts_of, true);
        auto d = office::decrypt_package(bytes(f), pw(Pw));
        ASSERT_FALSE(d) << v;
        parts.insert(std::string(d.error().part().as_string_view()));
        messages.insert(std::string(d.error().message().as_string_view()));
        EXPECT_EQ(d.error().why(), office::error::reason::wrong_password) << v;
        auto w = office::workbook::from_bytes(bytes(f), {.password = pw(Pw)});
        ASSERT_FALSE(w) << v;
        parts.insert(std::string(w.error().part().as_string_view()));
        messages.insert(std::string(w.error().message().as_string_view()));
    }
    EXPECT_EQ(parts, std::set<std::string>({"content.xml"}));
    EXPECT_EQ(messages, std::set<std::string>({OdfAnswer}));
}

namespace {
    void put_le32(std::string& s, size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            s[at + i] = char(v >> (8 * i));
        }
    }

    std::string sha1_of(const std::string& s) {
        sgcl::crypto::sha1 h;
        h.update(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size()));
        auto d = h.value();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // AES-ECB, block by block (2.3.4.7: "MUST use ECB mode"): CBC from a zero IV a block
    std::string ecb(const std::string& key, const std::string& in) {
        std::string out(in.size(), '\0');
        uint8_t zero[16] = {};
        sgcl::crypto::aes_cbc c(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(key.data()), key.size()),
                                sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(zero), 16));
        for (size_t i = 0; i < in.size(); i += 16) {
            c.reset(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(zero), 16));
            c.encrypt_blocks(sgcl::span<std::byte>(reinterpret_cast<std::byte*>(out.data() + i), 16), sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(in.data() + i), 16));
        }
        return out;
    }

    // A package under [MS-OFFCRYPTO]'s standard encryption (2.3.4.5-9),
    // made here from the specification: the EncryptionInfo of 3.8's dump
    // (version 3.2, AES-128, SHA-1) with a salt and a verifier of our own,
    // the key of 2.3.4.7 (H0 = SHA-1(salt + password as UTF-16LE), 50 000
    // rounds of SHA-1(iterator + H), Hfinal of block 0, X1 of 0x36), the
    // verifier and its SHA-1 under it, then the package's size and the
    // package padded to blocks, ECB
    std::string standard_encrypted(const std::string& package, const std::string& password) {
        std::string info = std::string("\x03\x00\x02\x00\x24\x00\x00\x00\xA4\x00\x00\x00", 12);
        std::string header(0xA4, '\0');
        put_le32(header, 0, 0x24);
        put_le32(header, 8, 0x660E);
        put_le32(header, 12, 0x8004);
        put_le32(header, 16, 128);
        put_le32(header, 20, 0x18);
        info += header;
        std::string salt(16, '\0'), verifier(16, '\0');
        for (int i = 0; i < 16; ++i) {
            salt[i] = char(0x11 * i + 3);
            verifier[i] = char(0x2B * i + 7);
        }
        std::string pw16;
        for (char c : password) {
            pw16 += c;
            pw16 += '\0';
        }
        std::string h = sha1_of(salt + pw16);
        for (uint32_t i = 0; i < 50000; ++i) {
            std::string it(4, '\0');
            put_le32(it, 0, i);
            h = sha1_of(it + h);
        }
        std::string hfinal = sha1_of(h + std::string(4, '\0'));
        std::string x(64, '\x36');
        for (int i = 0; i < 20; ++i) {
            x[i] = char(x[i] ^ hfinal[i]);
        }
        std::string key = sha1_of(x).substr(0, 16);
        std::string vhash = sha1_of(verifier) + std::string(12, '\0');
        std::string tail(4, '\0');
        put_le32(tail, 0, 16);
        info += tail + salt + ecb(key, verifier);
        put_le32(tail, 0, 20);
        info += tail + ecb(key, vhash);
        std::string size(8, '\0');
        put_le32(size, 0, uint32_t(package.size()));
        std::string padded = package + std::string((16 - package.size() % 16) % 16, '\0');
        std::string data = size + ecb(key, padded);
        sgcl::encoding::compound_file_writer w;
        EXPECT_TRUE(w.add_stream("EncryptionInfo", bytes(info)));
        EXPECT_TRUE(w.add_stream("EncryptedPackage", bytes(data)));
        return str(*w.to_bytes());
    }

    std::string stream_of(const std::string& file, const std::string& name) {
        auto f = sgcl::encoding::compound_file::read(bytes(file));
        EXPECT_TRUE(f);
        auto s = f->stream(sgcl::string(name));
        return s ? str(*s) : std::string();
    }

    std::string with_streams(const std::string& file, const std::function<void(const std::string&, std::string&)>& change) {
        auto f = sgcl::encoding::compound_file::read(bytes(file));
        EXPECT_TRUE(f);
        sgcl::encoding::compound_file_writer w;
        for (const auto& e : f->entries()) {
            if (e.storage) {
                continue;
            }
            std::string d = str(*f->stream(e.path));
            change(std::string(e.path.as_string_view()), d);
            EXPECT_TRUE(w.add_stream(e.path, bytes(d)));
        }
        return str(*w.to_bytes());
    }

    // Every failure of opening the file with one block of EncryptedPackage
    // changed, block by block (a byte in each): the answers given
    std::set<std::string> failures_by_block(const std::string& file, size_t step) {
        std::set<std::string> out;
        size_t size = stream_of(file, "EncryptedPackage").size();
        for (size_t at = 8; at < size; at += step) {
            auto f = with_streams(file, [&](const std::string& name, std::string& d) {
                if (name == "EncryptedPackage") {
                    d[at] = char(d[at] ^ 0x5A);
                }
            });
            Answer a = opened(f);
            if (!a.ok) {
                out.insert(a.text());
            }
        }
        return out;
    }
}

// OOXML's standard encryption has no integrity at all: after the
// verifier, whatever the decrypted package holds — its zip, a part's XML,
// a cell — is unauthenticated. A byte changed in each 16-byte block of
// EncryptedPackage in turn (ECB: that block's plaintext replaced by
// garbage): every failure is the answer of a password the verifier refuses,
// one reason and one message. Before the fix the failures were corrupt,
// with the zip's and the XML reader's words
TEST(OfficeModuleReview, StandardEncryptionTellsNothing) {
    const std::string plain = book(office::workbook_format::xlsx, 200, sgcl::nullopt);
    const std::string file = standard_encrypted(plain, Pw);
    Answer good = opened(file);
    ASSERT_TRUE(good.ok) << good.text();
    EXPECT_EQ(opened(file, "not the password").text(), Answer({false, office::error::reason::wrong_password, OoxmlAnswer}).text());
    auto failures = failures_by_block(file, 16);
    ASSERT_FALSE(failures.empty());
    EXPECT_EQ(failures, std::set<std::string>({Answer({false, office::error::reason::wrong_password, OoxmlAnswer}).text()}));
}

// Agile encryption without dataIntegrity (the element is optional in
// 2.3.4.10's schema; our writer always writes it): the same one answer.
// With it, the HMAC is checked before anything reads the package, so a
// changed byte is corrupt ("the data was changed"), and nothing read after
// the check is unauthenticated: its failures may differ
TEST(OfficeModuleReview, AgileWithoutIntegrityTellsNothing) {
    const std::string file = book(office::workbook_format::xlsx, 200, Pw, 1);
    auto bare = with_streams(file, [](const std::string& name, std::string& d) {
        if (name == "EncryptionInfo") {
            auto from = d.find("<dataIntegrity ");
            auto to = d.find("/>", from);
            ASSERT_NE(from, std::string::npos);
            d.erase(from, to + 2 - from);
        }
    });
    ASSERT_TRUE(opened(bare).ok) << opened(bare).text();
    EXPECT_EQ(opened(bare, "not the password").text(), Answer({false, office::error::reason::wrong_password, OoxmlAnswer}).text());
    auto failures = failures_by_block(bare, 64);
    ASSERT_FALSE(failures.empty());
    EXPECT_EQ(failures, std::set<std::string>({Answer({false, office::error::reason::wrong_password, OoxmlAnswer}).text()}));
    // with dataIntegrity: the HMAC's corrupt, and a wrong password's own words
    auto changed = with_streams(file, [](const std::string& name, std::string& d) {
        if (name == "EncryptedPackage") {
            d[100] = char(d[100] ^ 1);
        }
    });
    EXPECT_EQ(opened(changed).why, office::error::reason::corrupt);
    EXPECT_EQ(opened(file, "not the password").message, "EncryptionInfo: the password does not open the package");
}

// ---- C2: an entry decrypt_package copies through (not encrypted) is read
// within the bound of every part — max_part_bytes and max_ratio (1000)
// times its stored bytes — as a decrypted part and a workbook's part are
// (part_bound). Before the fix it was read with max_part_bytes (2 GiB)
// alone: 5.5 KB of a package held 2.7 GB (probe p4)
namespace {
    // A per-entry encrypted ODS with one more entry, not encrypted, of the
    // method and bytes given
    std::string with_plain_entry(const std::string& encrypted, sgcl::compress::zip::method m, const std::string& data) {
        sgcl::io::buffer b;
        {
            sgcl::compress::zip::writer w(b, {.method = sgcl::compress::zip::method::store});
            for (const auto& [name, d] : entries(encrypted)) {
                EXPECT_TRUE(w.add(sgcl::string(name), bytes(d)));
            }
            sgcl::compress::zip::entry e;
            e.name = sgcl::string("Pictures/extra.bin");
            e.method = m;
            auto out = w.create(e);
            EXPECT_TRUE(out);
            auto all = bytes(data);
            for (size_t at = 0; at < all.size();) {
                auto n = out->write(sgcl::span<const std::byte>(all.data() + at, all.size() - at));
                if (!n || *n == 0) {
                    ADD_FAILURE() << "the entry's writer took nothing";
                    break;
                }
                at += *n;
            }
            EXPECT_TRUE(w.close());
        }
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }
}

TEST(OfficeModuleReview, APassThroughEntryIsBoundedAsAnyPart) {
    const std::string encrypted = book(office::workbook_format::ods, 20, Pw);
    // 64 MiB of zeros under Zstandard: a few KB stored, far past 1000 times
    auto bomb = with_plain_entry(encrypted, sgcl::compress::zip::method::zstd, std::string(size_t(64) << 20, '\0'));
    ASSERT_LT(bomb.size(), encrypted.size() + (size_t(64) << 10));
    auto d = office::decrypt_package(bytes(bomb), pw(Pw));
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().why(), office::error::reason::limit_exceeded) << d.error().message();
    EXPECT_EQ(std::string(d.error().part().as_string_view()), "Pictures/extra.bin");
    // the workbook does not read the entry: it opens
    EXPECT_TRUE(opened(bomb).ok);
    // below the ratio: copied through (a half of noise, a half of zeros, deflated: about 2 to 1)
    std::string mixed(size_t(1) << 20, '\0');
    uint32_t x = 1;
    for (size_t i = 0; i < mixed.size() / 2; ++i) {
        x = x * 1664525u + 1013904223u;
        mixed[i] = char(x >> 24);
    }
    auto fine = with_plain_entry(encrypted, sgcl::compress::zip::method::deflate, mixed);
    auto p = office::decrypt_package(bytes(fine), pw(Pw));
    ASSERT_TRUE(p) << p.error().message();
    auto z = sgcl::compress::zip::archive::from(*p);
    ASSERT_TRUE(z);
    auto e = z->find(sgcl::string("Pictures/extra.bin"));
    ASSERT_TRUE(e);
    EXPECT_EQ(str(*z->read(*e)), mixed);
}

// Memory per unit (a MiB of zeros under Zstandard in the pass-through
// entry: a few dozen bytes of the package), measured in Debug: the entry is
// refused at 1000 times its stored bytes, so decrypt_package holds what the
// package's bytes bound — the read's vector, doubling, at most 2 x 1000 x
// the bytes a unit stores (about 32 B: bound 128 KiB a unit; measured 57 B,
// the frame's declared size refused before a byte is made); before the fix
// the whole MiB a unit was inflated and held
TEST(OfficeModuleReviewMemory, DecryptPackageByThePackagesBytes) {
    const std::string encrypted = book(office::workbook_format::ods, 20, Pw);
    auto gen = [&](size_t n) {
        return with_plain_entry(encrypted, sgcl::compress::zip::method::zstd, std::string(n << 20, '\0'));
    };
    auto decrypt = [](const std::string& file) {
        auto d = office::decrypt_package(bytes(file), pw(Pw));
        return !d && d.error().why() == office::error::reason::limit_exceeded;
    };
    EXPECT_TRUE(decrypt(gen(16)));   // the path measured: the entry refused
    const auto m = memory_linearity::measure(gen, decrypt, memory_linearity::Options{.n = 16, .peak_per_unit = 131072, .allocated_per_unit = 262144, .repeats = 2});
    if (m.skipped) {
        GTEST_SKIP() << m.reason;
    }
    std::printf("decrypt_package of a MiB of zeros a unit: %s", m.describe().c_str());
    EXPECT_TRUE(m.ok) << m.describe();
}

// What the library's own writers make by default reads back under the
// default limits (DESIGN 1040): a large, highly compressible workbook,
// encrypted in either ODF form and as OOXML, through decrypt_package and
// read whole
TEST(OfficeModuleReview, OurOwnEncryptedBooksReadBack) {
    for (auto f : {office::workbook_format::xlsx, office::workbook_format::ods}) {
        for (auto odf : {office::odf_encryption::per_entry, office::odf_encryption::whole_package}) {
            if (f == office::workbook_format::xlsx && odf == office::odf_encryption::whole_package) {
                continue;
            }
            sgcl::io::buffer out;
            {
                auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = f, .password = pw(Pw), .spin_count = 1, .odf = odf});
                ASSERT_TRUE(w);
                ASSERT_TRUE(w->add_sheet("S"));
                for (int i = 0; i < 20000; ++i) {
                    ASSERT_TRUE(w->write_row({0, 0, 0, 0, 0}));
                }
                ASSERT_TRUE(w->close());
            }
            auto d = out.data();
            std::string file(reinterpret_cast<const char*>(d.data()), d.size());
            EXPECT_TRUE(decrypted(file).ok) << decrypted(file).text();
            EXPECT_TRUE(opened(file).ok) << opened(file).text();
        }
    }
}

// ---- C3: to_json's parts at most 64 a byte the batch holds (4096 at
// least), charged before a value's children are pushed. pyarrow's list of
// 2^26 - 2 nulls in a file of a few hundred bytes (probe p6: 17.73 GB,
// 7.7 s, success) is refused before anything is made; a list of 4000 nulls
// over the same few bytes (within 4096) is made
TEST(OfficeModuleReview, ToJsonOfAListOfNullsIsBounded) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-review-c3");
    auto make = [&](uint64_t items, uint64_t rows) {
        auto path = (dir.path() / ("n" + std::to_string(items) + "_" + std::to_string(rows) + ".arrow")).string();
        auto r = py("arrow_oracle.py", "nulllist " + q(path) + " " + std::to_string(items) + " " + std::to_string(rows));
        EXPECT_EQ(r.code, 0) << r.out;
        return slurp(path);
    };
    auto column = [](const std::string& file) {
        auto r = office::arrow_reader::from_bytes(bytes(file));
        EXPECT_TRUE(r);
        auto b = r->batch(0);
        EXPECT_TRUE(b);
        auto c = b->column(0);
        EXPECT_TRUE(c);
        return *c;
    };
    // a body of 4 bytes a row (its offsets) holds 256 parts a row: of 2000 rows (about 8 KB, 516 000 parts),
    // a list of 800 000 items refused (first: on the old code it was made, and the probe below would take
    // 17.7 GB), one of 400 000 made
    ASSERT_FALSE(column(make(800000, 2000)).to_json(0));
    EXPECT_TRUE(column(make(400000, 2000)).to_json(0));
    std::string probe = make((uint64_t(1) << 26) - 2, 1);
    EXPECT_LT(probe.size(), 1024u);
    memory_meter m;
    auto j = column(probe).to_json(0);
    m.stop();
    ASSERT_FALSE(j);
    EXPECT_EQ(j.error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(std::string(j.error().message().as_string_view()), "batch: to_json: a value past 64 parts a byte its batch holds");
    if (memory_meter::unmanaged_counted()) {
        EXPECT_LT(m.unmanaged().peak_bytes, size_t(1) << 20);
    }
    // within the floor: made, every item a null
    auto small = column(make(4000, 1)).to_json(0);
    ASSERT_TRUE(small) << small.error().message();
    EXPECT_EQ(small->size(), 4000u);
}

namespace {
    // A file of n rows over a child of nulls, the first row a list of
    // `per_row` x n of them (the body about 4 bytes a row: its offsets)
    struct NullLists {
        uint64_t per_row;
        sgcl_test::TempDir* dir;

        office::arrow_column operator()(size_t n) const {
            auto path = (dir->path() / ("m" + std::to_string(n) + ".arrow")).string();
            auto r = py("arrow_oracle.py", "nulllist " + q(path) + " " + std::to_string(per_row * n) + " " + std::to_string(n));
            EXPECT_EQ(r.code, 0) << r.out;
            return *(*(*office::arrow_reader::from_bytes(bytes(slurp(path)))).batch(0)).column(0);
        }
    };
}

// Memory per unit (a row: 4 bytes of the file's body), measured in Debug
// (managed): a list of 1000 nulls a row is past 256 parts a row, refused
// before any part is made — nothing a row (bound 64 B, the floor's 4096
// parts constant); before the fix it was made, about 100 KB a row. A list
// of 200 nulls a row is made: what to_json's parts cost (its explicit
// stack's steps, the json values, the array's builder), the figure printed
TEST(OfficeModuleReviewMemory, ToJsonOfNullListsByTheBody) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-review-c3m");
    auto to_json = [](const office::arrow_column& c) {
        return c.to_json(0).has_value();
    };
    EXPECT_MEMORY_LINEAR((NullLists{1000, &dir}), to_json, memory_linearity::Options{.n = 256, .peak_per_unit = 64, .allocated_per_unit = 64, .repeats = 2});
    const auto made = memory_linearity::measure(NullLists{200, &dir}, to_json, memory_linearity::Options{.n = 256, .peak_per_unit = 65536, .allocated_per_unit = 131072, .repeats = 2});
    if (made.skipped) {
        GTEST_SKIP() << made.reason;
    }
    std::printf("to_json of 200 nulls a row: %s", made.describe().c_str());
    EXPECT_TRUE(made.ok) << made.describe();
}

// ---- D2: read_all holds at most 16 cells a byte of the sheet's part read
// (65 536 beyond it), the cells a row is padded with and ODS's repeats
// counted. The probe's XLSX: rows of one cell at column XFD (16 384 cells
// a row of about 40 bytes of XML; 23 KB held 3.4 GB under max_cells, probe
// p5): refused, while rows() reads it row by row. Dense sheets of both
// formats read whole as before
namespace {
    std::string sparse_xlsx(size_t rows) {
        std::string sheet = "<sheetData>";
        for (size_t i = 1; i <= rows; ++i) {
            sheet += "<row r=\"" + std::to_string(i) + "\"><c r=\"XFD" + std::to_string(i) + "\" t=\"b\"><v>1</v></c></row>";
        }
        sheet += "</sheetData>";
        return xlsx({{"S", sheet}});
    }
}

TEST(OfficeModuleReview, ReadAllOfPaddingIsBoundedByThePart) {
    auto file = sparse_xlsx(200);
    auto w = office::workbook::from_bytes(bytes(file));
    ASSERT_TRUE(w);
    auto all = w->sheet_at(0)->read_all();
    ASSERT_FALSE(all);
    EXPECT_EQ(all.error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(std::string(all.error().message().as_string_view()),
              "xl/worksheets/sheet1.xml: read_all: the sheet's cells past 16 a byte of its part (rows() reads it row by row)");
    size_t rows = 0;
    for (auto& r : w->sheet_at(0)->rows()) {
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->size(), 16384u);
        ++rows;
    }
    EXPECT_EQ(rows, 200u);
    // four such rows: 65 536 cells, within the floor
    auto four = office::workbook::from_bytes(bytes(sparse_xlsx(4)));
    ASSERT_TRUE(four);
    auto held = four->sheet_at(0)->read_all();
    ASSERT_TRUE(held) << held.error().message();
    EXPECT_EQ(held->size(), 4u);
    // five: 81 920 cells past the floor, of a part of a few hundred bytes
    auto five = office::workbook::from_bytes(bytes(sparse_xlsx(5)));
    ASSERT_TRUE(five);
    auto past = five->sheet_at(0)->read_all();
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().why(), office::error::reason::limit_exceeded);
    // ODS's repeat of a row of values (ODF 1.3 Part 3, 9.1.3, from memory),
    // built by hand: 100 000 rows of ten numbers from a part of a few
    // hundred bytes, refused whole, read by rows(). LibreOffice 26.8 does
    // not write it so: from a CSV import of 100 000 and of 1 000 000 equal
    // rows it writes every row in full (no number-rows-repeated), which
    // read_all reads whole; fill-down in the UI not tried
    std::string content = "<?xml version=\"1.0\"?><office:document-content"
                          " xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
                          " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
                          " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\">"
                          "<office:body><office:spreadsheet><table:table table:name=\"S\">"
                          "<table:table-row table:number-rows-repeated=\"100000\">"
                          "<table:table-cell office:value-type=\"float\" office:value=\"7\" table:number-columns-repeated=\"10\"/>"
                          "</table:table-row></table:table></office:spreadsheet></office:body></office:document-content>";
    auto repeated = office::workbook::from_bytes(bytes(package({{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"},
                                                                {"META-INF/manifest.xml", "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\">"
                                                                                          "<manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>"
                                                                                          "</manifest:manifest>"},
                                                                {"content.xml", content}})));
    ASSERT_TRUE(repeated) << repeated.error().message();
    auto whole = repeated->sheet_at(0)->read_all();
    ASSERT_FALSE(whole);
    EXPECT_EQ(whole.error().why(), office::error::reason::limit_exceeded);
    size_t by_rows = 0;
    for (auto& r : repeated->sheet_at(0)->rows()) {
        ASSERT_TRUE(r) << r.error().message();
        ASSERT_EQ(r->size(), 10u);
        ++by_rows;
    }
    EXPECT_EQ(by_rows, 100000u);
    // dense: 100 000 cells of each format read whole
    for (auto f: {office::workbook_format::xlsx, office::workbook_format::ods}) {
        sgcl::io::buffer out;
        {
            auto bw = office::workbook_writer::create(sgcl::io::writer(out), {.format = f});
            ASSERT_TRUE(bw);
            ASSERT_TRUE(bw->add_sheet("D"));
            for (int i = 0; i < 10000; ++i) {
                sgcl::vector<office::cell_value> row;
                for (int k = 0; k < 10; ++k) {
                    row.push_back(office::cell_value(int64_t(k)));   // equal rows: the ODS writer still writes each (it repeats empty rows alone)
                }
                ASSERT_TRUE(bw->write_row(row));
            }
            ASSERT_TRUE(bw->close());
        }
        auto d = out.data();
        auto dense = office::workbook::from_bytes(sgcl::vector<std::byte>(d.begin(), d.end()));
        ASSERT_TRUE(dense);
        auto rows_all = dense->sheet_at(0)->read_all();
        ASSERT_TRUE(rows_all) << rows_all.error().message();
        EXPECT_EQ(rows_all->size(), 10000u);
    }
}

// Memory per unit (a row of one cell at XFD, about 40 bytes of the part),
// measured in Debug: read_all stops at 16 cells a byte read, so what it
// holds grows with the part, 16 x 48 B = 768 B of cells a byte at most and
// the rows' vectors (bound 40 KB a row; measured 403 B: past the floor's
// four rows nothing more is held); before the fix every row's 16 384 cells
// were held, about 786 KB a row
TEST(OfficeModuleReviewMemory, ReadAllOfPaddingByThePart) {
    auto read_all = [](const std::string& file) {
        auto w = office::workbook::from_bytes(bytes(file));
        return w && !w->sheet_at(0)->read_all();
    };
    EXPECT_TRUE(read_all(sparse_xlsx(32)));   // the path measured: read_all refused
    const auto m = memory_linearity::measure(sparse_xlsx, read_all, memory_linearity::Options{.n = 32, .peak_per_unit = 40960, .allocated_per_unit = 81920, .repeats = 2});
    if (m.skipped) {
        GTEST_SKIP() << m.reason;
    }
    std::printf("read_all of a row at XFD a unit: %s", m.describe().c_str());
    EXPECT_TRUE(m.ok) << m.describe();
}

// ---- D1: an empty handle (default-constructed) of each of the module's
// handles: every operation a std::logic_error naming the type, at the call
// (a generator's form before its first row). Before the fix each
// dereferenced a null state (SIGSEGV, probe p1) but workbook's, which
// answered as a workbook of no sheets
namespace {
    template<class F>
    void expect_empty(const char* type, F&& f) {
        try {
            f();
            ADD_FAILURE() << type << ": no exception";
        } catch (const std::logic_error& e) {
            EXPECT_EQ(std::string(e.what()), std::string("sgcl::office::") + type + ": an operation on an empty handle (default-constructed)");
        }
    }

    struct Rec {
        int64_t id = 0;
        sgcl::string name;
        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("name", name);
        }
    };

    const char* AvroSchema = R"({"type":"record","name":"Rec","fields":[{"name":"id","type":"long"},{"name":"name","type":"string"}]})";
}

TEST(OfficeModuleReview, EmptyHandlesThrowAtTheCall) {
    {
        office::workbook w;
        expect_empty("workbook", [&] { (void)w.sheet_count(); });
        expect_empty("workbook", [&] { (void)w.sheet_at(0); });
        expect_empty("workbook", [&] { (void)w.sheet_named("x"); });
        expect_empty("workbook", [&] { (void)w.sheet_names(); });
        expect_empty("workbook", [&] { (void)w.date1904(); });
        expect_empty("workbook", [&] { (void)w.properties(); });
        expect_empty("workbook", [&] { (void)w.defined_names(); });
    }
    {
        office::sheet s;
        expect_empty("sheet", [&] { (void)s.name(); });
        expect_empty("sheet", [&] { (void)s.hidden(); });
        expect_empty("sheet", [&] { (void)s.dimension(); });
        expect_empty("sheet", [&] { (void)s.merged(); });
        expect_empty("sheet", [&] { (void)s.rows(); });
        expect_empty("sheet", [&] { (void)s.read_all(); });
        expect_empty("sheet", [&] { (void)s.rows_as<Rec>(); });
    }
    {
        office::workbook_writer w;
        sgcl::vector<Rec> none;
        expect_empty("workbook_writer", [&] { (void)w.add_sheet("x"); });
        expect_empty("workbook_writer", [&] { (void)w.write_row({1}); });
        expect_empty("workbook_writer", [&] { (void)w.write_rows(none); });
        expect_empty("workbook_writer", [&] { (void)w.merge(*office::cell_range::parse("A1:B2")); });
        expect_empty("workbook_writer", [&] { (void)w.close(); });
    }
    {
        office::avro_file_reader r;
        sgcl::encoding::avro_schema schema{sgcl::string(AvroSchema)};
        expect_empty("avro_file_reader", [&] { (void)r.schema(); });
        expect_empty("avro_file_reader", [&] { (void)r.metadata(); });
        expect_empty("avro_file_reader", [&] { (void)r.read<Rec>(); });
        expect_empty("avro_file_reader", [&] { (void)r.read<Rec>(schema); });
        expect_empty("avro_file_reader", [&] { (void)r.read_json(); });
    }
    {
        office::avro_file_writer w;
        expect_empty("avro_file_writer", [&] { (void)w.write(Rec{}); });
        expect_empty("avro_file_writer", [&] { (void)w.write_json(*sgcl::encoding::json::parse(sgcl::string(R"({"id":1,"name":"a"})"))); });
        expect_empty("avro_file_writer", [&] { (void)w.close(); });
    }
    {
        office::arrow_reader r;
        expect_empty("arrow_reader", [&] { (void)r.schema(); });
        expect_empty("arrow_reader", [&] { (void)r.metadata(); });
        expect_empty("arrow_reader", [&] { (void)r.batch_count(); });
        expect_empty("arrow_reader", [&] { (void)r.batch(0); });
        expect_empty("arrow_reader", [&] { (void)r.batches(); });
    }
    {
        office::record_batch b;
        expect_empty("record_batch", [&] { (void)b.schema(); });
        expect_empty("record_batch", [&] { (void)b.rows(); });
        expect_empty("record_batch", [&] { (void)b.column_count(); });
        expect_empty("record_batch", [&] { (void)b.column(0); });
        expect_empty("record_batch", [&] { (void)b.column("x"); });
        expect_empty("record_batch", [&] { (void)b.rows_as<Rec>(); });
    }
    {
        office::arrow_column c;
        expect_empty("arrow_column", [&] { (void)c.field(); });
        expect_empty("arrow_column", [&] { (void)c.size(); });
        expect_empty("arrow_column", [&] { (void)c.null_count(); });
        expect_empty("arrow_column", [&] { (void)c.is_null(0); });
        expect_empty("arrow_column", [&] { (void)c.int8s(); });
        expect_empty("arrow_column", [&] { (void)c.int16s(); });
        expect_empty("arrow_column", [&] { (void)c.int32s(); });
        expect_empty("arrow_column", [&] { (void)c.int64s(); });
        expect_empty("arrow_column", [&] { (void)c.uint8s(); });
        expect_empty("arrow_column", [&] { (void)c.uint16s(); });
        expect_empty("arrow_column", [&] { (void)c.uint32s(); });
        expect_empty("arrow_column", [&] { (void)c.uint64s(); });
        expect_empty("arrow_column", [&] { (void)c.float32s(); });
        expect_empty("arrow_column", [&] { (void)c.float64s(); });
        expect_empty("arrow_column", [&] { (void)c.boolean(0); });
        expect_empty("arrow_column", [&] { (void)c.text(0); });
        expect_empty("arrow_column", [&] { (void)c.bytes(0); });
        expect_empty("arrow_column", [&] { (void)c.texts(); });
        expect_empty("arrow_column", [&] { (void)c.binaries(); });
        expect_empty("arrow_column", [&] { (void)c.child_count(); });
        expect_empty("arrow_column", [&] { (void)c.child(0); });
        expect_empty("arrow_column", [&] { (void)c.range(0); });
        expect_empty("arrow_column", [&] { (void)c.dictionary(); });
        expect_empty("arrow_column", [&] { (void)c.to_json(0); });
    }
    {
        // a writer given an empty batch: the batch's logic_error, nothing written
        sgcl::vector<Rec> rows{Rec{1, sgcl::string("a")}};
        auto b = office::record_batch::of(rows);
        ASSERT_TRUE(b);
        sgcl::io::buffer out;
        auto w = office::arrow_writer::create(sgcl::io::writer(out), b->schema());
        ASSERT_TRUE(w);
        expect_empty("record_batch", [&] { (void)w->write(office::record_batch()); });
        EXPECT_TRUE(w->write(*b));
        EXPECT_TRUE(w->close());
        office::arrow_writer e;
        expect_empty("arrow_writer", [&] { (void)e.write(*b); });
        expect_empty("arrow_writer", [&] { (void)e.close(); });
    }
}

// A moved-from handle is the same handle (moving copies its one word):
// every operation answers as the handle moved to
TEST(OfficeModuleReview, MovedFromHandlesAreTheSameHandle) {
    auto file = book(office::workbook_format::xlsx, 5, sgcl::nullopt);
    auto w = *office::workbook::from_bytes(bytes(file));
    auto w2 = std::move(w);
    EXPECT_EQ(w.sheet_count(), w2.sheet_count());
    EXPECT_EQ(w.sheet_names(), w2.sheet_names());
    EXPECT_EQ(w.date1904(), w2.date1904());
    EXPECT_EQ(w.defined_names().size(), w2.defined_names().size());
    EXPECT_TRUE(w.properties());
    EXPECT_TRUE(w.sheet_named("Data"));
    auto s = *w.sheet_at(0);
    auto s2 = std::move(s);
    EXPECT_EQ(s.name(), s2.name());
    EXPECT_EQ(s.hidden(), s2.hidden());
    EXPECT_EQ(s.dimension().to_string(), s2.dimension().to_string());
    EXPECT_TRUE(s.merged());
    EXPECT_EQ(s.read_all()->size(), s2.read_all()->size());
    size_t n = 0;
    for (auto& r : s.rows()) {
        ASSERT_TRUE(r);
        ++n;
    }
    EXPECT_EQ(n, 5u);
    // the writers: what the moved-from one writes, the moved-to one has written
    {
        sgcl::io::buffer out;
        auto ww = *office::workbook_writer::create(sgcl::io::writer(out));
        auto ww2 = std::move(ww);
        EXPECT_TRUE(ww.add_sheet("A"));
        EXPECT_TRUE(ww2.write_row({1, 2}));
        EXPECT_TRUE(ww.merge(*office::cell_range::parse("A1:B1")));
        EXPECT_TRUE(ww.close());
        EXPECT_TRUE(ww2.close());   // closed already: the same writer
        auto d = out.data();
        auto back = office::workbook::from_bytes(sgcl::vector<std::byte>(d.begin(), d.end()));
        ASSERT_TRUE(back);
        EXPECT_EQ(back->sheet_names().size(), 1u);
    }
    {
        sgcl::encoding::avro_schema schema{sgcl::string(AvroSchema)};
        sgcl::io::buffer out;
        auto aw = *office::avro_file_writer::create(out, schema);
        auto aw2 = std::move(aw);
        EXPECT_TRUE(aw.write(Rec{7, sgcl::string("x")}));
        EXPECT_TRUE(aw2.write_json(*sgcl::encoding::json::parse(sgcl::string(R"({"id":8,"name":"y"})"))));
        EXPECT_TRUE(aw.close());
        auto d = out.data();
        sgcl::io::buffer in(sgcl::vector<std::byte>(d.begin(), d.end()));
        auto ar = *office::avro_file_reader::open(in);
        auto ar2 = std::move(ar);
        EXPECT_EQ(ar.schema().canonical(), ar2.schema().canonical());
        EXPECT_EQ(ar.metadata().size(), ar2.metadata().size());
        size_t k = 0;
        for (auto& r : ar.read<Rec>()) {
            ASSERT_TRUE(r);
            ++k;
        }
        EXPECT_EQ(k, 2u);
    }
    {
        sgcl::vector<Rec> rows{Rec{1, sgcl::string("a")}, Rec{2, sgcl::string("b")}};
        auto b = *office::record_batch::of(rows);
        auto b2 = std::move(b);
        EXPECT_EQ(b.rows(), b2.rows());
        EXPECT_EQ(b.column_count(), b2.column_count());
        EXPECT_EQ(b.schema().size(), b2.schema().size());
        auto c = *b.column("name");
        auto c2 = std::move(c);
        EXPECT_EQ(c.size(), c2.size());
        EXPECT_EQ(c.text(1), c2.text(1));
        EXPECT_EQ(c.to_json(0)->to_string(), c2.to_json(0)->to_string());
        size_t k = 0;
        for (auto& r : b.rows_as<Rec>()) {
            ASSERT_TRUE(r);
            ++k;
        }
        EXPECT_EQ(k, 2u);
        sgcl::io::buffer out;
        auto aw = *office::arrow_writer::create(sgcl::io::writer(out), b.schema());
        auto aw2 = std::move(aw);
        EXPECT_TRUE(aw.write(b2));
        EXPECT_TRUE(aw2.close());
        auto r = *office::arrow_reader::from_bytes(out.data());
        auto r2 = std::move(r);
        EXPECT_EQ(r.batch_count(), r2.batch_count());
        EXPECT_EQ(r.schema().size(), r2.schema().size());
        EXPECT_EQ(r.metadata().size(), r2.metadata().size());
        EXPECT_TRUE(r.batch(0));
        size_t m = 0;
        for (auto& x : r.batches()) {
            ASSERT_TRUE(x);
            ++m;
        }
        EXPECT_EQ(m, 1u);
    }
}

namespace {
    // The descriptors of the process open on the file `p` (its device and inode)
    int descriptors_of(const std::string& p) {
        struct ::stat want;
        if (::stat(p.c_str(), &want) != 0) {
            return -1;
        }
        int n = 0;
        for (int fd = 0; fd < 4096; ++fd) {
            struct ::stat st;
            if (::fstat(fd, &st) == 0 && st.st_dev == want.st_dev && st.st_ino == want.st_ino) {
                ++n;
            }
        }
        return n;
    }
}

// RULES 3.13 (DESIGN 1082 H): workbook::open closes the file it opened when
// its first read fails: a directory (opened as a file is, its read refused
// with EISDIR) is error::reason::io, and no descriptor of it is left, with
// no collection. On the old code the read's error returned without the
// close: the file left to the collector (1 descriptor)
TEST(OfficeModuleReview, AnOpenWhoseFirstReadFailsClosesItsFile) {
    sgcl_test::TempDir dir("sgcl-office-open-fails");
    const std::string d = dir.str() + "/book.xlsx";
    ASSERT_EQ(::mkdir(d.c_str(), 0755), 0);
    off_frame([&] {
        auto w = office::workbook::open(sgcl::string(d));
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().why(), office::error::reason::io) << w.error().message().as_string_view();
    });
    EXPECT_EQ(descriptors_of(d), 0);
}
