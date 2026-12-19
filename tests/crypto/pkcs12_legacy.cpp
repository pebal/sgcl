//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// PKCS #12's legacy encryptions and secret bags against the programs that
// write them: OpenSSL 3.6 (`-legacy`, OpenSSL 1.x's defaults of 3DES for the
// key and RC2-40 for the certificates, two-key 3DES, RC2-128, DES for the
// certificates, a MAC of one iteration, a SHA-1 MAC, an empty password in
// both of its forms; RC4 and an MD5 MAC refused by name) and Java's keytool
// (stores of AES and HMAC keys, with and without its legacy encryption),
// read here to what those programs hold; stores of secret keys written here
// read by Java's KeyStore to the same bytes. And the contract at its
// boundaries: a bag sealed under another password than the MAC's, the
// iterations of a legacy bag, SafeContents nested 8 and 9 deep, secret bags
// of another type or of a value that does not read, the accessors past the
// end, the managed pages searched for the secrets.
#include <tests/common/text_bytes.h>
#include <tests/crypto/secret_of.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/managed_scan.h>
#include <tests/common/memory_meter.h>
#include <tests/common/own_new_probe.h>

#include <sgcl/crypto.h>
#include <src/crypto/pkcs12_state.h>   // the encodings of pkcs12 (the library's, DESIGN 571)

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;
namespace p12 = sgcl::crypto::detail::p12;
using sgcl::encoding::asn1;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    // The JDK's bin directory: SGCL_JAVA_HOME's, else Homebrew's openjdk
    std::string jdk() {
        std::string home = std::getenv("SGCL_JAVA_HOME") ? std::getenv("SGCL_JAVA_HOME") : "/opt/homebrew/opt/openjdk";
        return ::access((home + "/bin/java").c_str(), X_OK) == 0 ? home + "/bin/" : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_p12l_" + std::to_string(::getpid()));

        Dir() {
            std::filesystem::create_directories(path);
        }

        ~Dir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }

        std::string operator/(const std::string& name) const {
            return (path / name).string();
        }
    };

    // stdin from /dev/null: OpenSSL opens its console for a passphrase even
    // with -passin, and fails when the program's stdin is a socket
    int sh(const std::string& cmd) {
        return std::system((cmd + " < /dev/null > /dev/null 2>&1").c_str());
    }

    std::string run(const std::string& cmd) {
        std::string out;
        if (FILE* f = ::popen((cmd + " < /dev/null 2>/dev/null").c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
                out.append(buf, n);
            }
            ::pclose(f);
        }
        return out;
    }

    std::string read(const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    void write(const std::string& file, const std::string& data) {
        std::ofstream out(file, std::ios::binary);
        out << data;
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    std::string hex(span<const byte> b) {
        static const char* d = "0123456789abcdef";
        std::string s;
        for (byte x : b) {
            s += d[uint8_t(x) >> 4];
            s += d[uint8_t(x) & 15];
        }
        return s;
    }

    template<class R>
    crypto::errc code(const R& r) {
        return r ? crypto::errc{} : r.error().code();
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    // A key, a CA and a leaf of the key signed by it, by OpenSSL
    struct Material {
        Dir& d;

        explicit Material(Dir& dir) : d(dir) {
            const std::string o = openssl();
            sh(o + " genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -out " + d / "ca.key");
            sh(o + " req -x509 -new -key " + d / "ca.key" + " -subj /CN=p12-ca -days 30 -out " + d / "ca.pem");
            sh(o + " genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out " + d / "leaf.key");
            sh(o + " req -new -key " + d / "leaf.key" + " -subj /CN=p12-leaf -out " + d / "leaf.csr");
            sh(o + " x509 -req -in " + d / "leaf.csr" + " -CA " + d / "ca.pem" + " -CAkey " + d / "ca.key" + " -days 30 -out " + d / "leaf.pem");
            sh(o + " pkey -in " + d / "leaf.key" + " -pubout -outform DER -out " + d / "leaf.pub");
            sh(o + " x509 -in " + d / "leaf.pem" + " -outform DER -out " + d / "leaf.der");
            sh(o + " x509 -in " + d / "ca.pem" + " -outform DER -out " + d / "ca.der");
        }
    };

    // A Java program that prints every entry of a PKCS12 store: its alias,
    // its algorithm and its key's encoded bytes in hex (a secret key's raw bytes)
    constexpr const char* JavaDump = R"(import java.security.*;
import java.io.*;
public class P12Dump {
    public static void main(String[] a) throws Exception {
        KeyStore ks = KeyStore.getInstance("PKCS12");
        try (FileInputStream in = new FileInputStream(a[0])) { ks.load(in, a[1].toCharArray()); }
        for (String alias : java.util.Collections.list(ks.aliases())) {
            Key k = ks.getKey(alias, a[1].toCharArray());
            StringBuilder sb = new StringBuilder();
            for (byte b : k.getEncoded()) sb.append(String.format("%02x", b));
            System.out.println(alias + " " + k.getAlgorithm() + " " + sb);
        }
    }
}
)";

    // alias -> "<algorithm> <hex>" of a store, as Java reads it
    std::map<std::string, std::string> java_dump(const Dir& d, const std::string& store, const std::string& password) {
        write(d / "P12Dump.java", JavaDump);
        std::map<std::string, std::string> out;
        std::istringstream lines(run(jdk() + "java " + d / "P12Dump.java" + " " + store + " " + password));
        std::string alias, alg, h;
        while (lines >> alias >> alg >> h) {
            out[alias] = alg + " " + h;
        }
        return out;
    }
}

// Every legacy encryption OpenSSL writes, read to the key and the chain OpenSSL was given
TEST(Pkcs12_Legacy, OpensslFiles) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Material m(d);
    const std::string base = openssl() + " pkcs12 -export -in " + d / "leaf.pem" + " -inkey " + d / "leaf.key" + " -certfile " + d / "ca.pem" +
                             " -provider legacy -provider default";
    struct Case {
        const char* what;
        std::string args;
        std::string password;
    };
    const Case cases[] = {
        {"-legacy", " -legacy", "pw"},
        {"OpenSSL 1.x defaults (3DES key, RC2-40 certificates)", " -keypbe PBE-SHA1-3DES -certpbe PBE-SHA1-RC2-40 -macalg sha1", "pw"},
        {"two-key 3DES", " -keypbe PBE-SHA1-2DES -certpbe PBE-SHA1-2DES", "pw"},
        {"RC2-128", " -keypbe PBE-SHA1-RC2-128 -certpbe PBE-SHA1-RC2-128", "pw"},
        {"DES certificates (-descert)", " -descert", "pw"},
        {"PBES2 3DES", " -keypbe des-ede3-cbc -certpbe des-ede3-cbc", "pw"},
        {"PBES2 RC2-64", " -keypbe rc2-64-cbc -certpbe rc2-64-cbc", "pw"},
        {"a MAC of one iteration", " -legacy -nomaciter", "pw"},
        {"a SHA-1 MAC", " -macalg sha1", "pw"},
        {"a UTF-8 password", " -legacy", "zażółć"},
        {"an empty password", " -legacy", ""},
        {"an empty password, PBES2", "", ""},
    };
    for (const auto& c : cases) {
        const std::string out = d / "f.p12";
        std::filesystem::remove(out);
        ASSERT_EQ(sh(base + c.args + " -out " + out + " -passout pass:'" + c.password + "'"), 0) << c.what;
        auto p = crypto::pkcs12::parse(bytes(read(out)), bytes(c.password));
        ASSERT_TRUE(p) << c.what << ": " << message(p);
        EXPECT_EQ(p->key_kind(), x509::key_kind::rsa) << c.what;
        auto pub = p->signing_key().public_key_der();
        EXPECT_EQ(text(pub), read(d / "leaf.pub")) << c.what;
        ASSERT_EQ(p->certificates().size(), 2u) << c.what;
        EXPECT_EQ(text(p->certificates()[0].raw()), read(d / "leaf.der")) << c.what;
        EXPECT_EQ(text(p->certificates()[1].raw()), read(d / "ca.der")) << c.what;
        // a wrong password: the MAC
        auto wrong = crypto::pkcs12::parse(bytes(read(out)), crypto::secret_text("wrong").as_span());
        EXPECT_EQ(code(wrong), crypto::errc::authentication) << c.what;
    }
    // RC4 and an MD5 MAC: refused, named
    {
        const std::string out = d / "rc4.p12";
        ASSERT_EQ(sh(base + " -keypbe PBE-SHA1-RC4-128 -certpbe PBE-SHA1-RC4-40 -out " + out + " -passout pass:pw"), 0);
        auto p = crypto::pkcs12::parse(bytes(read(out)), crypto::secret_text("pw").as_span());
        EXPECT_EQ(code(p), crypto::errc::unsupported);
        EXPECT_NE(message(p).find("RC4"), std::string::npos) << message(p);
    }
    {
        const std::string out = d / "md5.p12";
        if (sh(base + " -macalg md5 -out " + out + " -passout pass:pw") == 0) {
            auto p = crypto::pkcs12::parse(bytes(read(out)), crypto::secret_text("pw").as_span());
            EXPECT_EQ(code(p), crypto::errc::unsupported);
            EXPECT_NE(message(p).find("MD5"), std::string::npos) << message(p);
        } else {
            ADD_FAILURE() << "OpenSSL did not write a file of an MD5 MAC";
        }
    }
}

