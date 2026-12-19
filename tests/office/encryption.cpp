//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Password-protected workbooks ([MS-OFFCRYPTO] 2.3.4 for XLSX; ODF 1.3/1.4
// Part 2, 3.4 and LibreOffice's whole-package form for ODS), against the
// oracles run as programs: msoffcrypto-tool (decrypts our agile files to
// our plain package byte for byte, encrypts packages we decrypt, decrypts
// Office's and the standard sample to what we decrypt), LibreOffice 26.8
// (opens what we write with the password; what it writes — XLSX in
// standard encryption, ODS in the whole-package form and, in its ODF 1.3
// mode, per entry — we open), the Office-written agile sample. Then the
// reasons (no password before any key work, a wrong one, a changed byte
// under the HMAC, schemes not read, limits), the password's rules, the
// segment edges, the public functions' boundaries and the memory a
// package byte costs.
#include <tests/common/capped_run.h>
#include <tests/office/common.h>
#include <sgcl/async/timer.h>
#include <sgcl/codec/png.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/compound_file.h>
#include <src/compress/zip_state.h>
#include <src/office/detail/package_crypto.h>
#include <src/office/sheets_state.h>
#include <tests/common/memory_meter.h>

#include <chrono>
#include <cstdio>
#include <functional>
#include <map>
#include <tuple>
#include <unistd.h>

using namespace office_test;
namespace office = sgcl::office;

namespace {
    std::string to_hex(const std::string& s) {
        static const char* d = "0123456789abcdef";
        std::string out;
        for (unsigned char c : s) {
            out += d[c >> 4];
            out += d[c & 15];
        }
        return out;
    }

    std::string str(const sgcl::vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    sgcl::crypto::secret_text pw(const std::string& s) {
        return sgcl::crypto::secret_text(std::string_view(s));
    }

    const std::string Pw = "Password1234_";
    const std::string Polish = "za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 g\xC4\x99\xC5\x9Bl\xC4\x85 ja\xC5\xBA\xC5\x84";   // zażółć gęślą jaźń
    const std::string Astral = "key \xF0\x9F\x94\x91";

    // The book every case writes: text, numbers, a Polish text, a second row
    void write_book(office::workbook_writer& w) {
        ASSERT_TRUE(w.add_sheet("Data"));
        ASSERT_TRUE(w.write_row({"a", "b"}));
        ASSERT_TRUE(w.write_row({1, 25}));
        ASSERT_TRUE(w.write_row({sgcl::string(Polish), "y"}));
    }

    // The first sheet as CSV lines of to_string() values
    std::string csv_of(const office::workbook& book) {
        auto s = book.sheet_at(0);
        if (!s) {
            return "error: " + std::string(s.error().message().as_string_view());
        }
        std::string out;
        for (auto& r : s->rows()) {
            if (!r) {
                return out + "error: " + std::string(r.error().message().as_string_view());
            }
            std::string line;
            for (size_t i = 0; i < r->size(); ++i) {
                line += (i ? "," : "") + std::string((*r)[i].to_string().as_string_view());
            }
            out += line + "\n";
        }
        return out;
    }

    // integers and texts: LibreOffice's CSV writes a fraction in its locale's form
    const std::string BookCsv = "a,b\n1,25\n" + Polish + ",y\n";

    std::string encrypted_book(office::workbook_format f, const std::string& password, uint32_t spin = 1000,
                               office::odf_encryption odf = office::odf_encryption::per_entry) {
        sgcl::io::buffer out;
        {
            auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = f, .password = pw(password), .spin_count = spin, .odf = odf});
            EXPECT_TRUE(w);
            if (!w) {
                return {};
            }
            write_book(*w);
            auto c = w->close();
            EXPECT_TRUE(c) << (c ? "" : c.error().message().as_string_view());
        }
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    std::string plain_book(office::workbook_format f) {
        sgcl::io::buffer out;
        {
            auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = f});
            EXPECT_TRUE(w);
            write_book(*w);
            EXPECT_TRUE(w->close());
        }
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // A plain XLSX past 4096 bytes: msoffcrypto-tool 6.0.0 writes the
    // EncryptedPackage of a smaller package in the FAT's sectors although
    // MS-CFB 2.6.3 puts a stream under the cutoff in the mini stream (its
    // start then names another stream's mini sectors): a defect of the
    // oracle's, not tested
    std::string big_plain_xlsx() {
        sgcl::io::buffer out;
        {
            auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
            EXPECT_TRUE(w);
            write_book(*w);
            EXPECT_TRUE(w->add_sheet("More"));
            uint32_t x = 12345;
            for (int i = 0; i < 400; ++i) {
                x = x * 1664525u + 1013904223u;
                EXPECT_TRUE(w->write_row({i, sgcl::string(std::to_string(x))}));
            }
            EXPECT_TRUE(w->close());
        }
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    std::string read_csv(const std::string& file, const std::string& password) {
        auto book = office::workbook::from_bytes(bytes(file), {.password = pw(password)});
        if (!book) {
            return "error: " + std::string(book.error().message().as_string_view());
        }
        return csv_of(*book);
    }
}

namespace {
    office::error::reason open_reason(const std::string& file, const sgcl::optional<std::string>& password, const office::password_limits& l = {}) {
        office::sheet_read_options o;
        o.kdf = l;
        if (password) {
            o.password = pw(*password);
        }
        auto book = office::workbook::from_bytes(bytes(file), o);
        return book ? office::error::reason{} : book.error().why();
    }

    // msoffcrypto-tool run on files
    bool msoffcrypto(const std::string& what, const fs::path& in, const fs::path& out, const std::string& password) {
        auto r = py("crypto_oracle.py", what + " " + q(in.string()) + " " + q(out.string()) + " " + to_hex(password));
        EXPECT_EQ(r.out, "ok\n") << r.out;
        return r.out == "ok\n";
    }

    // LibreOffice headless, driven by a Basic macro of its own profile
    // (the bundled Python does not start here): load src with a password,
    // store dst by a filter (and its options) with another; the passwords
    // and options read from files, UTF-8, so that no URL quoting changes them
    std::string soffice() {
        const char* home = std::getenv("HOME");
        if (!home) {
            return {};
        }
        std::string p = std::string(home) + "/Programming/oracles/libreoffice/LibreOffice.app/Contents/MacOS/soffice";
        return fs::exists(p) ? p : std::string();
    }

#define SKIP_WITHOUT_LIBREOFFICE()                                                    \
    if (soffice().empty())                                                            \
    GTEST_SKIP() << "no ~/Programming/oracles/libreoffice (soffice)"

    const char* Module =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<!DOCTYPE script:module PUBLIC \"-//OpenOffice.org//DTD OfficeDocument 1.0//EN\" \"module.dtd\">\n"
        "<script:module xmlns:script=\"http://openoffice.org/2000/script\" script:name=\"Module1\" script:language=\"StarBasic\">\n"
        "Function ReadText(path As String) As String\n"
        "  Dim sfa As Object, stream As Object, tis As Object\n"
        "  sfa = createUnoService(&quot;com.sun.star.ucb.SimpleFileAccess&quot;)\n"
        "  ReadText = &quot;&quot;\n"
        "  If Not sfa.exists(ConvertToURL(path)) Then Exit Function\n"
        "  stream = sfa.openFileRead(ConvertToURL(path))\n"
        "  tis = createUnoService(&quot;com.sun.star.io.TextInputStream&quot;)\n"
        "  tis.setInputStream(stream)\n"
        "  tis.setEncoding(&quot;UTF-8&quot;)\n"
        "  Dim s As String\n"
        "  Do While Not tis.isEOF()\n"
        "    s = s &amp; tis.readString(Array(), False)\n"
        "  Loop\n"
        "  tis.closeInput()\n"
        "  ReadText = s\n"
        "End Function\n"
        "Sub Conv(dir As String)\n"
        "  Dim src As String, dst As String, filt As String, opts As String, inpw As String, outpw As String\n"
        "  src = ReadText(dir &amp; &quot;/src&quot;) : dst = ReadText(dir &amp; &quot;/dst&quot;)\n"
        "  filt = ReadText(dir &amp; &quot;/filter&quot;) : opts = ReadText(dir &amp; &quot;/options&quot;)\n"
        "  inpw = ReadText(dir &amp; &quot;/inpw&quot;) : outpw = ReadText(dir &amp; &quot;/outpw&quot;)\n"
        "  Dim a(2) As New com.sun.star.beans.PropertyValue\n"
        "  a(0).Name = &quot;Hidden&quot; : a(0).Value = True\n"
        "  a(1).Name = &quot;Password&quot; : a(1).Value = inpw\n"
        "  a(2).Name = &quot;FilterOptions&quot; : a(2).Value = &quot;44,34,76&quot;\n"
        "  doc = StarDesktop.loadComponentFromURL(ConvertToURL(src), &quot;_blank&quot;, 0, a())\n"
        "  Dim p(2) As New com.sun.star.beans.PropertyValue\n"
        "  p(0).Name = &quot;FilterName&quot; : p(0).Value = filt\n"
        "  p(1).Name = &quot;FilterOptions&quot; : p(1).Value = opts\n"
        "  If outpw = &quot;&quot; Then\n"
        "    p(2).Name = &quot;Overwrite&quot; : p(2).Value = True\n"
        "  Else\n"
        "    p(2).Name = &quot;Password&quot; : p(2).Value = outpw\n"
        "  End If\n"
        "  doc.storeToURL(ConvertToURL(dst), p())\n"
        "  doc.close(True)\n"
        "End Sub\n"
        "</script:module>\n";

    class LibreOffice {
    public:
        // odf_version: the profile's ODF save version (10: ODF 1.3; 0: LibreOffice's default)
        explicit LibreOffice(const fs::path& dir, int odf_version = 0)
        : _dir(dir) {
            fs::path prof = dir / "profile";
            auto init = run(q(soffice()) + " --headless --norestore -env:UserInstallation=" + q("file://" + prof.string()) + " --terminate_after_init");
            fs::path basic = prof / "user/basic";
            fs::create_directories(basic / "Standard");
            const char* xlc = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE library:libraries PUBLIC \"-//OpenOffice.org//DTD OfficeDocument 1.0//EN\" \"libraries.dtd\">\n"
                              "<library:libraries xmlns:library=\"http://openoffice.org/2000/library\" xmlns:xlink=\"http://www.w3.org/1999/xlink\">\n"
                              " <library:library library:name=\"Standard\" library:link=\"false\"/>\n</library:libraries>\n";
            put(basic / "script.xlc", xlc);
            put(basic / "dialog.xlc", xlc);
            put(basic / "Standard/script.xlb",
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE library:library PUBLIC \"-//OpenOffice.org//DTD OfficeDocument 1.0//EN\" \"library.dtd\">\n"
                "<library:library xmlns:library=\"http://openoffice.org/2000/library\" library:name=\"Standard\" library:readonly=\"false\" library:passwordprotected=\"false\">\n"
                " <library:element library:name=\"Module1\"/>\n</library:library>\n");
            put(basic / "Standard/dialog.xlb",
                "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE library:library PUBLIC \"-//OpenOffice.org//DTD OfficeDocument 1.0//EN\" \"library.dtd\">\n"
                "<library:library xmlns:library=\"http://openoffice.org/2000/library\" library:name=\"Standard\" library:readonly=\"false\" library:passwordprotected=\"false\"/>\n");
            put(basic / "Standard/Module1.xba", Module);
            if (odf_version) {
                fs::path reg = prof / "user/registrymodifications.xcu";
                std::string x = slurp(reg);
                std::string item = "<item oor:path=\"/org.openoffice.Office.Common/Save/ODF\"><prop oor:name=\"DefaultVersion\" oor:op=\"fuse\"><value>" +
                                   std::to_string(odf_version) + "</value></prop></item>\n</oor:items>";
                auto at = x.rfind("</oor:items>");
                if (at != std::string::npos) {
                    x.replace(at, std::string("</oor:items>").size(), item);
                    put(reg, x);
                }
            }
            _ok = init.code == 0;
        }

        // The file converted; "" when LibreOffice made none (its words in log)
        bool convert(const fs::path& src, const fs::path& dst, const std::string& filter, const std::string& options, const std::string& inpw, const std::string& outpw,
                     std::string& log) {
            fs::path args = _dir / "args";
            fs::create_directories(args);
            put(args / "src", src.string());
            put(args / "dst", dst.string());
            put(args / "filter", filter);
            put(args / "options", options);
            put(args / "inpw", inpw);
            put(args / "outpw", outpw);
            fs::remove(dst);
            // a safety net, never the assertion: a LibreOffice that waits on a
            // dialog it cannot show is stopped after 300 s with what it
            // started (tests/common/capped_run.h; macOS has no timeout(1)), a
            // dropped query that fails the conversion
            const sgcl_test::capped_run r = sgcl_test::run_capped(q(soffice()) + " --headless --norestore -env:UserInstallation=" + q("file://" + (_dir / "profile").string()) + " " +
                                                                      q("macro:///Standard.Module1.Conv(\"" + args.string() + "\")"),
                                                                  300, {.merge_err = true});
            log = r.capped ? "a dropped query: LibreOffice past its cap of 300 s\n" + r.out : r.out;
            return !r.capped && fs::exists(dst);
        }

        bool ok() const noexcept {
            return _ok;
        }

    private:
        fs::path _dir;
        bool _ok = false;
    };

    const char* Csv = "Text - txt - csv (StarCalc)";
    const char* CsvOptions = "44,34,76";   // comma, double quote, UTF-8

    // A CSV's lines as csv_of gives them (LibreOffice ends with a newline, quotes nothing here)
    std::string csv_lines(const std::string& text) {
        std::string out;
        for (char c : text) {
            if (c != '\r') {
                out += c;
            }
        }
        if (!out.empty() && out.back() != '\n') {
            out += '\n';
        }
        return out;
    }
}

// Written with a password and read back: XLSX (agile), ODS in both forms;
// non-ASCII passwords (Polish, an astral character). The ODS default is the
// per-entry form (standard ODF): no "encrypted-package" entry
TEST(OfficeEncryption, RoundTrips) {
    EXPECT_EQ(office::workbook_write_options{}.odf, office::odf_encryption::per_entry);
    {
        sgcl::io::buffer out;
        auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::ods, .password = pw(Pw), .spin_count = 1000});
        ASSERT_TRUE(w);
        write_book(*w);
        ASSERT_TRUE(w->close());
        auto z = sgcl::compress::zip::archive::from(out.data());
        ASSERT_TRUE(z);
        EXPECT_FALSE(z->find("encrypted-package"));
        auto m = z->read(sgcl::string("META-INF/manifest.xml"));
        ASSERT_TRUE(m);
        EXPECT_NE(str(*m).find("http://www.w3.org/2001/04/xmlenc#aes256-cbc"), std::string::npos);
        EXPECT_EQ(read_csv(std::string(reinterpret_cast<const char*>(out.data().data()), out.data().size()), Pw), BookCsv);
    }
    for (const auto& password : {Pw, Polish, Astral}) {
        auto x = encrypted_book(office::workbook_format::xlsx, password);
        EXPECT_EQ(x.substr(0, 4), "\xD0\xCF\x11\xE0");   // a compound file
        EXPECT_EQ(read_csv(x, password), BookCsv);
        for (auto form : {office::odf_encryption::whole_package, office::odf_encryption::per_entry}) {
            auto o = encrypted_book(office::workbook_format::ods, password, 1000, form);
            EXPECT_EQ(o.substr(0, 2), "PK");
            EXPECT_EQ(read_csv(o, password), BookCsv) << int(form);
        }
    }
}