// Java's stores of secret keys (AES, HMAC-SHA-256), with and without its
// legacy encryption, read to the bytes Java's KeyStore reads from them
TEST(Pkcs12_Legacy, JavaSecretStores) {
    if (jdk().empty()) {
        GTEST_SKIP() << "a JDK is the oracle of this test (SGCL_JAVA_HOME, else Homebrew's openjdk)";
    }
    Dir d;
    for (const std::string legacy : {std::string(), std::string(" -J-Dkeystore.pkcs12.legacy")}) {
        const std::string store = d / "store.p12";
        std::filesystem::remove(store);
        const std::string kt = jdk() + "keytool" + legacy + " -storetype PKCS12 -keystore " + store + " -storepass changeit";
        ASSERT_EQ(sh(kt + " -genseckey -alias payments -keyalg AES -keysize 256"), 0);
        ASSERT_EQ(sh(kt + " -genseckey -alias signing -keyalg HmacSHA256 -keysize 256"), 0);
        ASSERT_EQ(sh(kt + " -genkeypair -alias tls -keyalg RSA -keysize 2048 -dname CN=java-leaf"), 0);
        auto java = java_dump(d, store, "changeit");
        ASSERT_EQ(java.size(), 3u) << legacy;
        auto p = crypto::pkcs12::parse(bytes(read(store)), crypto::secret_text("changeit").as_span());
        ASSERT_TRUE(p) << legacy << ": " << message(p);
        ASSERT_EQ(p->secret_count(), 2u) << legacy;
        std::map<std::string, std::string> ours;
        for (size_t i = 0; i < p->secret_count(); ++i) {
            ours[std::string(p->secret_name(i).as_string_view())] = std::string(p->secret_algorithm(i).as_string_view()) + " " + hex(p->secret(i).as_span());
        }
        EXPECT_EQ(ours["payments"], "2.16.840.1.101.3.4.1 " + java["payments"].substr(java["payments"].find(' ') + 1)) << legacy;
        EXPECT_EQ(ours["signing"], "1.2.840.113549.2.9 " + java["signing"].substr(java["signing"].find(' ') + 1)) << legacy;
        auto by_name = p->secret("payments");
        ASSERT_TRUE(by_name);
        EXPECT_EQ(hex(by_name->as_span()), java["payments"].substr(java["payments"].find(' ') + 1));
        // the RSA key and its certificate of the same store
        EXPECT_EQ(p->key_kind(), x509::key_kind::rsa) << legacy;
        ASSERT_EQ(p->certificates().size(), 1u) << legacy;
        EXPECT_EQ(std::string(p->certificates()[0].subject().common_name().as_string_view()), "java-leaf");
    }
}

// Stores of secret keys written here, read by Java's KeyStore and by keytool
TEST(Pkcs12_Legacy, SecretStoresReadByJava) {
    auto aes = crypto::random::secret(32);
    auto mac = crypto::random::secret(32);
    crypto::pkcs12::secret_entry entries[] = {
        {.name = "payments", .algorithm = "2.16.840.1.101.3.4.1", .value = aes.clone()},
        {.name = "signing", .algorithm = "1.2.840.113549.2.9", .value = mac.clone()},
    };
    auto file = crypto::pkcs12::encode_secrets(entries, crypto::secret_text("changeit").as_span(), {.iterations = 10000});
    // read here
    auto p = crypto::pkcs12::parse(file, crypto::secret_text("changeit").as_span());
    ASSERT_TRUE(p) << message(p);
    ASSERT_EQ(p->secret_count(), 2u);
    EXPECT_EQ(p->secret_name(0), "payments");
    EXPECT_EQ(p->secret_algorithm(0), "2.16.840.1.101.3.4.1");
    EXPECT_TRUE(p->secret(0) == aes);
    EXPECT_EQ(p->secret_name(1), "signing");
    EXPECT_TRUE(*p->secret("signing") == mac);
    EXPECT_EQ(p->key_kind(), x509::key_kind::none);
    EXPECT_TRUE(p->certificates().empty());
    if (jdk().empty()) {
        GTEST_SKIP() << "a JDK is the oracle of the rest of this test (SGCL_JAVA_HOME, else Homebrew's openjdk)";
    }
    Dir d;
    write(d / "ours.p12", text(span<const byte>(file.data(), file.size())));
    auto java = java_dump(d, d / "ours.p12", "changeit");
    EXPECT_EQ(java["payments"], "AES " + hex(aes.as_span()));
    EXPECT_EQ(java["signing"], "HmacSHA256 " + hex(mac.as_span()));
    const std::string list = run(jdk() + "keytool -list -storetype PKCS12 -keystore " + d / "ours.p12" + " -storepass changeit");
    EXPECT_NE(list.find("payments"), std::string::npos) << list;
    EXPECT_NE(list.find("SecretKeyEntry"), std::string::npos) << list;
}