// An opened workbook keeps no password (RULES 3.17; package 1271): book_of
// copies the options into the state without it, for each way an encrypted
// workbook opens (an XLSX in its compound file, an ODS per entry and whole,
// from bytes and from a path) and for a plain one given a password
TEST(OfficeEncryption, AnOpenedWorkbookKeepsNoPassword) {
    const fs::path dir = sgcl_test::temp_root() / ("office_keeps_no_password_" + std::to_string(::getpid()));
    fs::create_directories(dir);
    std::vector<std::string> files = {encrypted_book(office::workbook_format::xlsx, Pw),
                                      encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry),
                                      encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::whole_package)};
    {
        sgcl::io::buffer out;
        auto w = office::workbook_writer::create(sgcl::io::writer(out), {.format = office::workbook_format::xlsx});
        ASSERT_TRUE(w);
        write_book(*w);
        ASSERT_TRUE(w->close());
        files.emplace_back(reinterpret_cast<const char*>(out.data().data()), out.data().size());
    }
    for (size_t i = 0; i < files.size(); ++i) {
        auto book = office::workbook::from_bytes(bytes(files[i]), {.password = pw(Pw)});
        ASSERT_TRUE(book) << i << ": " << book.error().message().as_string_view();
        EXPECT_FALSE(office::detail::CellAccess::keeps_password(*book)) << i;
        const fs::path p = dir / ("book" + std::to_string(i));
        {
            std::FILE* f = std::fopen(p.string().c_str(), "wb");
            ASSERT_NE(f, nullptr);
            ASSERT_EQ(std::fwrite(files[i].data(), 1, files[i].size(), f), files[i].size());
            std::fclose(f);
        }
        auto opened = office::workbook::open(sgcl::string(p.string()), {.password = pw(Pw)});
        ASSERT_TRUE(opened) << i << ": " << opened.error().message().as_string_view();
        EXPECT_FALSE(office::detail::CellAccess::keeps_password(*opened)) << i;
        EXPECT_EQ(csv_of(*opened), BookCsv) << i;
    }
    fs::remove_all(dir);
}

// The reasons: no password (password_required before any key work), a
// wrong one (wrong_password), a password given for a plain workbook (unused)
TEST(OfficeEncryption, PasswordReasons) {
    std::vector<std::string> files = {encrypted_book(office::workbook_format::xlsx, Pw),
                                      encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::whole_package),
                                      encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry)};
    for (const auto& f : files) {
        uint64_t before = office::detail::key_derivations();
        EXPECT_EQ(open_reason(f, sgcl::nullopt), office::error::reason::password_required);
        EXPECT_EQ(office::detail::key_derivations(), before);
        EXPECT_EQ(open_reason(f, std::string("password1234_")), office::error::reason::wrong_password);
        EXPECT_EQ(open_reason(f, std::string()), office::error::reason::wrong_password);   // empty: tried as given
    }
    EXPECT_EQ(read_csv(plain_book(office::workbook_format::xlsx), "unused"), BookCsv);
    EXPECT_EQ(read_csv(plain_book(office::workbook_format::ods), "unused"), BookCsv);
}

// The password's rules: UTF-8 of 1 to 255 code points (MS-OFFCRYPTO
// 4.1.3.1), invalid_argument otherwise, on both sides; the spin count 1 to 10^7
TEST(OfficeEncryption, PasswordRules) {
    std::string p255, p256;
    for (int i = 0; i < 255; ++i) {
        p255 += "\xC5\x82";   // ł: 255 code points, 510 bytes
    }
    p256 = p255 + "a";
    auto x = encrypted_book(office::workbook_format::xlsx, p255);
    EXPECT_EQ(read_csv(x, p255), BookCsv);
    sgcl::io::buffer out;
    for (const std::string& bad : {p256, std::string("\xC3\x28"), std::string("a\0b", 3), std::string()}) {
        auto w = office::workbook_writer::create(sgcl::io::writer(out), {.password = pw(bad)});
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().why(), office::error::reason::invalid_argument);
    }
    EXPECT_EQ(open_reason(x, p256), office::error::reason::invalid_argument);
    EXPECT_EQ(open_reason(x, std::string("\xFF")), office::error::reason::invalid_argument);
    for (uint32_t spin : {0u, 10'000'001u}) {
        auto w = office::workbook_writer::create(sgcl::io::writer(out), {.password = pw(Pw), .spin_count = spin});
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().why(), office::error::reason::invalid_argument);
    }
    auto one = encrypted_book(office::workbook_format::xlsx, Pw, 1);
    EXPECT_EQ(read_csv(one, Pw), BookCsv);
}

namespace {
    // A compound file's streams with EncryptionInfo's text changed
    std::string with_info(const std::string& file, const std::function<std::string(std::string)>& change) {
        auto f = sgcl::encoding::compound_file::read(bytes(file));
        EXPECT_TRUE(f);
        sgcl::encoding::compound_file_writer w;
        for (const auto& e : f->entries()) {
            if (e.storage) {
                continue;
            }
            auto data = f->stream(e.path);
            std::string d = str(*data);
            if (e.path == "EncryptionInfo") {
                d = d.substr(0, 8) + change(d.substr(8));
            }
            sgcl::vector<std::byte> v(d.size());
            std::memcpy(v.data(), d.data(), d.size());
            EXPECT_TRUE(w.add_stream(e.path, std::move(v)));
        }
        return str(*w.to_bytes());
    }

    std::string replaced(std::string s, const std::string& from, const std::string& to) {
        auto at = s.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        if (at != std::string::npos) {
            s.replace(at, from.size(), to);
        }
        return s;
    }

    // A zip's parts with the manifest's text changed
    std::string with_manifest(const std::string& file, const std::function<std::string(std::string)>& change) {
        auto z = sgcl::compress::zip::archive::from(bytes(file));
        EXPECT_TRUE(z);
        std::vector<std::pair<std::string, std::string>> parts;
        for (const auto& e : z->entries()) {
            std::string d = str(*z->read(e));
            if (e.name == "META-INF/manifest.xml") {
                d = change(d);
            }
            parts.emplace_back(std::string(e.name.as_string_view()), d);
        }
        return package(parts, true);
    }
}

// Agile's integrity (2.3.4.14): one bit of EncryptedPackage changed after a
// good password is corrupt (the HMAC); the descriptor's limits before any
// key work (spinCount past the option and past 10^7: limit_exceeded);
// schemes not read (a certificate's key encryptor alone, a cipher, a
// chaining, extensible encryption 2.3.4.6) refused
TEST(OfficeEncryption, AgileRefusals) {
    auto x = encrypted_book(office::workbook_format::xlsx, Pw, 1000);
    {
        auto f = sgcl::encoding::compound_file::read(bytes(x));
        ASSERT_TRUE(f);
        sgcl::encoding::compound_file_writer w;
        for (const auto& e : f->entries()) {
            if (!e.storage) {
                auto data = f->stream(e.path);
                if (e.path == "EncryptedPackage") {
                    (*data)[100] ^= std::byte(1);
                }
                ASSERT_TRUE(w.add_stream(e.path, std::move(*data)));
            }
        }
        auto changed = str(*w.to_bytes());
        auto book = office::workbook::from_bytes(bytes(changed), {.password = pw(Pw)});
        ASSERT_FALSE(book);
        EXPECT_EQ(book.error().why(), office::error::reason::corrupt);
        EXPECT_EQ(book.error().part(), "EncryptedPackage");
    }
    uint64_t before = office::detail::key_derivations();
    auto spin = [&](const std::string& n) {
        return with_info(x, [&](std::string s) { return replaced(s, "spinCount=\"1000\"", "spinCount=\"" + n + "\""); });
    };
    EXPECT_EQ(open_reason(spin("10000001"), Pw), office::error::reason::limit_exceeded);
    EXPECT_EQ(open_reason(spin("5000"), Pw, {.max_spin_count = 4999}), office::error::reason::limit_exceeded);
    EXPECT_EQ(open_reason(spin("10000001"), Pw, {.max_spin_count = 20000000}), office::error::reason::corrupt);
    EXPECT_EQ(open_reason(spin("x"), Pw), office::error::reason::corrupt);
    EXPECT_EQ(office::detail::key_derivations(), before);
    auto certificate = with_info(x, [&](std::string s) {
        return replaced(s, "uri=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\"", "uri=\"http://schemas.microsoft.com/office/2006/keyEncryptor/certificate\"");
    });
    EXPECT_EQ(open_reason(certificate, Pw), office::error::reason::unsupported_encryption);
    auto rc2 = with_info(x, [&](std::string s) { return replaced(s, "cipherAlgorithm=\"AES\"", "cipherAlgorithm=\"RC2\""); });
    EXPECT_EQ(open_reason(rc2, Pw), office::error::reason::unsupported_encryption);
    auto cfb = with_info(x, [&](std::string s) { return replaced(s, "cipherChaining=\"ChainingModeCBC\"", "cipherChaining=\"ChainingModeCFB\""); });
    EXPECT_EQ(open_reason(cfb, Pw), office::error::reason::unsupported_encryption);
    auto md5 = with_info(x, [&](std::string s) { return replaced(s, "hashAlgorithm=\"SHA512\"", "hashAlgorithm=\"MD5\""); });
    EXPECT_EQ(open_reason(md5, Pw), office::error::reason::unsupported_encryption);
    auto salt = with_info(x, [&](std::string s) { return replaced(s, "saltSize=\"16\"", "saltSize=\"17\""); });
    EXPECT_EQ(open_reason(salt, Pw), office::error::reason::corrupt);
    // 3.3: extensible (2.3.4.6)
    auto extensible = with_info(x, [&](std::string s) { return s; });
    {
        auto f = sgcl::encoding::compound_file::read(bytes(extensible));
        sgcl::encoding::compound_file_writer w;
        for (const auto& e : f->entries()) {
            if (!e.storage) {
                auto data = f->stream(e.path);
                if (e.path == "EncryptionInfo") {
                    (*data)[0] = std::byte(3);
                    (*data)[2] = std::byte(3);
                }
                ASSERT_TRUE(w.add_stream(e.path, std::move(*data)));
            }
        }
        EXPECT_EQ(open_reason(str(*w.to_bytes()), Pw), office::error::reason::unsupported_encryption);
    }
    EXPECT_EQ(office::detail::key_derivations(), before);
}

// ODF: a manifest naming Blowfish (the legacy form) or a PGP key is
// unsupported_encryption, before a password is asked for; PBKDF2's rounds
// and Argon2id's memory past the options limit_exceeded before any key
// work; a checksum changed: wrong_password; a changed byte under GCM's tag:
// wrong_password ("or damaged": the two look alike)
TEST(OfficeEncryption, OdfRefusals) {
    auto per = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry);
    auto whole = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::whole_package);
    uint64_t before = office::detail::key_derivations();
    auto blowfish = with_manifest(per, [](std::string s) {
        for (size_t at; (at = s.find("http://www.w3.org/2001/04/xmlenc#aes256-cbc")) != std::string::npos;) {
            s.replace(at, std::string("http://www.w3.org/2001/04/xmlenc#aes256-cbc").size(), "Blowfish CFB");
        }
        return s;
    });
    EXPECT_EQ(open_reason(blowfish, sgcl::nullopt), office::error::reason::unsupported_encryption);
    auto pgp = with_manifest(per, [](std::string s) { return replaced(s, "manifest:key-derivation-name=\"PBKDF2\"", "manifest:key-derivation-name=\"PGP\""); });
    EXPECT_EQ(open_reason(pgp, Pw), office::error::reason::unsupported_encryption);
    EXPECT_EQ(open_reason(per, Pw, {.max_iterations = 999}), office::error::reason::limit_exceeded);
    EXPECT_EQ(open_reason(whole, Pw, {.max_argon2_memory_kib = 65535}), office::error::reason::limit_exceeded);
    EXPECT_EQ(open_reason(whole, Pw, {.max_argon2_passes = 2}), office::error::reason::limit_exceeded);
    EXPECT_EQ(open_reason(whole, Pw, {.max_argon2_lanes = 3}), office::error::reason::limit_exceeded);
    EXPECT_EQ(office::detail::key_derivations(), before);
    auto checksum = with_manifest(per, [](std::string s) {
        auto at = s.find("manifest:checksum=\"") + 19;
        s[at] = s[at] == 'A' ? 'B' : 'A';
        return s;
    });
    EXPECT_EQ(open_reason(checksum, Pw), office::error::reason::wrong_password);
    {
        auto z = sgcl::compress::zip::archive::from(bytes(whole));
        std::vector<std::pair<std::string, std::string>> parts;
        for (const auto& e : z->entries()) {
            std::string d = str(*z->read(e));
            if (e.name == "encrypted-package") {
                d[40] ^= 1;
            }
            parts.emplace_back(std::string(e.name.as_string_view()), d);
        }
        EXPECT_EQ(open_reason(package(parts, true), Pw), office::error::reason::wrong_password);
    }
}

namespace {
    // A plain OOXML package of exactly n bytes: its zip comment pads it
    std::string ooxml_of_size(size_t n) {
        auto base = xlsx({{"S", "<sheetData/>"}});
        sgcl::io::buffer b;
        {
            sgcl::compress::zip::writer w{sgcl::io::writer(b)};
            auto z = sgcl::compress::zip::archive::from(bytes(base));
            for (const auto& e : z->entries()) {
                (void)w.add(e.name, z->read(e)->as_slice());
            }
            size_t comment = n - base.size();
            (void)w.set_comment(sgcl::string(std::string(comment, 'c')));
            (void)w.close();
        }
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }
}

// Agile's segments of 4096 bytes (2.3.4.15): packages of 4096 k - 1, 4096 k
// and 4096 k + 1 bytes through encrypt_package and decrypt_package; a
// package of no bytes (StreamSize 0)
TEST(OfficeEncryption, SegmentEdges) {
    for (size_t n : {size_t(4095), size_t(4096), size_t(4097), size_t(8191), size_t(8192), size_t(8193)}) {
        auto plain = ooxml_of_size(n);
        ASSERT_EQ(plain.size(), n);
        auto enc = office::encrypt_package(bytes(plain), pw(Pw), {.spin_count = 10});
        ASSERT_TRUE(enc) << enc.error().message().as_string_view();
        auto dec = office::decrypt_package(enc->as_slice(), pw(Pw));
        ASSERT_TRUE(dec) << dec.error().message().as_string_view();
        EXPECT_EQ(str(*dec), plain) << n;
    }
    auto keys = office::detail::agile_keys(*office::detail::checked_password(pw(Pw).as_span(), true), 10);
    auto empty = office::detail::agile_bytes(*keys, sgcl::vector<std::byte>(8), 0);
    ASSERT_TRUE(empty);
    auto f = sgcl::encoding::compound_file::read(empty->as_slice());
    ASSERT_TRUE(f);
    auto crypt = office::detail::checked_password(pw(Pw).as_span(), false);
    ASSERT_TRUE(crypt);
    auto zero = office::detail::ooxml_decrypt(*f, &*crypt, {}, 1 << 20);
    ASSERT_TRUE(zero) << zero.error().message().as_string_view();
    EXPECT_EQ(zero->size(), 0u);
}

// The public functions' boundaries (DESIGN 408): a plain package, a package
// that is neither OOXML nor ODF, a package encrypted twice, a legacy CFB
TEST(OfficeEncryption, PackageFunctionBoundaries) {
    auto plain = plain_book(office::workbook_format::xlsx);
    auto d = office::decrypt_package(bytes(plain), pw(Pw));
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().why(), office::error::reason::invalid_argument);
    auto ods = plain_book(office::workbook_format::ods);
    EXPECT_EQ(office::decrypt_package(bytes(ods), pw(Pw)).error().why(), office::error::reason::invalid_argument);
    EXPECT_EQ(office::decrypt_package(bytes(std::string("not a package")), pw(Pw)).error().why(), office::error::reason::not_recognized);
    EXPECT_EQ(office::encrypt_package(bytes(std::string("not a package")), pw(Pw)).error().why(), office::error::reason::invalid_argument);
    EXPECT_EQ(office::encrypt_package(bytes(package({{"a.txt", "x"}})), pw(Pw)).error().why(), office::error::reason::invalid_argument);
    EXPECT_EQ(office::encrypt_package(bytes(plain), pw("")).error().why(), office::error::reason::invalid_argument);
    auto once = office::encrypt_package(bytes(ods), pw(Pw), {.spin_count = 10, .odf = office::odf_encryption::per_entry});
    ASSERT_TRUE(once);
    EXPECT_EQ(office::encrypt_package(once->as_slice(), pw(Pw)).error().why(), office::error::reason::invalid_argument);
    // decrypted again: the plain package's cells
    for (auto form : {office::odf_encryption::whole_package, office::odf_encryption::per_entry}) {
        auto e = office::encrypt_package(bytes(ods), pw(Pw), {.spin_count = 10, .odf = form});
        ASSERT_TRUE(e);
        auto back = office::decrypt_package(e->as_slice(), pw(Pw));
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        auto book = office::workbook::from_bytes(back->as_slice());
        ASSERT_TRUE(book);
        EXPECT_EQ(csv_of(*book), BookCsv);
        EXPECT_EQ(office::decrypt_package(e->as_slice(), pw("x")).error().why(), office::error::reason::wrong_password);
    }
    sgcl::encoding::compound_file_writer legacy;
    ASSERT_TRUE(legacy.add_stream("Workbook", sgcl::vector<std::byte>(100)));
    auto xls = str(*legacy.to_bytes());
    EXPECT_EQ(office::decrypt_package(bytes(xls), pw(Pw)).error().why(), office::error::reason::unsupported);
    EXPECT_EQ(open_reason(xls, Pw), office::error::reason::unsupported);
}

// A password is a secret (RULES 3.17, DESIGN 829): the options hold it in a
// secret_text of their own, zeroed when it is let go, never as a view of the
// caller's bytes, and the package functions take it as a secret_text; bytes
// are no password
static_assert(std::is_same_v<decltype(office::sheet_read_options::password), sgcl::optional<sgcl::crypto::secret_text>>);
static_assert(std::is_same_v<decltype(office::workbook_write_options::password), sgcl::optional<sgcl::crypto::secret_text>>);
static_assert(!std::is_invocable_v<decltype([](auto p) -> decltype(office::decrypt_package(sgcl::span<const std::byte>(), p)) { return {}; }),
                                   sgcl::span<const std::byte>>);
static_assert(!std::is_invocable_v<decltype([](auto p) -> decltype(office::encrypt_package(sgcl::span<const std::byte>(), p)) { return {}; }),
                                   sgcl::span<const std::byte>>);

namespace {
    // A package whose entries carry times of their own, a day apart from
    // 2001-02-03 04:05:06 UTC (an even second: a DOS time's resolution is
    // two seconds), and modes of their own, content.xml with the comment
    // given: the source written again entry by entry, the entries' bytes as
    // they are, in the source's order and method
    struct TimedPackage {
        std::string file;
        std::map<std::string, int64_t> times;
        std::map<std::string, uint32_t> modes;
    };

    TimedPackage timed(const std::string& source, std::string_view content_comment = {},
                       const std::vector<std::pair<std::string, std::string>>& more = {}) {
        TimedPackage t;
        const sgcl::vector<std::byte> held = bytes(source);
        auto z = sgcl::compress::zip::archive::from(held);
        EXPECT_TRUE(z);
        if (!z) {
            return t;
        }
        sgcl::io::buffer b;
        {
            sgcl::compress::zip::writer w{sgcl::io::writer(b)};
            int64_t when = 981173106;   // 2001-02-03 04:05:06 UTC
            uint32_t mode = 0600;
            for (const auto& e : z->entries()) {
                auto data = z->read(e);
                EXPECT_TRUE(data);
                sgcl::compress::zip::entry x;
                x.name = e.name;
                x.method = e.method;
                x.modified = sgcl::time::datetime::from_unix(when, sgcl::time::zone::utc());
                x.mode = sgcl::io::permissions(mode);
                if (e.name.as_string_view() == "content.xml") {
                    x.comment = sgcl::string(content_comment);
                }
                t.times[std::string(e.name.as_string_view())] = when;
                t.modes[std::string(e.name.as_string_view())] = mode;
                when += 86400;
                mode ^= 0040;
                if (e.method == sgcl::compress::zip::method::store) {
                    EXPECT_TRUE(sgcl::compress::zip::detail::WriterAccess::add_stored(w, x, data->as_span()));
                    continue;
                }
                auto out = w.create(x);
                EXPECT_TRUE(out);
                auto n = out->write(data->as_span());
                EXPECT_TRUE(n && *n == data->size());
            }
            for (const auto& [name, data] : more) {   // the entries given after the source's, with the writer's own time
                EXPECT_TRUE(w.add(sgcl::string(name), bytes(data)));
            }
            EXPECT_TRUE(w.close());
        }
        auto d = b.data();
        t.file.assign(reinterpret_cast<const char*>(d.data()), d.size());
        return t;
    }

    // A per-entry encrypted ODS of encrypt_package, timed so
    TimedPackage timed_ods(std::string_view content_comment = {}) {
        auto locked = office::encrypt_package(bytes(plain_book(office::workbook_format::ods)), "Tajne1!", {.spin_count = 10});
        EXPECT_TRUE(locked);
        return locked ? timed(str(*locked), content_comment) : TimedPackage{};
    }
}

// The plain package of a per-entry encrypted OpenDocument file is what the
// file would be had it been saved without a password (DESIGN 1111): every
// entry keeps the file's time, mode and comment, the two it writes anew
// (mimetype, the manifest) the file's entries' too, so the same bytes give
// the same package whatever the clock says. Before, the entries were
// written with the time of the call: two calls on either side of a second
// differed (the stage close's sanitizer run, PackageFormsAgree's two forms),
// here two calls ten seconds apart on a manual clock
TEST(OfficeEncryption, DecryptedPackageKeepsTheEntriesTimes) {
    const TimedPackage t = timed_ods();
    ASSERT_FALSE(t.file.empty());
    sgcl::async::manual_clock clock;
    clock.install();
    auto first = office::decrypt_package(bytes(t.file), "Tajne1!");
    clock.advance(std::chrono::seconds(10));
    auto second = office::decrypt_package(bytes(t.file), "Tajne1!");
    clock.uninstall();
    ASSERT_TRUE(first) << first.error().message().as_string_view();
    ASSERT_TRUE(second);
    EXPECT_EQ(str(*first), str(*second));
    auto z = sgcl::compress::zip::archive::from(first->as_slice());
    ASSERT_TRUE(z);
    size_t seen = 0;
    for (const auto& e : z->entries()) {
        const std::string name(e.name.as_string_view());
        ASSERT_TRUE(t.times.contains(name)) << name;
        EXPECT_EQ(e.modified.unix_seconds(), t.times.at(name)) << name;
        EXPECT_EQ(uint32_t(e.mode) & 0777, t.modes.at(name)) << name;
        ++seen;
    }
    EXPECT_EQ(seen, t.times.size());
    // and it still reads as the book it was
    auto book = office::workbook::from_bytes(first->as_slice());
    ASSERT_TRUE(book);
    EXPECT_EQ(csv_of(*book), BookCsv);
}

// An entry's comment goes into the plain package as the file has it (a
// valid UTF-8 one, kept through the rebuild); a name or comment that is not
// UTF-8 while the entry's UTF-8 flag says it is (APPNOTE 4.4.4: bit 11, the
// name and the comment in UTF-8) is the zip's damage: corrupt, the entry
// named (DESIGN 1111, round 1), never the writer's refusal answered as io
TEST(OfficeEncryption, AnEntryCommentIsKeptOrItsDamageIsCorrupt) {
    const std::string comment = "\xC3\xA9 kept";   // "é kept": the writer sets the UTF-8 flag for it
    const TimedPackage t = timed_ods(comment);
    ASSERT_FALSE(t.file.empty());
    auto plain = office::decrypt_package(bytes(t.file), "Tajne1!");
    ASSERT_TRUE(plain) << plain.error().message().as_string_view();
    auto z = sgcl::compress::zip::archive::from(plain->as_slice());
    ASSERT_TRUE(z);
    size_t commented = 0;
    for (const auto& e : z->entries()) {
        if (e.name.as_string_view() == "content.xml") {
            EXPECT_EQ(e.comment.as_string_view(), comment);
            ++commented;
        } else {
            EXPECT_TRUE(e.comment.empty()) << e.name.as_string_view();
        }
    }
    EXPECT_EQ(commented, 1u);
    // the comment stands once in the file, in content.xml's central record:
    // its second byte changed, the flag still set, it is no UTF-8
    std::string damaged = t.file;
    const size_t at = damaged.find(comment);
    ASSERT_NE(at, std::string::npos);
    ASSERT_EQ(damaged.find(comment, at + 1), std::string::npos);
    damaged[at + 1] = 'A';
    auto refused = office::decrypt_package(bytes(damaged), "Tajne1!");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().why(), office::error::reason::corrupt) << refused.error().message().as_string_view();
    EXPECT_EQ(refused.error().part(), "content.xml");
}

namespace {
    const std::string OdsMedia = "application/vnd.oasis.opendocument.spreadsheet";

    // ODF 1.3 Part 2, 3.3: the "mimetype" file is the first of the zip, not
    // compressed, with no extra field in its header, so that the name stands
    // at 30 and the media type at 38; its sizes in that header (no data
    // descriptor: a reader at the fixed offsets learns the length there).
    // "" when the package meets it, else what differs (APPNOTE 4.3.7's local
    // header: the flags at 6, the method at 8, the sizes at 18 and 22, the
    // name's length at 26, the extra field's at 28, the name at 30)
    std::string mimetype_form(const std::string& file, std::string_view media) {
        auto u16 = [&](size_t at) {
            return unsigned(uint8_t(file[at])) | unsigned(uint8_t(file[at + 1])) << 8;
        };
        auto u32 = [&](size_t at) {
            return uint32_t(u16(at)) | uint32_t(u16(at + 2)) << 16;
        };
        if (file.size() < 38 + media.size() || file.compare(0, 4, std::string_view("PK\x03\x04", 4)) != 0) {
            return "no local header at 0";
        }
        if (u16(26) != 8 || file.compare(30, 8, "mimetype") != 0) {
            return "the first entry is not mimetype";
        }
        if (u16(8) != 0) {
            return "method " + std::to_string(u16(8));
        }
        if (u16(6) & 8) {
            return "a data descriptor";
        }
        if (u16(28) != 0) {
            return "an extra field of " + std::to_string(u16(28)) + " bytes";
        }
        if (u32(18) != media.size() || u32(22) != media.size()) {
            return "the sizes " + std::to_string(u32(18)) + ", " + std::to_string(u32(22));
        }
        if (file.compare(38, media.size(), media) != 0) {
            return "not the media type at 38";
        }
        return {};
    }

    // The package with one more entry whose name the zip writer refuses
    // (it leaves the package): written under a stand-in of the name's
    // length, which stands nowhere else in the file, then renamed in its
    // local and its central record (no CRC covers a name)
    std::string with_entry_named(const std::string& source, const std::string& name) {
        std::string stand_in;
        for (size_t i = 0; i < name.size(); ++i) {
            stand_in += "Zq7Wk9Xj"[i % 8];
        }
        std::string file = timed(source, {}, {{stand_in, "x"}}).file;
        size_t seen = 0;
        for (size_t at = file.find(stand_in); at != std::string::npos; at = file.find(stand_in, at + 1)) {
            file.replace(at, name.size(), name);
            ++seen;
        }
        EXPECT_EQ(seen, 2u);
        return file;
    }

    // Each entry's time, mode and comment, by name
    std::map<std::string, std::tuple<int64_t, uint32_t, std::string>> entry_times(const sgcl::vector<std::byte>& file) {
        std::map<std::string, std::tuple<int64_t, uint32_t, std::string>> out;
        auto z = sgcl::compress::zip::archive::from(file);
        EXPECT_TRUE(z);
        if (z) {
            for (const auto& e : z->entries()) {
                out[std::string(e.name.as_string_view())] = {e.modified.unix_seconds(), uint32_t(e.mode) & 0777, std::string(e.comment.as_string_view())};
            }
        }
        return out;
    }
}

// Every OpenDocument package the library writes has its mimetype entry in
// the form ODF 1.3 Part 2, 3.3 requires (the media type at 38): the ODS
// writer, plain and with a password in both forms (encrypt_package's path),
// encrypt_package in both forms on a package whose entries' times the
// extended timestamp holds, and decrypt_package's plain package of such a
// file (per entry, written anew; the whole package form gives back the
// package it holds). Python's zipfile, reading the local header, agrees.
// Before (235df5a29) the ODS writer alone met it, by a time before 1970;
// encrypt_package wrote the mimetype with zip::entry's default time and
// decrypt_package with the file's, each with a 9-byte extended timestamp in
// its local header, the media type at 47
TEST(OfficeEncryption, EveryOdfPackageWrittenHasTheMimetypeAtItsFixedOffsets) {
    const std::string plain = plain_book(office::workbook_format::ods);
    const TimedPackage source = timed(plain);
    const TimedPackage locked = timed_ods();
    ASSERT_FALSE(source.file.empty());
    ASSERT_FALSE(locked.file.empty());
    std::vector<std::pair<std::string, std::string>> written;
    written.emplace_back("the ODS writer", plain);
    written.emplace_back("the ODS writer, per entry", encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry));
    written.emplace_back("the ODS writer, whole package", encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::whole_package));
    for (auto form : {office::odf_encryption::per_entry, office::odf_encryption::whole_package}) {
        auto e = office::encrypt_package(bytes(source.file), pw(Pw), {.spin_count = 10, .odf = form});
        ASSERT_TRUE(e) << e.error().message().as_string_view();
        written.emplace_back(form == office::odf_encryption::per_entry ? "encrypt_package, per entry" : "encrypt_package, whole package", str(*e));
    }
    auto d = office::decrypt_package(bytes(locked.file), "Tajne1!");
    ASSERT_TRUE(d) << d.error().message().as_string_view();
    written.emplace_back("decrypt_package, per entry", str(*d));
    auto w = office::decrypt_package(bytes(written[2].second), pw(Pw));
    ASSERT_TRUE(w) << w.error().message().as_string_view();
    written.emplace_back("decrypt_package, whole package", str(*w));
    for (const auto& [what, file] : written) {
        EXPECT_EQ(mimetype_form(file, OdsMedia), "") << what;
    }
    if (python().empty()) {
        GTEST_SKIP() << "no ~/Programming/oracles/venv-g14: the bytes checked, Python's zipfile not run";
    }
    sgcl_test::TempDir dir("office-mimetype");
    std::string files;
    std::string expected;
    std::string hex;
    for (unsigned char c : OdsMedia) {
        hex += "0123456789abcdef"[c >> 4];
        hex += "0123456789abcdef"[c & 15];
    }
    for (size_t i = 0; i < written.size(); ++i) {
        const fs::path p = dir.path() / (std::to_string(i) + ".ods");
        put(p, written[i].second);
        files += " " + q(p.string());
        expected += "mimetype 0 0 0 " + hex + "\n";   // first, stored, no extra field in its local header, at 0
    }
    auto r = py("zip_head_oracle.py", files);
    EXPECT_EQ(r.out, expected);
}