namespace {
    asn1 data_content(const vector<asn1>& bags) {
        return asn1::sequence({asn1::object_identifier(p12::data), asn1::explicit_tag(0, asn1::octet_string(asn1::sequence(bags).bytes()))});
    }

    // A PFX of the ContentInfos under a MAC of HMAC-SHA-256 of the password
    vector<byte> pfx_of(const vector<asn1>& contents, const std::string& password, uint32_t mac_iterations = 1) {
        const auto auth_bytes = asn1::sequence(contents).bytes();
        auto salt = crypto::random::bytes(8);
        auto bmp = p12::bmp_password(bytes(password));
        auto key = crypto::detail::pbe::pkcs12_kdf(crypto::hash_id::sha256, 3, bmp.as_span(), salt.as_span(), mac_iterations, 32);
        auto tag = crypto::hmac<crypto::sha256>::of(auth_bytes, key.as_span());
        auto b = asn1::sequence({asn1::integer(3), asn1::sequence({asn1::object_identifier(p12::data), asn1::explicit_tag(0, asn1::octet_string(auth_bytes))}),
                                 asn1::sequence({asn1::sequence({asn1::sequence({asn1::object_identifier(p12::d_sha256), asn1::null()}),
                                                                 asn1::octet_string(kept_bytes(span<const byte>(tag.data(), tag.size())))}),
                                                 asn1::octet_string(salt.as_slice()), asn1::integer(mac_iterations)})})
                     .bytes();
        return vector<byte>(b.data(), b.data() + b.size());
    }

    // The PrivateKeyInfo { 0, { alg }, key } of a secret bag of Java's form
    asn1 java_pki(const std::string& alg, const std::string& key) {
        return asn1::sequence({asn1::integer(0), asn1::sequence({asn1::object_identifier(asn1::oid(alg.c_str()))}), asn1::octet_string(kept_bytes(bytes(key)))});
    }