// encrypt_package's OpenDocument path keeps the source's entries' times,
// modes and comments, as decrypt_package does (DESIGN 1111): per entry
// every entry, encrypted or not; the whole package form its mimetype and
// manifest, and its own encrypted-package entry takes the manifest's time,
// mode 0644, no comment. Two calls ten seconds apart on a manual clock give
// the same entries, and encrypt then decrypt gives every entry back as the
// source has it (the whole package form the source's bytes). Before
// (235df5a29) the encrypted entries carried zip::entry's default time and
// META-INF's the clock's, the modes 0644, the comments dropped
TEST(OfficeEncryption, EncryptedPackageKeepsTheEntriesTimes) {
    const std::string comment = "\xC3\xA9 kept";
    const TimedPackage source = timed(plain_book(office::workbook_format::ods), comment);
    ASSERT_FALSE(source.file.empty());
    const auto expected = entry_times(bytes(source.file));
    ASSERT_EQ(expected.size(), source.times.size());
    ASSERT_EQ(std::get<2>(expected.at("content.xml")), comment);
    for (auto form : {office::odf_encryption::per_entry, office::odf_encryption::whole_package}) {
        const bool whole = form == office::odf_encryption::whole_package;
        sgcl::async::manual_clock clock;
        clock.install();
        auto first = office::encrypt_package(bytes(source.file), "Tajne1!", {.spin_count = 10, .odf = form});
        clock.advance(std::chrono::seconds(10));
        auto second = office::encrypt_package(bytes(source.file), "Tajne1!", {.spin_count = 10, .odf = form});
        clock.uninstall();
        ASSERT_TRUE(first) << first.error().message().as_string_view();
        ASSERT_TRUE(second);
        const auto got = entry_times(*first);
        EXPECT_EQ(got, entry_times(*second));
        if (whole) {
            ASSERT_EQ(got.size(), 3u);
            EXPECT_EQ(got.at("mimetype"), expected.at("mimetype"));
            EXPECT_EQ(got.at("META-INF/manifest.xml"), expected.at("META-INF/manifest.xml"));
            EXPECT_EQ(got.at("encrypted-package"), std::make_tuple(source.times.at("META-INF/manifest.xml"), 0644u, std::string()));
        } else {
            EXPECT_EQ(got, expected);
        }
        auto back = office::decrypt_package(first->as_slice(), "Tajne1!");
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        if (whole) {
            EXPECT_EQ(str(*back), source.file);
        } else {
            EXPECT_EQ(entry_times(*back), expected);
        }
        auto book = office::workbook::from_bytes(back->as_slice());
        ASSERT_TRUE(book);
        EXPECT_EQ(csv_of(*book), BookCsv);
    }
}

// An entry that encrypt_package or decrypt_package would write again but
// the zip writer cannot take as the file has it is the file's damage:
// corrupt with the entry named, before anything is written (DESIGN 1148),
// never the writer's refusal answered as io. A name that leaves the package
// (APPNOTE 4.4.17: no leading slash, '/' the separator; '..' above its
// start) and a comment that is not UTF-8 under the UTF-8 flag. The whole
// package form keeps every entry but the mimetype and the manifest inside,
// as given: there such an entry encrypts and comes back. Before
// (235df5a29) the names answered io ("the file or the stream failed") on
// both paths, and encrypt_package dropped the damaged comment and wrote
// the package
TEST(OfficeEncryption, AnEntryTheWriterCannotTakeIsCorrupt) {
    const std::string plain = plain_book(office::workbook_format::ods);
    auto locked = office::encrypt_package(bytes(plain), "Tajne1!", {.spin_count = 10});
    ASSERT_TRUE(locked);
    for (const std::string name : {"../x", "/abs", "a\\b"}) {
        auto d = office::decrypt_package(bytes(with_entry_named(str(*locked), name)), "Tajne1!");
        ASSERT_FALSE(d) << name;
        EXPECT_EQ(d.error().why(), office::error::reason::corrupt) << d.error().message().as_string_view();
        EXPECT_EQ(d.error().part(), name);
        const std::string damaged = with_entry_named(plain, name);
        auto e = office::encrypt_package(bytes(damaged), "Tajne1!", {.spin_count = 10});
        ASSERT_FALSE(e) << name;
        EXPECT_EQ(e.error().why(), office::error::reason::corrupt) << e.error().message().as_string_view();
        EXPECT_EQ(e.error().part(), name);
        auto kept = office::encrypt_package(bytes(damaged), "Tajne1!", {.odf = office::odf_encryption::whole_package});
        ASSERT_TRUE(kept) << kept.error().message().as_string_view();
        auto back = office::decrypt_package(kept->as_slice(), "Tajne1!");
        ASSERT_TRUE(back);
        EXPECT_EQ(str(*back), damaged);
    }
    // content.xml's comment, its second byte changed in the central record,
    // the UTF-8 flag still set
    const std::string comment = "\xC3\xA9 kept";
    std::string damaged = timed(plain, comment).file;
    const size_t at = damaged.find(comment);
    ASSERT_NE(at, std::string::npos);
    ASSERT_EQ(damaged.find(comment, at + 1), std::string::npos);
    damaged[at + 1] = 'A';
    auto e = office::encrypt_package(bytes(damaged), "Tajne1!", {.spin_count = 10});
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().why(), office::error::reason::corrupt) << e.error().message().as_string_view();
    EXPECT_EQ(e.error().part(), "content.xml");
    auto kept = office::encrypt_package(bytes(damaged), "Tajne1!", {.odf = office::odf_encryption::whole_package});
    ASSERT_TRUE(kept) << kept.error().message().as_string_view();
}

namespace {
    // The file with every run of n placeholders (a name's or a comment's,
    // ASCII, so the writer set no UTF-8 flag) made n bytes of 0xB0: code
    // page 437's U+2591, which zip::entry gives as three bytes of UTF-8;
    // `runs` the runs expected (a name stands in two records, a comment in
    // the central one alone)
    std::string as_cp437(std::string file, char placeholder, size_t n, size_t runs) {
        const std::string run(n, placeholder);
        size_t seen = 0;
        for (size_t at = file.find(run); at != std::string::npos; at = file.find(run, at + n)) {
            file.replace(at, n, std::string(n, '\xB0'));
            ++seen;
        }
        EXPECT_EQ(seen, runs);
        return file;
    }

    std::string u2591(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "\xE2\x96\x91";
        }
        return s;
    }
}

// An entry without the UTF-8 flag has its name and comment read as code
// page 437 and given as UTF-8 (zip::entry), up to three bytes a byte: 30000
// bytes of 0xB0 are 90000 bytes, past the 65535 a zip record holds. The
// data is valid, but neither call can write the entry back as it reads it:
// unsupported with the entry named, before anything is written (DESIGN
// 1148, round 1; the coordinator's decision), never the zip writer's
// refusal answered as io. The whole package form keeps such an entry
// inside as it is. On 62d1706a9 both calls answered io (and on 235df5a29
// encrypt_package dropped the comment and wrote the package)
TEST(OfficeEncryption, AnEntryTooLongToWriteBackIsUnsupported) {
    const size_t n = 30000;
    const std::string plain = plain_book(office::workbook_format::ods);
    // content.xml's comment
    const std::string commented = as_cp437(timed(plain, std::string(n, 'q')).file, 'q', n, 1);
    auto e = office::encrypt_package(bytes(commented), "Tajne1!", {.spin_count = 10});
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().why(), office::error::reason::unsupported) << e.error().message().as_string_view();
    EXPECT_EQ(e.error().part(), "content.xml");
    auto whole = office::encrypt_package(bytes(commented), "Tajne1!", {.odf = office::odf_encryption::whole_package});
    ASSERT_TRUE(whole) << whole.error().message().as_string_view();
    auto back = office::decrypt_package(whole->as_slice(), "Tajne1!");
    ASSERT_TRUE(back);
    EXPECT_EQ(str(*back), commented);
    auto locked = office::encrypt_package(bytes(plain), "Tajne1!", {.spin_count = 10});
    ASSERT_TRUE(locked);
    const std::string locked_commented = as_cp437(timed(str(*locked), std::string(n, 'q')).file, 'q', n, 1);
    auto d = office::decrypt_package(bytes(locked_commented), "Tajne1!");
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().why(), office::error::reason::unsupported) << d.error().message().as_string_view();
    EXPECT_EQ(d.error().part(), "content.xml");
    // a name of 30000 bytes of 0xB0, in its local and central records
    const std::string name = u2591(n);
    const std::string named = as_cp437(timed(plain, {}, {{std::string(n, 'w'), "x"}}).file, 'w', n, 2);
    e = office::encrypt_package(bytes(named), "Tajne1!", {.spin_count = 10});
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().why(), office::error::reason::unsupported) << e.error().message().as_string_view();
    EXPECT_TRUE(e.error().part() == name);
    const std::string locked_named = as_cp437(timed(str(*locked), {}, {{std::string(n, 'w'), "x"}}).file, 'w', n, 2);
    d = office::decrypt_package(bytes(locked_named), "Tajne1!");
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().why(), office::error::reason::unsupported) << d.error().message().as_string_view();
    EXPECT_TRUE(d.error().part() == name);
    // at the edge: 21845 bytes of 0xB0 are 65535 of UTF-8, which the record holds
    const std::string edge = as_cp437(timed(plain, std::string(21845, 'q')).file, 'q', 21845, 1);
    auto fits = office::encrypt_package(bytes(edge), "Tajne1!", {.spin_count = 10});
    ASSERT_TRUE(fits) << fits.error().message().as_string_view();
    auto z = sgcl::compress::zip::archive::from(*fits);
    ASSERT_TRUE(z);
    auto content = z->find("content.xml");
    ASSERT_TRUE(content);
    EXPECT_EQ(content->comment.as_string_view(), u2591(21845));
}

// The forms of the package functions (DESIGN 829): bytes without an owner (a
// span, copied once) and every member of the bytes family (a vector, a
// string, a slice, read where they lie) give the same package; the password a
// secret_text, made from a literal or from text, and the options' password
// a secret of its own, so the text it was made of need not outlive it
TEST(OfficeEncryption, PackageFormsAgree) {
    for (auto f : {office::workbook_format::xlsx, office::workbook_format::ods}) {
        const std::string plain = plain_book(f);
        const sgcl::vector<std::byte> held = bytes(plain);
        const sgcl::string text(plain);
        const sgcl::span<const std::byte> view(reinterpret_cast<const std::byte*>(plain.data()), plain.size());
        const office::workbook_write_options o{.spin_count = 10};
        auto from_span = office::encrypt_package(view, "Tajne1!", o);
        auto from_vector = office::encrypt_package(held, pw("Tajne1!"), o);
        auto from_string = office::encrypt_package(text, pw("Tajne1!"), o);
        auto from_slice = office::encrypt_package(held.as_slice(), sgcl::crypto::secret_text("Tajne1!"), o);
        ASSERT_TRUE(from_span && from_vector && from_string && from_slice);
        for (const auto* e : {&*from_span, &*from_vector, &*from_string, &*from_slice}) {
            const std::string locked = str(*e);
            const sgcl::span<const std::byte> locked_view(reinterpret_cast<const std::byte*>(locked.data()), locked.size());
            auto a = office::decrypt_package(locked_view, "Tajne1!");
            auto b = office::decrypt_package(e->as_slice(), pw("Tajne1!"));
            auto c = office::decrypt_package(sgcl::string(locked), pw("Tajne1!"));
            ASSERT_TRUE(a && b && c);
            EXPECT_EQ(str(*a), str(*b));
            EXPECT_EQ(str(*a), str(*c));
            auto book = office::workbook::from_bytes(a->as_slice());
            ASSERT_TRUE(book);
            EXPECT_EQ(csv_of(*book), BookCsv);
            EXPECT_EQ(office::decrypt_package(locked_view, "tajne1!").error().why(), office::error::reason::wrong_password);
            // the read options' password outlives the text it was made of
            office::sheet_read_options r;
            {
                std::string typed = "Tajne1!";
                r.password = sgcl::crypto::secret_text(std::string_view(typed));
                typed.assign(typed.size(), 'x');
            }
            auto opened = office::workbook::from_bytes(e->as_slice(), r);
            ASSERT_TRUE(opened) << opened.error().message().as_string_view();
            EXPECT_EQ(csv_of(*opened), BookCsv);
        }
    }
    // an empty span is no package
    EXPECT_EQ(office::decrypt_package(sgcl::span<const std::byte>(), "Tajne1!").error().why(), office::error::reason::not_recognized);
    EXPECT_EQ(office::encrypt_package(sgcl::span<const std::byte>(), "Tajne1!").error().why(), office::error::reason::invalid_argument);
}

// msoffcrypto-tool: decrypts our agile files to our plain package byte for
// byte; what it encrypts we decrypt to its input; Office's agile sample and
// the standard one (MS-OFFCRYPTO 2.3.4.5) decrypt to what it gives
TEST(OfficeEncryption, Msoffcrypto) {
    SKIP_WITHOUT_PYTHON();
    sgcl_test::TempDir dir("office-crypto");
    auto plain = big_plain_xlsx();
    ASSERT_GT(plain.size(), 4096u);
    for (const auto& password : {Pw, Polish}) {
        auto ours = office::encrypt_package(bytes(plain), pw(password));
        ASSERT_TRUE(ours);
        put(dir.path() / "ours.xlsx", str(*ours));
        ASSERT_TRUE(msoffcrypto("decrypt", dir.path() / "ours.xlsx", dir.path() / "ours-plain.xlsx", password));
        EXPECT_EQ(slurp(dir.path() / "ours-plain.xlsx"), plain);
        put(dir.path() / "plain.xlsx", plain);
        ASSERT_TRUE(msoffcrypto("encrypt", dir.path() / "plain.xlsx", dir.path() / "theirs.xlsx", password));
        auto theirs = slurp(dir.path() / "theirs.xlsx");
        auto back = office::decrypt_package(bytes(theirs), pw(password));
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        EXPECT_EQ(str(*back), plain);
        EXPECT_EQ(read_csv(theirs, password), BookCsv);
    }
    const char* home = std::getenv("HOME");
    fs::path samples = fs::path(home ? home : "") / "Programming/oracles/office-samples";
    for (const char* name : {"example_password.xlsx", "example_password.docx", "ecma376standard_password.docx"}) {
        fs::path p = samples / name;
        if (!fs::exists(p)) {
            continue;
        }
        ASSERT_TRUE(msoffcrypto("decrypt", p, dir.path() / "sample-plain", Pw));
        auto ours = office::decrypt_package(bytes(slurp(p)), pw(Pw));
        ASSERT_TRUE(ours) << name << ": " << ours.error().message().as_string_view();
        EXPECT_EQ(str(*ours), slurp(dir.path() / "sample-plain")) << name;
    }
    if (fs::exists(samples / "example_password.xlsx")) {
        auto book = office::workbook::open(sgcl::string((samples / "example_password.xlsx").string()), {.password = pw(Pw)});
        ASSERT_TRUE(book) << book.error().message().as_string_view();
        EXPECT_GE(book->sheet_count(), 1u);
        EXPECT_EQ(office::workbook::open(sgcl::string((samples / "example_password.xlsx").string()), {.password = pw("x")}).error().why(),
                  office::error::reason::wrong_password);
    }
}