    // A secret bag of Java's form: its EncryptedPrivateKeyInfo of the PBES2
    // AlgorithmIdentifier a and the ciphertext ct
    asn1 secret_bag_of(const std::string& name, const asn1& a, const vector<byte>& ct) {
        const asn1 epki = asn1::sequence({a, asn1::octet_string(ct)});
        return asn1::sequence({asn1::object_identifier(p12::secret_bag),
                               asn1::explicit_tag(0, asn1::sequence({asn1::object_identifier(p12::shrouded_key_bag), asn1::explicit_tag(0, asn1::octet_string(epki.bytes()))})),
                               asn1::set_of({asn1::sequence({asn1::object_identifier(p12::friendly_name), asn1::set_of({asn1::bmp_string(string(name))})})})});
    }

    // A secret bag sealed under the password, the salt and IV random (the library's writer)
    asn1 secret_bag(const std::string& name, const std::string& alg, const std::string& key, const std::string& password) {
        auto [a, ct] = p12::pbes2_encrypt(java_pki(alg, key).bytes(), bytes(password), 1);
        return secret_bag_of(name, a, ct);
    }

    // The test's own PBES2 of the library writer's form (RFC 8018 A.2, A.4,
    // B.2.5: PBKDF2-HMAC-SHA-256 of one iteration, AES-256-CBC with its PKCS
    // #7 padding) under a salt and an IV the test fixes, so that what another
    // password decrypts it to is the same bytes in every run
    pair<asn1, vector<byte>> pbes2_fixed(span<const byte> plaintext, const std::string& password, span<const byte> salt, span<const byte> iv) {
        auto key = crypto::pbkdf2<crypto::sha256>::derive(bytes(password), salt, 1, 32);
        crypto::aes_cbc c(key.as_span(), iv);
        vector<byte> ct = c.encrypt(plaintext);
        const asn1 kdf = asn1::sequence({asn1::object_identifier(p12::kdf_pbkdf2),
                                         asn1::sequence({asn1::octet_string(kept_bytes(salt)), asn1::integer(1),
                                                         asn1::sequence({asn1::object_identifier(p12::hmac_sha256), asn1::null()})})});
        const asn1 alg = asn1::sequence({asn1::object_identifier(p12::pbes2),
                                         asn1::sequence({kdf, asn1::sequence({asn1::object_identifier(p12::aes256_cbc), asn1::octet_string(kept_bytes(iv))})})});
        return pair<asn1, vector<byte>>(alg, std::move(ct));
    }

    // Whether ct decrypts under the password's key with a PKCS #7 padding that reads
    bool padding_reads(span<const byte> ct, const std::string& password, span<const byte> salt, span<const byte> iv) {
        auto key = crypto::pbkdf2<crypto::sha256>::derive(bytes(password), salt, 1, 32);
        crypto::aes_cbc c(key.as_span(), iv);
        return c.decrypt(ct).has_value();
    }

    // bag wrapped in `depth` SafeContents bags
    asn1 nested(asn1 bag, int depth) {
        for (int i = 0; i < depth; ++i) {
            bag = asn1::sequence({asn1::object_identifier(p12::safe_contents_bag), asn1::explicit_tag(0, asn1::sequence({bag}))});
        }
        return bag;
    }
}