// LibreOffice opens what we write with the password (XLSX agile, ODS in
// both forms): the same cells through its CSV
TEST(OfficeEncryption, LibreOfficeReadsOurs) {
    SKIP_WITHOUT_LIBREOFFICE();
    sgcl_test::TempDir dir("office-lo-crypto");
    LibreOffice lo(dir.path());
    struct Case {
        const char* name;
        office::workbook_format format;
        office::odf_encryption odf;
        std::string password;
    };
    for (const auto& c : {Case{"ours.xlsx", office::workbook_format::xlsx, {}, Pw}, Case{"ours-pl.xlsx", office::workbook_format::xlsx, {}, Polish},
                          Case{"default.ods", office::workbook_format::ods, office::workbook_write_options{}.odf, Pw},
                          Case{"whole.ods", office::workbook_format::ods, office::odf_encryption::whole_package, Pw},
                          Case{"per.ods", office::workbook_format::ods, office::odf_encryption::per_entry, Polish}}) {
        put(dir.path() / c.name, encrypted_book(c.format, c.password, 100000, c.odf));
        std::string log;
        ASSERT_TRUE(lo.convert(dir.path() / c.name, dir.path() / "out.csv", Csv, CsvOptions, c.password, "", log)) << c.name << ": " << log;
        EXPECT_EQ(csv_lines(slurp(dir.path() / "out.csv")), BookCsv) << c.name;
    }
}

// What LibreOffice writes with a password we open: XLSX (standard
// encryption, MS-OFFCRYPTO 2.3.4.5), ODS in its default whole-package form
// (Argon2id, AES-256-GCM) and in its ODF 1.3 mode per entry (PBKDF2,
// AES-256-CBC, sha256-1k)
TEST(OfficeEncryption, ReadsLibreOffice) {
    SKIP_WITHOUT_LIBREOFFICE();
    sgcl_test::TempDir dir("office-lo-crypto2");
    put(dir.path() / "in.csv", BookCsv);
    for (int version : {0, 10}) {
        LibreOffice lo(dir.path() / ("v" + std::to_string(version)), version);
        std::string log;
        for (const auto& password : {Pw, Polish}) {
            if (version == 0) {
                ASSERT_TRUE(lo.convert(dir.path() / "in.csv", dir.path() / "lo.xlsx", "Calc MS Excel 2007 XML", "", "", password, log)) << log;
                auto x = slurp(dir.path() / "lo.xlsx");
                EXPECT_EQ(x.substr(0, 4), "\xD0\xCF\x11\xE0");
                EXPECT_EQ(read_csv(x, password), BookCsv);
                EXPECT_EQ(open_reason(x, std::string("x")), office::error::reason::wrong_password);
            }
            ASSERT_TRUE(lo.convert(dir.path() / "in.csv", dir.path() / "lo.ods", "calc8", "", "", password, log)) << log;
            auto o = slurp(dir.path() / "lo.ods");
            auto z = sgcl::compress::zip::archive::from(bytes(o));
            ASSERT_TRUE(z);
            EXPECT_EQ(bool(z->find("encrypted-package")), version == 0) << version;
            EXPECT_EQ(read_csv(o, password), BookCsv) << version;
            EXPECT_EQ(open_reason(o, std::string("x")), office::error::reason::wrong_password);
            auto plain = office::decrypt_package(bytes(o), pw(password));
            ASSERT_TRUE(plain) << plain.error().message().as_string_view();
        }
    }
}

namespace {
    // A workbook of n rows written encrypted (XLSX, a spin count of 1): the
    // package's bytes, as the meter sees them
    std::string encrypted_rows(size_t n) {
        sgcl::io::buffer out;
        {
            office::workbook_write_options o;
            o.password = pw(Pw);
            o.spin_count = 1;
            auto w = office::workbook_writer::create(sgcl::io::writer(out), o);
            (void)w->add_sheet("S");
            for (size_t i = 0; i < n; ++i) {
                (void)w->write_row({sgcl::string("row " + std::to_string(i) + " " + std::string(40, char('a' + i % 26))), double(i) * 1.5});
            }
            (void)w->close();
        }
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // the package in a managed vector, made before the meter starts: the
    // decryption is measured, not the test's copy of its input
    sgcl::vector<std::byte> encrypted_package(size_t n) {
        return bytes(encrypted_rows(n));
    }

    bool decrypt(const sgcl::vector<std::byte>& file) {
        auto d = office::decrypt_package(file, pw(Pw), {});
        return d.has_value();
    }

    bool write_encrypted(size_t n) {
        return !encrypted_rows(n).empty();
    }

}

// Memory (DESIGN 566 point 4), measured in Debug 2026-10-19 (n = 20 000
// rows of a 40-character text and a number; the package about 17 bytes a
// row). Decrypting keeps the plain package in one managed buffer of its
// size: 17.6 B a row managed (bound 32), nothing a row unmanaged (bound 8).
// The encrypted package is made before the meter starts: since bytes() is
// a managed copy (7cb00b4a2, DESIGN 829) a copy made in the measured call
// counted the input once more, 35.2 B a row; made before it, 17.7 B a row
// (2026-11-01, DESIGN 934; the line "decrypt:" prints it).
// Writing encrypted gathers the compressed package in one buffer and
// encrypts it in place: managed 474.4 B a row against 456.5 B a row of the
// same rows written plain (the caller's rows and the shared strings; the
// encryption adds the package's bytes once), bound 512; unmanaged 17.7 B
// against 17.5 plain, bound 32
TEST(OfficeEncryptionMemory, PackageBytes) {
    const auto d = memory_linearity::measure(encrypted_package, decrypt, memory_linearity::Options{.n = 20000, .peak_per_unit = 32, .allocated_per_unit = 64});
    if (d.skipped) {
        GTEST_SKIP() << d.reason;   // managed memory: Debug only, as EXPECT_MEMORY_LINEAR skips
    }
    std::printf("decrypt: %s", d.describe().c_str());
    EXPECT_TRUE(d.ok) << d.describe();
    EXPECT_MEMORY_LINEAR(encrypted_package, decrypt,
                         memory_linearity::Options{.n = 20000, .peak_per_unit = 8, .allocated_per_unit = 16, .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, write_encrypted, memory_linearity::Options{.n = 20000, .peak_per_unit = 512, .allocated_per_unit = 768});
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, write_encrypted,
                         memory_linearity::Options{.n = 20000, .peak_per_unit = 32, .allocated_per_unit = 256, .which = memory_linearity::memory::unmanaged});
}

namespace {
    std::string unhex(std::string_view h) {
        std::string out;
        for (size_t i = 0; i + 1 < h.size();) {
            if (h[i] == ' ' || h[i] == '\n') {
                ++i;
                continue;
            }
            out += char(std::stoi(std::string(h.substr(i, 2)), nullptr, 16));
            i += 2;
        }
        return out;
    }

    // A compound file of the descriptor and a package of one block
    std::string with_descriptor(const std::string& info) {
        sgcl::encoding::compound_file_writer w;
        sgcl::vector<std::byte> i(info.size());
        std::memcpy(i.data(), info.data(), info.size());
        EXPECT_TRUE(w.add_stream("EncryptionInfo", std::move(i)));
        sgcl::vector<std::byte> p(8 + 16);
        p[0] = std::byte(16);
        EXPECT_TRUE(w.add_stream("EncryptedPackage", std::move(p)));
        return str(*w.to_bytes());
    }
}

// MS-OFFCRYPTO's own descriptors: 3.8's standard EncryptionInfo (AES-128,
// SHA-1, the verifier of 3.7) and 3.11's agile one, byte for byte as the
// dumps give them, read as encryption the module opens (no password:
// password_required; a password the verifier refuses: wrong_password); 3.11
// with its spinCount past the limit: limit_exceeded, the count read
TEST(OfficeEncryption, SpecDescriptors) {
    std::string standard = unhex(
        "03 00 02 00 24 00 00 00 A4 00 00 00 24 00 00 00"
        "00 00 00 00 0E 66 00 00 04 80 00 00 80 00 00 00"
        "18 00 00 00 E0 BC 3B 07 00 00 00 00 4D 00 69 00"
        "63 00 72 00 6F 00 73 00 6F 00 66 00 74 00 20 00"
        "45 00 6E 00 68 00 61 00 6E 00 63 00 65 00 64 00"
        "20 00 52 00 53 00 41 00 20 00 61 00 6E 00 64 00"
        "20 00 41 00 45 00 53 00 20 00 43 00 72 00 79 00"
        "70 00 74 00 6F 00 67 00 72 00 61 00 70 00 68 00"
        "69 00 63 00 20 00 50 00 72 00 6F 00 76 00 69 00"
        "64 00 65 00 72 00 20 00 28 00 50 00 72 00 6F 00"
        "74 00 6F 00 74 00 79 00 70 00 65 00 29 00 00 00"
        "10 00 00 00 92 25 50 F6 B6 4F FE 5B D3 96 DF 5E"
        "E9 17 DA 3A BF 86 E1 8F 64 9D 17 D0 A5 41 D9 45"
        "CE FD 96 0C 14 00 00 00 12 FF DC 88 A1 BD 26 23"
        "59 32 27 1F 73 0B 8F 79 4E 45 DA B3 AB 08 04 F4"
        "0B B9 50 46 D3 91 41 84");
    ASSERT_EQ(standard.size(), 0x18F8u - 0x1800u);
    auto s = with_descriptor(standard);
    EXPECT_EQ(open_reason(s, sgcl::nullopt), office::error::reason::password_required);
    EXPECT_EQ(open_reason(s, std::string("not the password")), office::error::reason::wrong_password);
    EXPECT_EQ(open_reason(s, std::string("not the password"), {.max_spin_count = 49999}), office::error::reason::limit_exceeded);   // its 50 000 rounds
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
        "<encryption xmlns=\"http://schemas.microsoft.com/office/2006/encryption\" xmlns:p=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\">"
        "<keyData saltSize=\"16\" blockSize=\"16\" keyBits=\"128\" hashSize=\"20\" cipherAlgorithm=\"AES\" cipherChaining=\"ChainingModeCBC\" hashAlgorithm=\"SHA1\" "
        "saltValue=\"/a4iWqPyIvE2cUolJMKrIw==\"/><dataIntegrity encryptedHmacKey=\"uwpAEFW1hQyD2O01kz1lhjevNw0ECyAA0u2OxDygsfY=\" "
        "encryptedHmacValue=\"uf6HbJjtryJOjSFqrkqkNQY9NjNQUPI+xck8Q8y4mko=\"/><keyEncryptors><keyEncryptor uri=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\">"
        "<p:encryptedKey spinCount=\"100000\" saltSize=\"16\" blockSize=\"16\" keyBits=\"128\" hashSize=\"20\" cipherAlgorithm=\"AES\" cipherChaining=\"ChainingModeCBC\" "
        "hashAlgorithm=\"SHA1\" saltValue=\"pps6B1bmqCFXgopsm1rWnQ==\" encryptedVerifierHashInput=\"JYU4Q0u2BhqzQA5D4J/voA==\" "
        "encryptedVerifierHashValue=\"eB2jX5mvhBJ+9O7ffC+6X2Mydz2glHOXx0T9Pn6nK+w=\" encryptedKeyValue=\"2F86HG+xV3nGa27DElgqgw==\"/></keyEncryptor></keyEncryptors></encryption>";
    std::string agile = unhex("04 00 04 00 40 00 00 00") + xml;
    ASSERT_EQ(agile.size(), 0x421u);   // the dump's length (0x000 to 0x420)
    auto a = with_descriptor(agile);
    EXPECT_EQ(open_reason(a, sgcl::nullopt), office::error::reason::password_required);
    EXPECT_EQ(open_reason(a, std::string("not the password"), {.max_spin_count = 100000}), office::error::reason::wrong_password);
    EXPECT_EQ(open_reason(a, std::string("not the password"), {.max_spin_count = 99999}), office::error::reason::limit_exceeded);
}
// A reproducer for the coordinator (not a test of this package): in Debug,
// about one run in three of this case (and of OfficeEncryptionMemory.
// PackageBytes) stops at the collector's assertion
// `ObjectPoolAllocatorBase::rebuild_free_bitmap(page)` (collector.cpp,
// _take_released) while workbook_writer::close() destroys its shared
// strings after the agile encryption; plain writes, encrypted ODS writes,
// encrypt_package and agile_write alone followed by the same destruction do
// not stop (2026-10-19, c1-office-enc progress file, finding F6). The engine
// is not this package's to change: run with --gtest_also_run_disabled_tests
TEST(OfficeEncryptionEngine, DISABLED_CloseAfterAgileEncryption) {
    for (int i = 0; i < 6; ++i) {
        EXPECT_TRUE(write_encrypted(80000));
    }
}

namespace {
    // A version 4 compound file of the review's C1 probe 2: the root's mini
    // stream of 2^64 - 128 bytes over one sector, a stream `name` of 100
    // bytes at mini sector 1000 (tests/encoding/compound_file.cpp builds the
    // same; here the stream is EncryptionInfo, which an open reads first)
    std::string v4_mini_probe(const char* name) {
        const size_t S = 4096;
        std::string b(5 * S, '\0');
        auto p16 = [&](size_t at, uint32_t v) {
            b[at] = char(v);
            b[at + 1] = char(v >> 8);
        };
        auto p32 = [&](size_t at, uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                b[at + i] = char(v >> (8 * i));
            }
        };
        auto p64 = [&](size_t at, uint64_t v) {
            p32(at, uint32_t(v));
            p32(at + 4, uint32_t(v >> 32));
        };
        b.replace(0, 8, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8);
        p16(0x18, 0x3E);
        p16(0x1A, 4);
        p16(0x1C, 0xFFFE);
        p16(0x1E, 12);
        p16(0x20, 6);
        p32(0x2C, 1);
        p32(0x30, 1);
        p32(0x38, 0x1000);
        p32(0x3C, 3);
        p32(0x40, 1);
        p32(0x44, 0xFFFFFFFE);
        p32(0x4C, 0);
        for (int i = 1; i < 109; ++i) {
            p32(0x4C + 4 * i, 0xFFFFFFFF);
        }
        for (size_t i = 0; i < 1024; ++i) {
            p32(S + 4 * i, i == 0 ? 0xFFFFFFFD : i <= 3 ? 0xFFFFFFFE : 0xFFFFFFFF);
            p32(4 * S + 4 * i, i == 1000 ? 1001 : i == 1001 ? 0xFFFFFFFE : 0xFFFFFFFF);
        }
        for (size_t i = 0; i < 32; ++i) {
            p32(2 * S + 128 * i + 0x44, 0xFFFFFFFF);
            p32(2 * S + 128 * i + 0x48, 0xFFFFFFFF);
            p32(2 * S + 128 * i + 0x4C, 0xFFFFFFFF);
        }
        auto entry = [&](size_t i, const char* n, uint8_t type, uint32_t child, uint32_t start, uint64_t size) {
            size_t at = 2 * S + 128 * i;
            size_t len = std::strlen(n);
            for (size_t k = 0; k < len; ++k) {
                p16(at + 2 * k, uint8_t(n[k]));
            }
            p16(at + 0x40, uint32_t((len + 1) * 2));
            b[at + 0x42] = char(type);
            b[at + 0x43] = 1;
            p32(at + 0x4C, child);
            p32(at + 0x74, start);
            p64(at + 0x78, size);
        };
        entry(0, "Root Entry", 5, 1, 2, ~uint64_t(0) - 127);
        entry(1, name, 2, 0xFFFFFFFF, 1000, 100);
        return b;
    }
}

// C1 of the review: the mini probe with its stream named EncryptionInfo (or
// EncryptedPackage) opened as a workbook and decrypted: corrupt, no read
// past the mini stream (it was SIGSEGV under libgmalloc, without a password)
TEST(OfficeEncryption, CfbSizesNearTheTop) {
    for (const char* name : {"EncryptionInfo", "EncryptedPackage"}) {
        auto file = v4_mini_probe(name);
        EXPECT_EQ(open_reason(file, sgcl::nullopt), office::error::reason::corrupt) << name;
        EXPECT_EQ(open_reason(file, Pw), office::error::reason::corrupt) << name;
        EXPECT_EQ(office::decrypt_package(bytes(file), pw(Pw)).error().why(), office::error::reason::corrupt) << name;
    }
}

namespace {
    // A key derivation of an entry built here (ODF 1.3 Part 2, 4.4-4.16)
    struct Kdf {
        bool argon = false;
        std::vector<uint8_t> salt;
        uint32_t iterations = 100000;
        uint32_t passes = 1, memory = 64, lanes = 1;
        bool unkeyed = false;   // a zero key, nothing derived: for a file refused before any key work
        bool gcm = false;       // AES-256-GCM (ODF 1.4 Part 2, 4.16.1; XML Encryption 1.1 5.2.4): IV || ciphertext || tag, no checksum
    };

    // A per-entry encrypted ODS of the parts, each entry's key as kdf_of(i)
    // says: deflated, AES-256-CBC (PKCS #7), the start key SHA-256 of the
    // password, the sha256-1k checksum; the manifest naming each
    std::string custom_ods(const std::vector<std::pair<std::string, std::string>>& parts, const std::function<Kdf(size_t)>& kdf_of) {
        auto b64 = [](const void* p, size_t n) {
            return std::string(sgcl::encoding::base64::standard.encode(sgcl::span<const std::byte>(static_cast<const std::byte*>(p), n)).as_string_view());
        };
        sgcl::crypto::sha256 sh;
        sh.update(pw(Pw).as_span());
        auto start = sh.value();
        std::vector<std::pair<std::string, std::string>> zip = {{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"}};
        std::string m = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\""
                        " xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\" manifest:version=\"1.3\">"
                        "<manifest:file-entry manifest:full-path=\"/\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>";
        for (size_t i = 0; i < parts.size(); ++i) {
            const auto& [name, text] = parts[i];
            Kdf k = kdf_of(i);
            std::byte key[32] = {};
            if (k.unkeyed) {
                // a file the reader refuses before any derivation: no key made here either
            } else if (k.argon) {
                sgcl::crypto::argon2::options o;
                o.iterations = k.passes;
                o.memory = k.memory;
                o.parallelism = k.lanes;
                sgcl::crypto::argon2::derive_to(sgcl::span<std::byte>(key, 32), sgcl::span<const std::byte>(start.data(), start.size()),
                                                sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(k.salt.data()), k.salt.size()), o);
            } else {
                sgcl::crypto::pbkdf2<sgcl::crypto::sha1>::derive_to(sgcl::span<std::byte>(key, 32), sgcl::span<const std::byte>(start.data(), start.size()),
                                                                     sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(k.salt.data()), k.salt.size()), k.iterations);
            }
            auto deflated = sgcl::compress::flate::compress(bytes(text));
            if (k.gcm) {
                uint8_t nonce[12];
                for (int j = 0; j < 12; ++j) {
                    nonce[j] = uint8_t(0x80 + i * 12 + j);
                }
                sgcl::crypto::aes_gcm g(sgcl::span<const std::byte>(key, 32));
                auto sealed = g.seal(sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(nonce), 12), deflated.as_span());
                zip.emplace_back(name, std::string(reinterpret_cast<const char*>(nonce), 12) + str(sealed));
                m += "<manifest:file-entry manifest:full-path=\"" + name + "\" manifest:media-type=\"text/xml\" manifest:size=\"" + std::to_string(text.size()) +
                     "\"><manifest:encryption-data><manifest:algorithm manifest:algorithm-name=\"http://www.w3.org/2009/xmlenc11#aes256-gcm\" manifest:initialisation-vector=\"" +
                     b64(nonce, 12) + "\"/><manifest:start-key-generation manifest:start-key-generation-name=\"http://www.w3.org/2000/09/xmldsig#sha256\" manifest:key-size=\"32\"/>";
                m += "<manifest:key-derivation manifest:key-derivation-name=\"PBKDF2\" manifest:iteration-count=\"" + std::to_string(k.iterations) + "\"";
                m += " manifest:salt=\"" + b64(k.salt.data(), k.salt.size()) + "\" manifest:key-size=\"32\"/></manifest:encryption-data></manifest:file-entry>";
                continue;
            }
            sgcl::crypto::sha256 ch;
            ch.update(deflated.as_slice().subslice(0, std::min<size_t>(deflated.size(), 1024)));
            auto checksum = ch.value();
            uint8_t iv[16];
            for (int j = 0; j < 16; ++j) {
                iv[j] = uint8_t(i * 16 + j);
            }
            sgcl::crypto::aes_cbc c(sgcl::span<const std::byte>(key, 32), sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(iv), 16));
            auto sealed = c.encrypt(deflated.as_slice());
            zip.emplace_back(name, str(sealed));
            m += "<manifest:file-entry manifest:full-path=\"" + name + "\" manifest:media-type=\"text/xml\" manifest:size=\"" + std::to_string(text.size()) +
                 "\"><manifest:encryption-data manifest:checksum-type=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#sha256-1k\" manifest:checksum=\"" +
                 b64(checksum.data(), checksum.size()) + "\"><manifest:algorithm manifest:algorithm-name=\"http://www.w3.org/2001/04/xmlenc#aes256-cbc\" manifest:initialisation-vector=\"" +
                 b64(iv, 16) + "\"/><manifest:start-key-generation manifest:start-key-generation-name=\"http://www.w3.org/2000/09/xmldsig#sha256\" manifest:key-size=\"32\"/>";
            if (k.argon) {
                m += "<manifest:key-derivation manifest:key-derivation-name=\"urn:org:documentfoundation:names:experimental:office:manifest:argon2id\" loext:argon2-iterations=\"" +
                     std::to_string(k.passes) + "\" loext:argon2-memory=\"" + std::to_string(k.memory) + "\" loext:argon2-lanes=\"" + std::to_string(k.lanes) + "\"";
            } else {
                m += "<manifest:key-derivation manifest:key-derivation-name=\"PBKDF2\" manifest:iteration-count=\"" + std::to_string(k.iterations) + "\"";
            }
            m += " manifest:salt=\"" + b64(k.salt.data(), k.salt.size()) + "\" manifest:key-size=\"32\"/></manifest:encryption-data></manifest:file-entry>";
        }
        m += "</manifest:manifest>";
        zip.emplace_back("META-INF/manifest.xml", m);
        return package(zip, true);
    }

    std::vector<std::pair<std::string, std::string>> parts_of_n(size_t n) {
        std::vector<std::pair<std::string, std::string>> parts;
        for (size_t i = 0; i < n; ++i) {
            parts.emplace_back("part" + std::to_string(i) + ".xml", "<x>" + std::to_string(i) + "</x>");
        }
        return parts;
    }

    Kdf salted(size_t i, bool argon = false, uint32_t iterations = 100000) {
        Kdf k;
        k.argon = argon;
        k.iterations = iterations;
        k.salt.assign(16, uint8_t(i + 1));
        return k;
    }

    office::error::reason decrypt_reason(const std::string& file, const office::password_limits& l = {}) {
        auto d = office::decrypt_package(bytes(file), pw(Pw), l);
        return d ? office::error::reason{} : d.error().why();
    }
}

// M1 of the review (2026-10-19), the coordinator's numbers: one derivation
// budget a call over all its entries, counted before any work (no
// derivation done when it is refused), a derivation of equal parameters and
// salt once: PBKDF2 at most 1 000 000 rounds together, Argon2id at most 4
// runs. Before the fix the budget was 16 x 10^7 rounds and 16 runs of up to
// 256 MiB each (~56 s of CPU for a hostile ~10 KiB package)
TEST(OfficeEncryption, OdfDerivationBudget) {
    office::password_limits l;
    EXPECT_EQ(l.max_iterations, 0u);   // FIX 3/4/5: 16 rounds a byte of the encrypted entries, at least 10^6
    EXPECT_EQ(l.max_argon2_runs, 4u);
    EXPECT_EQ(l.max_argon2_passes, 10u);
    EXPECT_EQ(l.max_argon2_memory_kib, 128u * 1024);
    EXPECT_EQ(l.max_argon2_lanes, 8u);
    auto count = [](auto&& f) {
        uint64_t before = office::detail::key_derivations();
        f();
        return office::detail::key_derivations() - before;
    };
    // PBKDF2: 11 entries of 100 000 rounds, distinct salts: refused before any work
    auto eleven = custom_ods(parts_of_n(11), [](size_t i) { return salted(i); });
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(eleven), office::error::reason::limit_exceeded); }), 0u);
    // the caller raises the budget: decrypted, one derivation an entry
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(eleven, {.max_iterations = 1'100'000}), office::error::reason{}); }), 11u);
    // 10 of them fit
    auto ten = custom_ods(parts_of_n(10), [](size_t i) { return salted(i); });
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(ten), office::error::reason{}); }), 10u);
    // 20 entries of one salt and count: one derivation, within the budget
    auto shared = custom_ods(parts_of_n(20), [](size_t) { return salted(0); });
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(shared), office::error::reason{}); }), 1u);
    // one entry alone past the budget
    auto big = custom_ods(parts_of_n(1), [](size_t i) { return salted(i, false, 1'000'001); });
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(big), office::error::reason::limit_exceeded); }), 0u);
    // Argon2id: 5 distinct runs refused before any, 4 decrypted
    auto five = custom_ods(parts_of_n(5), [](size_t i) { return salted(i, true); });
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(five), office::error::reason::limit_exceeded); }), 0u);
    auto four = custom_ods(parts_of_n(4), [](size_t i) { return salted(i, true); });
    EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(four), office::error::reason{}); }), 4u);
    // Argon2id's costs a run: passes past 10, lanes past 8, memory past 128 MiB, before any work
    for (auto change : {+[](Kdf& k) { k.passes = 11; }, +[](Kdf& k) { k.lanes = 9; k.memory = 72; }, +[](Kdf& k) { k.memory = 128 * 1024 + 1; }}) {
        auto f = custom_ods(parts_of_n(1), [&](size_t i) {
            auto k = salted(i, true);
            change(k);
            return k;
        });
        EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(f), office::error::reason::limit_exceeded); }), 0u);
    }
    // an open decrypts content.xml, styles.xml and meta.xml under the same budget: 3 x 400 000 rounds refused
    auto plain = plain_book(office::workbook_format::ods);
    auto z = sgcl::compress::zip::archive::from(bytes(plain));
    ASSERT_TRUE(z);
    std::vector<std::pair<std::string, std::string>> book;
    for (const char* name : {"content.xml", "styles.xml", "meta.xml"}) {
        book.emplace_back(name, str(*z->read(sgcl::string(name))));
    }
    auto heavy = custom_ods(book, [](size_t i) { return salted(i, false, 400000); });
    EXPECT_EQ(count([&] { EXPECT_EQ(open_reason(heavy, Pw), office::error::reason::limit_exceeded); }), 0u);
    EXPECT_EQ(read_csv(custom_ods(book, [](size_t i) { return salted(i, false, 300000); }), Pw), BookCsv);
    // OOXML: the call's one chain; standard's 50 000 rounds under max_spin_count too
    auto x = encrypted_book(office::workbook_format::xlsx, Pw, 1000);
    EXPECT_EQ(count([&] { EXPECT_EQ(open_reason(x, Pw, {.max_spin_count = 999}), office::error::reason::limit_exceeded); }), 0u);
}

namespace {
    // n bytes no compressor shrinks
    std::string noise(size_t n, uint32_t seed) {
        std::string s(n, '\0');
        uint32_t x = seed * 2654435761u + 1;
        for (auto& c : s) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            c = char(x);
        }
        return s;
    }

    // The bytes an entry of `text` takes encrypted (custom_ods: deflated, then PKCS #7 to whole blocks)
    uint64_t stored_size(const std::string& text) {
        return (sgcl::compress::flate::compress(bytes(text)).size() / 16 + 1) * 16;
    }
}

// FIX 3/4/5 (the coordinator's corrections of FIX 2): PBKDF2's budget of a
// call is 16 rounds a byte of the encrypted entries it decrypts, at least
// 1 000 000, unless the caller sets max_iterations (then that). A hostile
// file of 10 KB and one of 1 MB: one entry of exactly the budget decrypts
// (its time printed: the worst such a file costs under the defaults), one
// round more is refused before any work, a cap below the budget refuses it
TEST(OfficeEncryption, OdfBudgetScalesWithInput) {
    auto count = [](auto&& f) {
        uint64_t before = office::detail::key_derivations();
        f();
        return office::detail::key_derivations() - before;
    };
    for (size_t n : {size_t(10000), size_t(1) << 20}) {
        std::vector<std::pair<std::string, std::string>> parts = {{"data.bin", noise(n, uint32_t(n))}};
        uint64_t budget = std::max<uint64_t>(1'000'000, 16 * stored_size(parts[0].second));
        auto over = custom_ods(parts, [&](size_t i) {
            auto k = salted(i, false, uint32_t(budget + 1));
            k.unkeyed = true;
            return k;
        });
        EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(over), office::error::reason::limit_exceeded) << n; }), 0u);
        auto at = custom_ods(parts, [&](size_t i) { return salted(i, false, uint32_t(budget)); });
        auto t0 = std::chrono::steady_clock::now();
        EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(at), office::error::reason{}); }), 1u);
        double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("[ info ] a %zu-byte entry at its budget of %llu rounds: %.3f s\n", parts[0].second.size(), (unsigned long long)budget, s);
        // the caller's cap: below the scaled budget, it is the budget
        EXPECT_EQ(count([&] { EXPECT_EQ(decrypt_reason(at, {.max_iterations = uint32_t(budget - 1)}), office::error::reason::limit_exceeded); }), 0u);
    }
}