// The contract at its boundaries
TEST(Pkcs12_Legacy, Boundaries) {
    // a bag sealed under another password ("other") than the MAC's ("pw"),
    // parsed with "pw": the parse fails. About one wrong password in 256
    // decrypts to a PKCS #7 padding that reads by chance, so the bag is
    // sealed with a salt and an IV the test fixes, one of each outcome
    // (found with Python's hashlib.pbkdf2_hmac and `openssl enc
    // -aes-256-cbc -nopad`, checked again below), never the writer's random
    // ones, with which this case failed one run in about 256. A padding that
    // does not read: errc::authentication, the one message of a wrong
    // password. A padding that reads: under the MAC that verified "pw" the
    // plaintext is the file's own fault and is named (DESIGN 844, RULES
    // 14.32), errc::malformed: here 47 bytes from 0x80, not one SEQUENCE
    {
        const auto pki = java_pki("2.16.840.1.101.3.4.1", "0123456789abcdef");
        const std::string iv = [] {   // 00 01 ... 0f
            std::string s;
            for (int i = 0; i < 16; ++i) {
                s += char(i);
            }
            return s;
        }();
        struct Case {
            const char* what;
            std::string salt;   // "sgcl-p12l-salt" and two bytes, big-endian: 0 and 343
            bool reads;
            crypto::errc code;
            const char* message;
        };
        const Case cases[] = {
            {"a padding that does not read", std::string("sgcl-p12l-salt\x00\x00", 16), false, crypto::errc::authentication,
             "sgcl::crypto::pkcs12: the content does not decrypt (a wrong password?)"},
            {"a padding that reads by chance", std::string("sgcl-p12l-salt\x01\x57", 16), true, crypto::errc::malformed,
             "sgcl::crypto::pkcs12: a secret bag whose key does not read"},
        };
        for (const auto& c : cases) {
            auto [a, ct] = pbes2_fixed(pki.bytes(), "other", bytes(c.salt), bytes(iv));
            const span<const byte> sealed(ct.data(), ct.size());
            ASSERT_TRUE(padding_reads(sealed, "other", bytes(c.salt), bytes(iv))) << c.what;
            ASSERT_EQ(padding_reads(sealed, "pw", bytes(c.salt), bytes(iv)), c.reads) << c.what;
            // the bag under its own password reads: the seal is the writer's form
            auto own = crypto::pkcs12::parse(pfx_of({data_content({secret_bag_of("a", a, ct)})}, "other"), crypto::secret_text("other").as_span());
            ASSERT_TRUE(own) << c.what << ": " << message(own);
            EXPECT_EQ(text(own->secret(0).as_span()), "0123456789abcdef") << c.what;
            auto p = crypto::pkcs12::parse(pfx_of({data_content({secret_bag_of("a", a, ct)})}, "pw"), crypto::secret_text("pw").as_span());
            EXPECT_EQ(code(p), c.code) << c.what;
            EXPECT_EQ(message(p), c.message) << c.what;
        }
    }
    // SafeContents nested 8 deep read, 9 deep refused
    {
        auto f8 = pfx_of({data_content({nested(secret_bag("deep", "2.16.840.1.101.3.4.1", "0123456789abcdef", "pw"), 8)})}, "pw");
        auto p = crypto::pkcs12::parse(f8, crypto::secret_text("pw").as_span());
        ASSERT_TRUE(p) << message(p);
        EXPECT_EQ(p->secret_count(), 1u);
        EXPECT_EQ(p->secret_name(0), "deep");
        auto f9 = pfx_of({data_content({nested(secret_bag("deep", "2.16.840.1.101.3.4.1", "0123456789abcdef", "pw"), 9)})}, "pw");
        auto q = crypto::pkcs12::parse(f9, crypto::secret_text("pw").as_span());
        EXPECT_EQ(code(q), crypto::errc::unsupported);
        EXPECT_NE(message(q).find("nested"), std::string::npos) << message(q);
    }
    // the file's order across nesting: a, (b, (c)), d
    {
        auto bag = [](const char* n) { return secret_bag(n, "2.16.840.1.101.3.4.1", "k", "pw"); };
        const asn1 inner = asn1::sequence({asn1::object_identifier(p12::safe_contents_bag), asn1::explicit_tag(0, asn1::sequence({bag("c")}))});
        const asn1 outer = asn1::sequence({asn1::object_identifier(p12::safe_contents_bag), asn1::explicit_tag(0, asn1::sequence({bag("b"), inner}))});
        auto p = crypto::pkcs12::parse(pfx_of({data_content({bag("a"), outer, bag("d")})}, "pw"), crypto::secret_text("pw").as_span());
        ASSERT_TRUE(p) << message(p);
        ASSERT_EQ(p->secret_count(), 4u);
        EXPECT_EQ(std::string(p->secret_name(0).as_string_view()) + std::string(p->secret_name(1).as_string_view()) + std::string(p->secret_name(2).as_string_view()) +
                      std::string(p->secret_name(3).as_string_view()),
                  "abcd");
    }
    // a secret bag of another type: kept, its type as the algorithm
    {
        const asn1 other = asn1::sequence({asn1::object_identifier(p12::secret_bag),
                                           asn1::explicit_tag(0, asn1::sequence({asn1::object_identifier(asn1::oid("1.2.3.4.5")),
                                                                                 asn1::explicit_tag(0, asn1::octet_string(kept_bytes(bytes("raw value"))))}))});
        auto p = crypto::pkcs12::parse(pfx_of({data_content({other})}, "pw"), crypto::secret_text("pw").as_span());
        ASSERT_TRUE(p) << message(p);
        ASSERT_EQ(p->secret_count(), 1u);
        EXPECT_EQ(p->secret_algorithm(0), "1.2.3.4.5");
        EXPECT_EQ(text(p->secret(0).as_span()), "raw value");
        EXPECT_EQ(p->secret_name(0), "");
    }
    // a secret bag of Java's type whose value is not an EncryptedPrivateKeyInfo
    {
        const asn1 bad = asn1::sequence({asn1::object_identifier(p12::secret_bag),
                                         asn1::explicit_tag(0, asn1::sequence({asn1::object_identifier(p12::shrouded_key_bag),
                                                                               asn1::explicit_tag(0, asn1::octet_string(kept_bytes(bytes("not DER"))))}))});
        EXPECT_EQ(code(crypto::pkcs12::parse(pfx_of({data_content({bad})}, "pw"), crypto::secret_text("pw").as_span())), crypto::errc::malformed);
    }
    // the accessors past the end, a name not there
    {
        auto aes = crypto::random::bytes(16);
        crypto::pkcs12::secret_entry e[] = {{.name = "k", .algorithm = "2.16.840.1.101.3.4.1", .value = secret_of(aes.as_span())}};
        auto p = crypto::pkcs12::parse(crypto::pkcs12::encode_secrets(e, crypto::secret_text("pw").as_span(), {.iterations = 1}), crypto::secret_text("pw").as_span());
        ASSERT_TRUE(p);
        EXPECT_THROW((void)p->secret(1), std::out_of_range);
        EXPECT_THROW((void)p->secret_name(1), std::out_of_range);
        EXPECT_THROW((void)p->secret_algorithm(1), std::out_of_range);
        EXPECT_FALSE(p->secret("absent"));
        EXPECT_FALSE(p->secret("K"));   // case-sensitive
        EXPECT_THROW((void)p->signing_key(), std::logic_error);
    }
    // encode_secrets: no entry, an algorithm that is not an OID, iterations of 0
    {
        auto aes = crypto::random::bytes(16);
        EXPECT_THROW(crypto::pkcs12::encode_secrets(span<const crypto::pkcs12::secret_entry>(), crypto::secret_text("pw").as_span()), std::invalid_argument);
        crypto::pkcs12::secret_entry bad[] = {{.name = "k", .algorithm = "AES", .value = secret_of(aes.as_span())}};
        EXPECT_THROW(crypto::pkcs12::encode_secrets(bad, crypto::secret_text("pw").as_span()), std::invalid_argument);
        crypto::pkcs12::secret_entry good[] = {{.name = "k", .algorithm = "2.16.840.1.101.3.4.1", .value = secret_of(aes.as_span())}};
        EXPECT_THROW(crypto::pkcs12::encode_secrets(good, crypto::secret_text("pw").as_span(), {.iterations = 0}), std::invalid_argument);
        // an empty value and an empty name
        crypto::pkcs12::secret_entry empty[] = {{.name = "", .algorithm = "2.16.840.1.101.3.4.1", .value = crypto::secret_bytes()}};
        auto p = crypto::pkcs12::parse(crypto::pkcs12::encode_secrets(empty, crypto::secret_text("pw").as_span(), {.iterations = 1}), crypto::secret_text("pw").as_span());
        ASSERT_TRUE(p) << message(p);
        EXPECT_EQ(p->secret(0).size(), 0u);
    }
}