// FIX 3/4: a LibreOffice document of many entries: an ODS of 50 distinct
// 64 x 64 PNG images (built here, the images placed on the sheet) saved by
// LibreOffice 26.8 (--convert-to: its own package of 59 entries), then
// encrypted per entry with LibreOffice's parameters (PBKDF2 of 100 000 rounds
// an entry): 56 encrypted entries, 684 176 bytes, 5.6 x 10^6 rounds, 8.19
// rounds a byte (printed): under FIX 5's default (16 a byte, at least 10^6)
// it opens and decrypt_package reads every entry; a caller's cap below its
// rounds refuses it before any work. LibreOffice itself
// does not encrypt it here: its Basic macro (the only way to pass a password
// headless) stops on loading any document with images (a load waiting on the
// UI thread, 2026-10-19), so the encryption is ours, its parameters LibreOffice's
TEST(OfficeEncryption, LibreOfficeManyEntries) {
    SKIP_WITHOUT_LIBREOFFICE();
    sgcl_test::TempDir dir("office-lo-many");
    std::string shapes;
    std::vector<std::pair<std::string, std::string>> parts = {{"mimetype", "application/vnd.oasis.opendocument.spreadsheet"}};
    std::string manifest = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"1.3\">"
                           "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\"/>"
                           "<manifest:file-entry manifest:full-path=\"content.xml\" manifest:media-type=\"text/xml\"/>";
    for (int i = 0; i < 50; ++i) {
        sgcl::codec::image im(64, 64, sgcl::codec::pixel_format::rgb8);
        auto px = im.pixels();
        std::string n = noise(px.size(), uint32_t(i + 7));
        std::memcpy(px.data(), n.data(), n.size());
        auto png = sgcl::codec::png::encode(im);
        ASSERT_TRUE(png);
        std::string name = "Pictures/image" + std::to_string(i) + ".png";
        parts.emplace_back(name, str(*png));
        manifest += "<manifest:file-entry manifest:full-path=\"" + name + "\" manifest:media-type=\"image/png\"/>";
        shapes += "<draw:frame draw:z-index=\"" + std::to_string(i) + "\" svg:width=\"1cm\" svg:height=\"1cm\" svg:x=\"" + std::to_string(i % 10) + "cm\" svg:y=\"" +
                  std::to_string(i / 10) + "cm\"><draw:image xlink:href=\"" + name + "\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/></draw:frame>";
    }
    manifest += "</manifest:manifest>";
    std::string content =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?><office:document-content xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
        " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\" xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
        " xmlns:draw=\"urn:oasis:names:tc:opendocument:xmlns:drawing:1.0\" xmlns:svg=\"urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0\""
        " xmlns:xlink=\"http://www.w3.org/1999/xlink\" office:version=\"1.3\"><office:body><office:spreadsheet><table:table table:name=\"S\"><table:shapes>" +
        shapes +
        "</table:shapes><table:table-row><table:table-cell office:value-type=\"string\"><text:p>a</text:p></table:table-cell></table:table-row>"
        "</table:table></office:spreadsheet></office:body></office:document-content>";
    parts.emplace_back("content.xml", content);
    parts.emplace_back("META-INF/manifest.xml", manifest);
    {
        // the mimetype first, stored, no data descriptor (ODF 1.3 Part 2, 3.3; LibreOffice refuses one with)
        sgcl::io::buffer b;
        sgcl::compress::zip::options o;
        o.method = sgcl::compress::zip::method::deflate;
        {
            sgcl::compress::zip::writer w(b, o);
            sgcl::compress::zip::entry e;
            e.name = sgcl::string("mimetype");
            e.method = sgcl::compress::zip::method::store;
            ASSERT_TRUE(sgcl::compress::zip::detail::WriterAccess::add_stored(w, e, bytes(parts[0].second)));
            for (size_t i = 1; i < parts.size(); ++i) {
                ASSERT_TRUE(w.add(sgcl::string(parts[i].first), bytes(parts[i].second)));
            }
            ASSERT_TRUE(w.close());
        }
        auto d = b.data();
        put(dir.path() / "images.ods", std::string(reinterpret_cast<const char*>(d.data()), d.size()));
    }
    fs::create_directories(dir.path() / "lo");
    // a profile's first start makes it and converts nothing; each run under
    // a time cap of 300 s (tests/common/capped_run.h), one the cap ends a
    // dropped query that fails the test
    const sgcl_test::capped_run init = sgcl_test::run_capped(q(soffice()) + " --headless --norestore -env:UserInstallation=" + q("file://" + (dir.path() / "profile").string()) +
                                                                 " --terminate_after_init",
                                                             300, {.merge_err = true});
    ASSERT_FALSE(init.capped) << "a dropped query: LibreOffice past its cap of 300 s\n" << init.out;
    const sgcl_test::capped_run r = sgcl_test::run_capped(q(soffice()) + " --headless --norestore -env:UserInstallation=" + q("file://" + (dir.path() / "profile").string()) +
                                                              " --convert-to ods --outdir " + q((dir.path() / "lo").string()) + " " + q((dir.path() / "images.ods").string()),
                                                          300, {.merge_err = true});
    ASSERT_FALSE(r.capped) << "a dropped query: LibreOffice past its cap of 300 s\n" << r.out;
    ASSERT_TRUE(fs::exists(dir.path() / "lo/images.ods")) << r.out;
    auto lo = slurp(dir.path() / "lo/images.ods");
    auto loz = sgcl::compress::zip::archive::from(bytes(lo));
    ASSERT_TRUE(loz);
    size_t pictures = 0;
    for (const auto& e : loz->entries()) {
        pictures += e.name.as_string_view().rfind("Pictures/", 0) == 0 && !e.is_directory();
    }
    ASSERT_EQ(pictures, 50u);   // LibreOffice kept every image
    auto file = office::encrypt_package(bytes(lo), pw(Pw), {.spin_count = 100000, .odf = office::odf_encryption::per_entry});
    ASSERT_TRUE(file) << file.error().message().as_string_view();
    size_t encrypted = 0;
    {
        auto z = sgcl::compress::zip::archive::from(file->as_slice());
        std::string m = str(*z->read(sgcl::string("META-INF/manifest.xml")));
        for (size_t at = 0; (at = m.find("<manifest:encryption-data", at)) != std::string::npos; ++at) {
            ++encrypted;
        }
    }
    EXPECT_GE(encrypted, 55u);
    {
        auto z = sgcl::compress::zip::archive::from(file->as_slice());
        uint64_t stored = 0;
        for (const auto& e : z->entries()) {
            if (e.name != "mimetype" && e.name != "META-INF/manifest.xml" && !e.is_directory()) {
                stored += e.compressed_size;
            }
        }
        std::printf("[ info ] %zu encrypted entries, %llu bytes, %llu rounds: %.2f rounds a byte\n", encrypted, (unsigned long long)stored,
                    (unsigned long long)(encrypted * 100000), double(encrypted * 100000) / double(stored));
    }
    auto book = office::workbook::from_bytes(file->as_slice(), {.password = pw(Pw)});
    ASSERT_TRUE(book) << book.error().message().as_string_view();
    uint64_t before = office::detail::key_derivations();
    EXPECT_EQ(office::decrypt_package(file->as_slice(), pw(Pw), {.max_iterations = 1'000'000}).error().why(), office::error::reason::limit_exceeded);
    EXPECT_EQ(office::detail::key_derivations(), before);
    auto plain = office::decrypt_package(file->as_slice(), pw(Pw));
    ASSERT_TRUE(plain) << plain.error().message().as_string_view();
    auto z = sgcl::compress::zip::archive::from(plain->as_slice());
    ASSERT_TRUE(z);
    // every entry of LibreOffice's package back, byte for byte
    for (const auto& e : loz->entries()) {
        if (e.is_directory() || e.name == "META-INF/manifest.xml") {
            continue;
        }
        auto ours = z->find(e.name);
        ASSERT_TRUE(ours) << e.name.as_string_view();
        EXPECT_EQ(str(*z->read(*ours)), str(*loz->read(e))) << e.name.as_string_view();
    }
}

namespace {
    // The central directory's compressed size of an entry set to v
    std::string with_declared_size(std::string zip, const std::string& name, uint32_t v) {
        for (size_t at = 0; (at = zip.find(std::string("PK\x01\x02", 4), at)) != std::string::npos; at += 4) {
            uint16_t n = uint16_t(uint8_t(zip[at + 28]) | uint8_t(zip[at + 29]) << 8);
            if (zip.compare(at + 46, n, name) == 0) {
                for (int i = 0; i < 4; ++i) {
                    zip[at + 20 + i] = char(v >> (8 * i));
                }
                return zip;
            }
        }
        ADD_FAILURE() << "no central record of " << name;
        return zip;
    }
}

// N1 of the re-review (2026-10-19): the PBKDF2 budget counted the central
// directory's declared compressed sizes and each manifest entry naming an
// entry again, so a file of a few KB asked seconds an open with any
// password. (a) meta.xml's declared size raised to 4 MB, content.xml asking
// the rounds 16 x that would allow: refused before any work (the bytes are
// the file's, at most its size). (b) content.xml named 4 times in the
// manifest (distinct salts, each at the budget 16 x its bytes x 4 would
// allow): refused before any work (a path named twice). A wrong password
// both times; no derivation, no PBKDF2 round
TEST(OfficeEncryption, OdfBudgetCountsBytesOnce) {
    auto plain = plain_book(office::workbook_format::ods);
    auto z = sgcl::compress::zip::archive::from(bytes(plain));
    ASSERT_TRUE(z);
    std::vector<std::pair<std::string, std::string>> book;
    for (const char* name : {"content.xml", "styles.xml", "meta.xml"}) {
        book.emplace_back(name, str(*z->read(sgcl::string(name))));
    }
    auto untouched = [&](const std::string& file) {
        uint64_t d = office::detail::key_derivations(), r = office::detail::pbkdf2_rounds();
        auto why = open_reason(file, std::string("wrong password"));
        EXPECT_TRUE(why == office::error::reason::limit_exceeded || why == office::error::reason::corrupt) << int(why);
        auto dp = office::decrypt_package(bytes(file), pw("wrong password"));
        EXPECT_FALSE(dp);
        if (!dp) {
            EXPECT_TRUE(dp.error().why() == office::error::reason::limit_exceeded || dp.error().why() == office::error::reason::corrupt) << int(dp.error().why());
        }
        EXPECT_EQ(office::detail::key_derivations(), d);
        EXPECT_EQ(office::detail::pbkdf2_rounds(), r);
    };
    // (a)
    uint32_t declared = 4u << 20;
    auto a = custom_ods(book, [&](size_t i) {
        auto k = salted(i, false, i == 0 ? 16 * declared : 1000);
        k.unkeyed = true;
        return k;
    });
    ASSERT_LT(a.size(), 16u * 1024);
    untouched(with_declared_size(a, "meta.xml", declared));
    // (b) one entry of the zip named four times by the manifest
    std::string content = book[0].second;
    std::vector<std::pair<std::string, std::string>> four(4, {"content.xml", content});
    auto b = custom_ods(four, [&](size_t i) {
        auto k = salted(i, false, uint32_t(16 * 4 * stored_size(content)));
        k.unkeyed = true;
        return k;
    });
    // the package holds content.xml 4 times; keep the zip's first only, as a file naming one entry 4 times
    auto zb = sgcl::compress::zip::archive::from(bytes(b));
    ASSERT_TRUE(zb);
    std::vector<std::pair<std::string, std::string>> once;
    bool seen = false;
    for (const auto& e : zb->entries()) {
        if (e.name == "content.xml") {
            if (seen) {
                continue;
            }
            seen = true;
        }
        once.emplace_back(std::string(e.name.as_string_view()), str(*zb->read(e)));
    }
    untouched(package(once, true));
}

namespace {
    // An agile file's EncryptionInfo without its dataIntegrity element: what
    // anyone can make of an authenticated file, since nothing authenticates
    // the descriptor itself ([MS-OFFCRYPTO] 2.3.4.10, 2.3.4.14)
    std::string stripped(const std::string& agile) {
        return with_info(agile, [](std::string s) {
            auto at = s.find("<dataIntegrity ");
            EXPECT_NE(at, std::string::npos);
            auto end = s.find("/>", at);
            EXPECT_NE(end, std::string::npos);
            if (at != std::string::npos && end != std::string::npos) {
                s.erase(at, end + 2 - at);
            }
            EXPECT_EQ(s.find("dataIntegrity"), std::string::npos);
            return s;
        });
    }
}

// The attack refuse_unauthenticated exists for, without the option (the
// control, the same on the code before it): dataIntegrity taken out of an
// agile file the library wrote leaves a file that decrypts to the same
// package and opens, its bytes checked by nothing
TEST(OfficeEncryption, AStrippedAgileFileReadsWithoutTheOption) {
    auto agile = encrypted_book(office::workbook_format::xlsx, Pw, 1000);
    auto plain = office::decrypt_package(bytes(agile), pw(Pw));
    ASSERT_TRUE(plain) << plain.error().message().as_string_view();
    auto bare = stripped(agile);
    auto bare_plain = office::decrypt_package(bytes(bare), pw(Pw));
    ASSERT_TRUE(bare_plain) << bare_plain.error().message().as_string_view();
    EXPECT_EQ(str(*bare_plain), str(*plain));
    EXPECT_EQ(read_csv(bare, Pw), BookCsv);
}

namespace {
    const office::password_limits Refuse{.refuse_unauthenticated = true};

    const std::string StandardRefused = "EncryptionInfo: standard encryption: nothing authenticates the decrypted bytes (refuse_unauthenticated)";
    const std::string AgileRefused = "EncryptionInfo: agile encryption without dataIntegrity: nothing authenticates the decrypted bytes (refuse_unauthenticated)";

    std::string cbc_refused(const std::string& entry) {
        return entry + ": an entry under AES-CBC: nothing authenticates the decrypted bytes (refuse_unauthenticated)";
    }

    // The first entry the manifest names under AES-CBC, read from the file's
    // own manifest (the manifest's order is the reader's)
    std::string first_cbc_entry(const std::string& file) {
        auto z = sgcl::compress::zip::archive::from(bytes(file));
        EXPECT_TRUE(z);
        auto e = z->find("META-INF/manifest.xml");
        EXPECT_TRUE(e);
        std::string m = str(*z->read(*e));
        auto cbc = m.find("http://www.w3.org/2001/04/xmlenc#aes256-cbc");
        EXPECT_NE(cbc, std::string::npos);
        auto path = m.rfind("manifest:full-path=\"", cbc);
        EXPECT_NE(path, std::string::npos);
        path += 20;
        return m.substr(path, m.find('"', path) - path);
    }

    // The refusal of both forms of decrypt_package and of an open through
    // sheet_read_options::kdf: unsupported_encryption, the words given, no
    // key derived
    void expect_refused(const std::string& file, const std::string& message) {
        uint64_t before = office::detail::key_derivations();
        const sgcl::vector<std::byte> held = bytes(file);
        const sgcl::span<const std::byte> view(reinterpret_cast<const std::byte*>(file.data()), file.size());
        for (const auto& d : {office::decrypt_package(view, pw(Pw), Refuse), office::decrypt_package(held, pw(Pw), Refuse)}) {
            ASSERT_FALSE(d);
            EXPECT_EQ(d.error().why(), office::error::reason::unsupported_encryption);
            EXPECT_EQ(d.error().message().as_string_view(), message);
            EXPECT_TRUE(d.error().cell().empty());
        }
        office::sheet_read_options o{.password = pw(Pw), .kdf = Refuse};
        auto book = office::workbook::from_bytes(held, o);
        ASSERT_FALSE(book);
        EXPECT_EQ(book.error().why(), office::error::reason::unsupported_encryption);
        EXPECT_EQ(book.error().message().as_string_view(), message);
        EXPECT_EQ(office::detail::key_derivations(), before);
    }

    // The plain package with the option and without it: the same bytes
    sgcl::vector<std::byte> decrypted_both_ways(const std::string& file, const office::password_limits& on) {
        auto off = office::decrypt_package(bytes(file), pw(Pw));
        EXPECT_TRUE(off) << (off ? "" : off.error().message().as_string_view());
        auto with = office::decrypt_package(bytes(file), pw(Pw), on);
        EXPECT_TRUE(with) << (with ? "" : with.error().message().as_string_view());
        if (!off || !with) {
            return {};
        }
        EXPECT_EQ(str(*off), str(*with));
        return std::move(*with);
    }