// max_iterations reaches the legacy bags: a bag of 2048 iterations read
// with max_iterations 2048, refused at 2047 (the MAC's count is lower)
TEST(Pkcs12_Legacy, IterationsOfALegacyBag) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Material m(d);
    const std::string out = d / "f.p12";
    ASSERT_EQ(sh(openssl() + " pkcs12 -export -legacy -provider legacy -provider default -in " + d / "leaf.pem" + " -inkey " + d / "leaf.key" +
                 " -iter 2048 -maciter -out " + out + " -passout pass:pw"),
              0);
    const std::string f = read(out);
    EXPECT_TRUE(crypto::pkcs12::parse(bytes(f), crypto::secret_text("pw").as_span(), {.max_iterations = 2048}));
    auto r = crypto::pkcs12::parse(bytes(f), crypto::secret_text("pw").as_span(), {.max_iterations = 2047});
    EXPECT_EQ(code(r), crypto::errc::unsupported);
    EXPECT_NE(message(r).find("max_iterations"), std::string::npos) << message(r);
}

// The secrets read leave no byte in a managed page (1000 reads)
TEST(Pkcs12_Legacy, NothingSecretInManagedMemory) {
    std::vector<managed_scan::bytes_t> patterns;
    const std::string key = "secret-key-bytes-0123456789-abcdef";
    patterns.emplace_back(key.begin(), key.end());
    crypto::pkcs12::secret_entry e[] = {{.name = "k", .algorithm = "2.16.840.1.101.3.4.1", .value = secret_of(bytes(key))}};
    auto file = crypto::pkcs12::encode_secrets(e, crypto::secret_text("pw").as_span(), {.iterations = 1});
    const std::string f(reinterpret_cast<const char*>(file.data()), file.size());
    const size_t found = managed_scan::found_after(patterns, [&] {
        for (int i = 0; i < 1000; ++i) {
            auto p = crypto::pkcs12::parse(bytes(f), crypto::secret_text("pw").as_span());
            ASSERT_TRUE(p);
            auto s = p->secret(0);
            ASSERT_EQ(s.size(), key.size());
        }
    });
    EXPECT_EQ(found, 0u) << "a secret's byte in managed memory";
}