    std::string part_of(const sgcl::vector<std::byte>& package, const std::string& name) {
        auto z = sgcl::compress::zip::archive::from(package.as_slice());
        EXPECT_TRUE(z);
        auto e = z->find(sgcl::string(name));
        EXPECT_TRUE(e) << name;
        return e ? str(*z->read(*e)) : std::string();
    }
}

// password_limits::refuse_unauthenticated (DESIGN 1061 point 2, 1062): the
// kinds nothing authenticates — OOXML standard encryption ([MS-OFFCRYPTO]
// 2.3.4.5-9: a verifier of the password, nothing over the package), agile
// without dataIntegrity (2.3.4.14 is optional), an ODF entry under AES-CBC
// (ODF 1.3 Part 2, 4.16.3: a checksum of 1 KiB at most) — refused from the
// description before any key is derived, through decrypt_package's two forms
// and an open; read as before with the option off
TEST(OfficeEncryption, RefuseUnauthenticatedRefusesTheUnauthenticatedKinds) {
    // standard encryption: MS-OFFCRYPTO 3.8's descriptor, and the ECMA-376
    // standard sample msoffcrypto-tool decrypts (Msoffcrypto above)
    std::string standard = unhex(
        "03 00 02 00 24 00 00 00 A4 00 00 00 24 00 00 00"
        "00 00 00 00 0E 66 00 00 04 80 00 00 80 00 00 00"
        "18 00 00 00 E0 BC 3B 07 00 00 00 00 4D 00 69 00"
        "63 00 72 00 6F 00 73 00 6F 00 66 00 74 00 20 00"
        "45 00 6E 00 68 00 61 00 6E 00 63 00 65 00 64 00"
        "20 00 52 00 53 00 41 00 20 00 61 00 6E 00 64 00"
        "20 00 41 00 45 00 53 00 20 00 43 00 72 00 79 00"
        "70 00 74 00 6F 00 67 00 72 00 61 00 70 00 68 00"
        "69 00 63 00 20 00 50 00 72 00 6F 00 76 00 69 00"
        "64 00 65 00 72 00 20 00 28 00 50 00 72 00 6F 00"
        "74 00 6F 00 74 00 79 00 70 00 65 00 29 00 00 00"
        "10 00 00 00 92 25 50 F6 B6 4F FE 5B D3 96 DF 5E"
        "E9 17 DA 3A BF 86 E1 8F 64 9D 17 D0 A5 41 D9 45"
        "CE FD 96 0C 14 00 00 00 12 FF DC 88 A1 BD 26 23"
        "59 32 27 1F 73 0B 8F 79 4E 45 DA B3 AB 08 04 F4"
        "0B B9 50 46 D3 91 41 84");
    auto spec = with_descriptor(standard);
    expect_refused(spec, StandardRefused);
    EXPECT_EQ(open_reason(spec, Pw), office::error::reason::wrong_password);   // off: the verifier's answer, as before
    const char* home = std::getenv("HOME");
    fs::path sample = fs::path(home ? home : "") / "Programming/oracles/office-samples/ecma376standard_password.docx";
    if (fs::exists(sample)) {
        auto file = slurp(sample);
        expect_refused(file, StandardRefused);
        auto off = office::decrypt_package(bytes(file), pw(Pw));
        ASSERT_TRUE(off) << off.error().message().as_string_view();
        EXPECT_FALSE(part_of(*off, "[Content_Types].xml").empty());
    } else {
        std::fprintf(stderr, "skipped: no %s (the standard sample's read with the option off)\n", sample.string().c_str());
    }

    // agile with dataIntegrity (the library's writer, as Excel): read with
    // the option on, the same package; stripped of it: refused, read off
    auto agile = encrypted_book(office::workbook_format::xlsx, Pw, 1000);
    auto plain = decrypted_both_ways(agile, Refuse);
    auto book = office::workbook::from_bytes(bytes(agile), {.password = pw(Pw), .kdf = Refuse});
    ASSERT_TRUE(book) << book.error().message().as_string_view();
    EXPECT_EQ(csv_of(*book), BookCsv);
    auto bare = stripped(agile);
    expect_refused(bare, AgileRefused);
    auto bare_off = office::decrypt_package(bytes(bare), pw(Pw));
    ASSERT_TRUE(bare_off) << bare_off.error().message().as_string_view();
    EXPECT_EQ(str(*bare_off), str(plain));
    EXPECT_EQ(read_csv(bare, Pw), BookCsv);
    // the refusal is the description's: a spinCount of 10^7 (about 1.5 s of
    // SHA-512 when derived) refused with no key derived (expect_refused
    // counts the derivations)
    auto slow = with_info(bare, [](std::string s) { return replaced(s, "spinCount=\"1000\"", "spinCount=\"10000000\""); });
    expect_refused(slow, AgileRefused);

    // ODF per entry under AES-256-CBC (the library's default writer, as
    // LibreOffice's ODF 1.3 mode): refused at the manifest's first such
    // entry; read off
    auto per = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry);
    expect_refused(per, cbc_refused(first_cbc_entry(per)));
    auto per_off = office::decrypt_package(bytes(per), pw(Pw));
    ASSERT_TRUE(per_off) << per_off.error().message().as_string_view();
    EXPECT_EQ(read_csv(per, Pw), BookCsv);

    // the whole package form (AES-256-GCM, Argon2id: LibreOffice's default):
    // read with the option on
    auto whole = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::whole_package);
    auto whole_plain = decrypted_both_ways(whole, Refuse);
    EXPECT_EQ(csv_of(*office::workbook::from_bytes(whole_plain.as_slice())), BookCsv);
    auto whole_book = office::workbook::from_bytes(bytes(whole), {.password = pw(Pw), .kdf = Refuse});
    ASSERT_TRUE(whole_book) << whole_book.error().message().as_string_view();
    EXPECT_EQ(csv_of(*whole_book), BookCsv);
}

// ODF entries under AES-GCM (ODF 1.4 Part 2, 4.16.1) read with the option
// on; a package whose entries mix GCM and CBC refused at its CBC entry
// (the manifest is not authenticated: a GCM entry beside proves nothing of
// the other), read off
TEST(OfficeEncryption, RefuseUnauthenticatedReadsTaggedEntriesAndRefusesMixed) {
    auto parts = parts_of_n(3);
    auto gcm = custom_ods(parts, [](size_t i) {
        Kdf k = salted(i, false, 1000);
        k.gcm = true;
        return k;
    });
    auto plain = decrypted_both_ways(gcm, Refuse);
    for (const auto& [name, text] : parts) {
        EXPECT_EQ(part_of(plain, name), text);
    }
    auto mixed = custom_ods(parts, [](size_t i) {
        Kdf k = salted(i, false, 1000);
        k.gcm = i != 1;
        return k;
    });
    expect_refused(mixed, cbc_refused("part1.xml"));
    auto off = office::decrypt_package(bytes(mixed), pw(Pw));
    ASSERT_TRUE(off) << off.error().message().as_string_view();
    for (const auto& [name, text] : parts) {
        EXPECT_EQ(part_of(*off, name), text);
    }
}

// The field's boundaries (RULES §7): off by default, in sheet_read_options'
// kdf too, kept by a copy and a move (a fields struct); with either value an
// empty file is not_recognized and a plain package invalid_argument, as
// before; an open without a password refuses the kind before asking for one
TEST(OfficeEncryption, RefuseUnauthenticatedBoundaries) {
    EXPECT_FALSE(office::password_limits{}.refuse_unauthenticated);
    EXPECT_FALSE(office::sheet_read_options{}.kdf.refuse_unauthenticated);
    office::password_limits on = Refuse;
    office::password_limits moved = std::move(on);
    EXPECT_TRUE(moved.refuse_unauthenticated);
    EXPECT_TRUE(on.refuse_unauthenticated);   // a fields struct: a move copies
    for (const office::password_limits& l : {office::password_limits{}, Refuse}) {
        EXPECT_EQ(office::decrypt_package(sgcl::span<const std::byte>(), pw(Pw), l).error().why(), office::error::reason::not_recognized);
        EXPECT_EQ(office::decrypt_package(sgcl::vector<std::byte>(), pw(Pw), l).error().why(), office::error::reason::not_recognized);
        for (auto f : {office::workbook_format::xlsx, office::workbook_format::ods}) {
            auto p = plain_book(f);
            EXPECT_EQ(office::decrypt_package(bytes(p), pw(Pw), l).error().why(), office::error::reason::invalid_argument);
            auto book = office::workbook::from_bytes(bytes(p), {.kdf = l});
            ASSERT_TRUE(book) << book.error().message().as_string_view();
            EXPECT_EQ(csv_of(*book), BookCsv);
        }
    }
    auto per = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry);
    EXPECT_EQ(open_reason(per, sgcl::nullopt), office::error::reason::password_required);
    EXPECT_EQ(open_reason(per, sgcl::nullopt, Refuse), office::error::reason::unsupported_encryption);
    auto bare = stripped(encrypted_book(office::workbook_format::xlsx, Pw, 1000));
    EXPECT_EQ(open_reason(bare, sgcl::nullopt), office::error::reason::password_required);
    EXPECT_EQ(open_reason(bare, sgcl::nullopt, Refuse), office::error::reason::unsupported_encryption);
}

namespace {
    // A manifest file-entry for LibreOffice's whole package ("encrypted-package",
    // AES-256-GCM, ODF 1.4 Part 2 4.16.1) added to a per-entry package whose
    // zip holds no such entry: the reader takes the per-entry path, so the
    // entries it decrypts are those the option must judge (review D1)
    std::string with_phantom_whole(const std::string& file) {
        return with_manifest(file, [](std::string s) {
            const std::string entry =
                "<manifest:file-entry manifest:full-path=\"encrypted-package\" manifest:media-type=\"application/vnd.oasis.opendocument.spreadsheet\">"
                "<manifest:encryption-data><manifest:algorithm manifest:algorithm-name=\"http://www.w3.org/2009/xmlenc11#aes256-gcm\" "
                "manifest:initialisation-vector=\"AAAAAAAAAAAAAAAA\"/><manifest:start-key-generation "
                "manifest:start-key-generation-name=\"http://www.w3.org/2001/04/xmlenc#sha256\" manifest:key-size=\"32\"/><manifest:key-derivation "
                "manifest:key-derivation-name=\"PBKDF2\" manifest:iteration-count=\"1000\" manifest:salt=\"AAAAAAAAAAAAAAAAAAAAAA==\" manifest:key-size=\"32\"/>"
                "</manifest:encryption-data></manifest:file-entry>";
            return replaced(s, "</manifest:manifest>", entry + "</manifest:manifest>");
        });
    }
}

// Review D1 (round 1): a manifest naming a whole package the zip does not
// hold turned the option off — the refusal looked at that entry alone while
// the reader decrypted the per-entry entries under AES-CBC. Now the entries
// judged are the ones the call decrypts: refused at the manifest's first CBC
// entry, no key derived, through both decrypt_package forms and an open;
// read as before with the option off
TEST(OfficeEncryption, RefuseUnauthenticatedJudgesTheEntriesTheCallDecrypts) {
    auto per = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry);
    auto phantom = with_phantom_whole(per);
    auto z = sgcl::compress::zip::archive::from(bytes(phantom));
    ASSERT_TRUE(z);
    EXPECT_FALSE(z->find("encrypted-package"));
    expect_refused(phantom, cbc_refused(first_cbc_entry(phantom)));
    auto off = office::decrypt_package(bytes(phantom), pw(Pw));
    ASSERT_TRUE(off) << off.error().message().as_string_view();
    EXPECT_EQ(read_csv(phantom, Pw), BookCsv);
}

// Review D2 (round 1): an error's message writes the text the file gave it
// (a manifest's entry name here) through escape_controls (RULES §4
// "Errors"): U+202E (a bidirectional override, \xE2\x80\xAE) and U+0085 (a
// C1 next line, \xC2\x85) as \xHH, valid UTF-8 kept; part() keeps the name
// as given. The new refusal's message and an older one (Blowfish's) alike
TEST(OfficeEncryption, AnErrorMessageEscapesTheFilesText) {
    auto per = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::per_entry);
    const std::string first = first_cbc_entry(per);
    const std::string hostile = "a\xE2\x80\xAE\xC2\x85" "b\xC5\xBC.xml";   // a, U+202E, U+0085, b, ż
    const std::string shown = "a\\xE2\\x80\\xAE\\xC2\\x85b\xC5\xBC.xml";
    auto renamed = with_manifest(per, [&](std::string s) {
        return replaced(s, "manifest:full-path=\"" + first + "\"", "manifest:full-path=\"" + hostile + "\"");
    });
    auto d = office::decrypt_package(bytes(renamed), pw(Pw), Refuse);
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().why(), office::error::reason::unsupported_encryption);
    EXPECT_EQ(d.error().part().as_string_view(), hostile);
    const std::string m(d.error().message().as_string_view());
    EXPECT_EQ(m, shown + ": an entry under AES-CBC: nothing authenticates the decrypted bytes (refuse_unauthenticated)");
    EXPECT_EQ(m.find("\xE2\x80\xAE"), std::string::npos);
    EXPECT_EQ(m.find("\xC2\x85"), std::string::npos);
    auto blowfish = with_manifest(renamed, [](std::string s) {
        for (size_t at; (at = s.find("http://www.w3.org/2001/04/xmlenc#aes256-cbc")) != std::string::npos;) {
            s.replace(at, std::string("http://www.w3.org/2001/04/xmlenc#aes256-cbc").size(), "Blowfish CFB");
        }
        return s;
    });
    auto b = office::decrypt_package(bytes(blowfish), pw(Pw));
    ASSERT_FALSE(b);
    EXPECT_EQ(b.error().why(), office::error::reason::unsupported_encryption);
    const std::string bm(b.error().message().as_string_view());
    EXPECT_EQ(b.error().part().as_string_view(), hostile);   // the manifest's first encrypted entry
    EXPECT_EQ(bm, shown + ": Blowfish CFB (legacy ODF encryption), which is not read");
}

// An ODS in the whole package form holds a package, opened as any (the
// second turn of the open's loop, which was a call of itself: the row of
// rules_lint G2 in sheets.cpp, package 1212): its sheet read with the
// password. A package encrypted so put inside another is refused at the
// second level, corrupt, with nothing past it read. The library writes no
// such file (encrypt_package refuses a package encrypted already), so the
// outer one is built here: one entry named encrypted-package, the whole
// encrypted ODS inside it under AES-256-GCM, the form the reader takes for
// a whole package (ODF 1.4 Part 2, 4.16.1)
TEST(OfficeEncryption, AWholePackageInsideAWholePackageIsRefused) {
    const std::string once = encrypted_book(office::workbook_format::ods, Pw, 1000, office::odf_encryption::whole_package);
    ASSERT_FALSE(once.empty());
    auto book = office::workbook::from_bytes(bytes(once), {.password = pw(Pw)});
    ASSERT_TRUE(book) << book.error().message().as_string_view();
    EXPECT_GE(book->sheet_count(), 1u);
    EXPECT_FALSE(office::encrypt_package(bytes(once), pw(Pw), {.spin_count = 10, .odf = office::odf_encryption::whole_package}));
    const std::string twice = custom_ods({{"encrypted-package", once}}, [](size_t i) {
        Kdf k = salted(i, false, 1000);
        k.gcm = true;
        return k;
    });
    auto inner = office::workbook::from_bytes(bytes(twice), {.password = pw(Pw)});
    ASSERT_FALSE(inner);
    EXPECT_EQ(inner.error().why(), office::error::reason::corrupt);
    EXPECT_EQ(inner.error().message(), sgcl::string("encrypted-package: an encrypted package inside an encrypted package"));
}