// A store read: its memory per secret entry (a unit: one more secret bag of
// a 32-byte key, encrypted and named), unmanaged through own_new_probe in
// every build (this program replaces operator new), managed through
// EXPECT_MEMORY_LINEAR in Debug. The entries are kept (the store's
// vector of secrets: name, algorithm, value), nothing else grows with them
TEST(Pkcs12_Legacy, ParseMemoryIsLinear) {
    const crypto::pkcs12::options o{.iterations = 1};
    auto gen = [&](size_t n) {
        std::string key(32, 'k');
        vector<crypto::pkcs12::secret_entry> entries;
        for (size_t i = 0; i < n; ++i) {
            entries.push_back({string("key-" + std::to_string(i)), string("2.16.840.1.101.3.4.1.42"), secret_of(bytes(key))});
        }
        return crypto::pkcs12::encode_secrets(entries, crypto::secret_text("pw").as_span(), o);
    };
    auto f = [&](const vector<byte>& file) {
        auto p = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span(), o);
        memory_linearity::keep(&p);
        EXPECT_TRUE(p && p->secret_count() > 0);
    };
    auto measure = [&](size_t n) {
        const auto file = gen(n);
        f(file);
        own_new_probe::meter m;
        f(file);
        m.stop();
        return pair<double, double>(double(m.peak_bytes()), double(m.allocated_bytes()));
    };
    const size_t n = 32;
    const auto a = measure(n), b = measure(4 * n);
    const double peak = (b.first - a.first) / double(3 * n), allocated = (b.second - a.second) / double(3 * n);
    // Release: 256 and 1584 a secret — the entry kept (its name, its OID, its
    // 32 bytes in plain memory), the decryption's and the derivation's
    // buffers freed as each bag is read
    EXPECT_LE(peak, 384.0) << "unmanaged peak bytes a secret";
    EXPECT_LE(allocated, 2048.0) << "unmanaged bytes allocated a secret";
    // Debug, managed: 128 a secret: 48 for the bags read where they lie, 80
    // for the decrypted PrivateKeyInfo of each bag copied once for its parse
    // (crypto::detail::ZeroedBytes: asn1::parse needs an owner, which a
    // secret_bytes is not; zeroed at once, its block left to the sweep;
    // DESIGN 826); the entries are unmanaged. The bound keeps the slack of 48
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 32, .peak_per_unit = 176, .allocated_per_unit = 176,
                                                           .which = memory_linearity::memory::managed});
}
