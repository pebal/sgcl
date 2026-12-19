//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// PKCS #11 (pkcs11.h) against the test token (pkcs11_token/token.cpp: a
// module whose cryptography is OpenSSL's) and against macOS's own provider
// (/usr/lib/ssh-keychain.dylib, a module this tree did not write: the ABI
// read from the specification against an independent one). Keys of every
// kind made on the token; their signatures verified by the module's public
// keys and by OpenSSL; OAEP from the module's encrypt_oaep decrypted on the
// token; ECDH against the module's ecdh_key; a certificate and a CMS
// signature made with a token's key. And the contract at its boundaries:
// a path that is not a module, a library without C_GetFunctionList, a second
// load of a path, a wrong PIN then a locked one, a label of two keys, a key
// whose public half is nowhere, the token removed, a device error, a
// mechanism missing, use after close, the async forms, four threads on one
// session, a token's key not exported, RFC 7512 URIs.
#include <tests/common/sanitizer_slowdown.h>
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/helper_path.h>

#include <sgcl/async.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <src/crypto/pkcs11_state.h>   // the decoding of attributes (the library's, DESIGN 571)

#include <openssl/evp.h>
#include <openssl/rsa.h>
#include <openssl/x509.h>

#include <atomic>
#include <chrono>
#include <pthread.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#else
#include <sys/syscall.h>
#endif
#include <cstdio>
#include <cstring>
#include <exception>
#include <unistd.h>
#include <string>
#include <thread>
#include <vector>

extern char** environ;

#include <sgcl/core/collector.h>

using namespace sgcl;
namespace p11 = sgcl::crypto::pkcs11;
namespace x509 = sgcl::crypto::x509;

namespace {
    const char* token_path() {
#if defined(SGCL_TEST_PKCS11_TOKEN)
        return helper_path(SGCL_TEST_PKCS11_TOKEN);
#else
        return "";
#endif
    }

    // The token's own functions, through the dynamic loader's plain handle
    // (an io::library is a handle of a tracked word: never in a static)
    void* token_symbol(const char* name) {
        static void* lib = ::dlopen(token_path(), RTLD_NOW);
        return lib ? ::dlsym(lib, name) : nullptr;
    }

    // The token's fault switches (token.cpp: sgcl_test_token_control)
    void control(int what, unsigned long arg = 0) {
        reinterpret_cast<void (*)(int, unsigned long)>(token_symbol("sgcl_test_token_control"))(what, arg);
    }

    unsigned long count(int what) {
        return reinterpret_cast<unsigned long (*)(int)>(token_symbol("sgcl_test_token_count"))(what);
    }

    template<class R>
    crypto::errc code(const R& r) {
        return r ? crypto::errc{} : r.error().code();
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // A session of the token, logged in, after a reset
    p11::session fresh() {
        control(0);
        auto m = p11::module::load(string(token_path()));
        EXPECT_TRUE(m) << message(m);
        auto s = m->open("signing", true);
        EXPECT_TRUE(s) << message(s);
        EXPECT_TRUE(s->login(crypto::secret_text("1234").as_span()));
        return *s;
    }

    // OpenSSL's verification of a signature by the key's SubjectPublicKeyInfo
    bool openssl_verify(const vector<byte>& spki, const EVP_MD* md, const std::string& message, const vector<byte>& sig, bool pss = false) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(spki.data());
        EVP_PKEY* k = d2i_PUBKEY(nullptr, &p, long(spki.size()));
        if (!k) {
            return false;
        }
        EVP_MD_CTX* m = EVP_MD_CTX_new();
        EVP_PKEY_CTX* pc = nullptr;
        bool ok = EVP_DigestVerifyInit(m, &pc, md, nullptr, k) == 1;
        if (ok && pss) {
            ok = EVP_PKEY_CTX_set_rsa_padding(pc, RSA_PKCS1_PSS_PADDING) == 1 && EVP_PKEY_CTX_set_rsa_pss_saltlen(pc, RSA_PSS_SALTLEN_DIGEST) == 1;
        }
        ok = ok && EVP_DigestVerify(m, reinterpret_cast<const unsigned char*>(sig.data()), sig.size(), reinterpret_cast<const unsigned char*>(message.data()),
                                    message.size()) == 1;
        EVP_MD_CTX_free(m);
        EVP_PKEY_free(k);
        return ok;
    }

    vector<byte> spki_of(const p11::private_key& k) {
        return x509::signing_key(k).public_key_der();
    }
}

// The module, its slots and its token as the token describes them
TEST(Pkcs11, ModuleSlotsToken) {
    control(0);
    auto m = p11::module::load(string(token_path()));
    ASSERT_TRUE(m) << message(m);
    EXPECT_EQ(m->description(), "sgcl test token");
    EXPECT_EQ(m->manufacturer(), "sgcl tests");
    EXPECT_EQ(m->version(), (pair<int, int>(2, 40)));
    auto with = m->slots();
    ASSERT_TRUE(with);
    ASSERT_EQ(with->size(), 1u);
    EXPECT_EQ((*with)[0].id, 0u);
    EXPECT_TRUE((*with)[0].token_present);
    EXPECT_EQ((*with)[0].description, "test reader 1");
    auto all = m->slots(false);
    ASSERT_TRUE(all);
    ASSERT_EQ(all->size(), 2u);
    EXPECT_FALSE((*all)[1].token_present);
    EXPECT_TRUE((*all)[1].removable);
    auto t = m->token(0);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->label, "signing");
    EXPECT_EQ(t->model, "test token");
    EXPECT_EQ(t->serial_number, "0001");
    EXPECT_TRUE(t->login_required);
    EXPECT_TRUE(t->user_pin_initialized);
    EXPECT_FALSE(t->protected_authentication_path);
    // no token in slot 1; no slot 7; no token of that label
    EXPECT_EQ(code(m->token(1)), crypto::errc::unavailable);
    EXPECT_NE(message(m->token(1)).find("CKR_TOKEN_NOT_PRESENT"), std::string::npos) << message(m->token(1));
    EXPECT_EQ(code(m->open(7)), crypto::errc::unavailable);
    EXPECT_EQ(code(m->open("absent")), crypto::errc::not_found);
    // the constructor
    p11::module same{string(token_path())};
    EXPECT_EQ(same.description(), "sgcl test token");
}

// A key of every kind made on the token: its signatures verified by the
// module's public key and by OpenSSL
TEST(Pkcs11, SignaturesOfEveryKind) {
    auto s = fresh();
    struct Case {
        x509::key_kind kind;
        crypto::hash_id hash;
        const EVP_MD* md;
    };
    const Case cases[] = {{x509::key_kind::rsa, crypto::hash_id::sha256, EVP_sha256()},
                          {x509::key_kind::p256, crypto::hash_id::sha256, EVP_sha256()},
                          {x509::key_kind::p384, crypto::hash_id::sha384, EVP_sha384()},
                          {x509::key_kind::p521, crypto::hash_id::sha512, EVP_sha512()},
                          {x509::key_kind::ed25519, crypto::hash_id::sha512, nullptr}};
    const std::string invoice = "invoice 2026/10/0001";
    for (const auto& c : cases) {
        auto k = s.generate(c.kind, {.label = "k", .bits = 2048});
        ASSERT_TRUE(k) << int(c.kind) << ": " << message(k);
        EXPECT_EQ(k->kind(), c.kind);
        EXPECT_EQ(k->label(), "k");
        EXPECT_EQ(k->id().size(), 20u) << "the SHA-1 of the public key";
        auto sig = k->sign(c.hash, bytes(invoice));
        ASSERT_TRUE(sig) << int(c.kind) << ": " << message(sig);
        const auto& pub = k->public_key();
        bool ours = false;
        switch (c.kind) {
            case x509::key_kind::rsa: ours = pub.rsa().verify(c.hash, bytes(invoice), *sig); break;
            case x509::key_kind::p256: ours = pub.p256().verify_digest(crypto::digest(c.hash, bytes(invoice)), *sig); break;
            case x509::key_kind::p384: ours = pub.p384().verify_digest(crypto::digest(c.hash, bytes(invoice)), *sig); break;
            case x509::key_kind::p521: ours = pub.p521().verify_digest(crypto::digest(c.hash, bytes(invoice)), *sig); break;
            case x509::key_kind::ed25519: ours = pub.ed25519().verify(bytes(invoice), *sig); break;
            default: break;
        }
        EXPECT_TRUE(ours) << int(c.kind);
        EXPECT_TRUE(openssl_verify(spki_of(*k), c.md, invoice, *sig)) << int(c.kind);
        // the digest form
        if (c.kind != x509::key_kind::ed25519) {
            auto d = crypto::digest(c.hash, bytes(invoice));
            auto sd = k->sign_digest(c.hash, d);
            ASSERT_TRUE(sd);
            EXPECT_TRUE(openssl_verify(spki_of(*k), c.md, invoice, *sd)) << int(c.kind);
            EXPECT_EQ(code(k->sign_digest(c.hash, span<const byte>(d.data(), d.size() - 1))), crypto::errc::unsupported);
        } else {
            EXPECT_EQ(code(k->sign_digest(c.hash, crypto::digest(c.hash, bytes(invoice)))), crypto::errc::unsupported);
        }
    }
}

namespace {
    // A function over any signer, as a program writes it (DESIGN 663): a
    // token's key passes, its result an expected
    auto signs_with(const req::declares<crypto::family::signer> auto& key, const std::string& message) {
        return key.sign(bytes(message));
    }
}

// sign(message), the signer family's form (DESIGN 663): the signature a
// key of the module of each kind gives (RSA PKCS #1 v1.5 over SHA-256,
// ECDSA in DER over the curve's hash, Ed25519 over the message), verified
// by OpenSSL with that hash and by the module's public key; the empty
// message; the async form; a copy and a moved-from handle (the same key);
// the token's errors as sign(h, message)'s
TEST(Pkcs11, SignOfTheSignerFamily) {
    static_assert(req::declares<p11::private_key, crypto::family::signer>);
    auto s = fresh();
    struct Case {
        x509::key_kind kind;
        const EVP_MD* md;
    };
    const Case cases[] = {{x509::key_kind::rsa, EVP_sha256()},
                          {x509::key_kind::p256, EVP_sha256()},
                          {x509::key_kind::p384, EVP_sha384()},
                          {x509::key_kind::p521, EVP_sha512()},
                          {x509::key_kind::ed25519, nullptr}};
    for (const auto& c : cases) {
        SCOPED_TRACE(int(c.kind));
        auto k = s.generate(c.kind, {.label = "family", .bits = 2048});
        ASSERT_TRUE(k) << message(k);
        for (const std::string m : {std::string("invoice 2026/10/0002"), std::string()}) {
            auto sig = signs_with(*k, m);
            ASSERT_TRUE(sig) << message(sig);
            EXPECT_TRUE(openssl_verify(spki_of(*k), c.md, m, *sig)) << "OpenSSL, the hash of the kind";
            const auto& pub = k->public_key();
            switch (c.kind) {
                case x509::key_kind::rsa: EXPECT_TRUE(pub.rsa().verify(bytes(m), *sig)); break;   // the family's verify: RS256
                case x509::key_kind::p256: EXPECT_TRUE(pub.p256().verify(bytes(m), *sig)); break;
                case x509::key_kind::p384: EXPECT_TRUE(pub.p384().verify(bytes(m), *sig)); break;
                case x509::key_kind::p521: EXPECT_TRUE(pub.p521().verify(bytes(m), *sig)); break;
                case x509::key_kind::ed25519: EXPECT_TRUE(pub.ed25519().verify(bytes(m), *sig)); break;
                default: break;
            }
        }
        // RSA's and Ed25519's are deterministic: sign(message) is sign(h, message) of the kind's hash
        if (c.kind == x509::key_kind::rsa || c.kind == x509::key_kind::ed25519) {
            EXPECT_EQ(*k->sign(bytes("x")), *k->sign(crypto::hash_id::sha256, bytes("x")));
        }
    }
    auto k = s.generate(x509::key_kind::p256, {.label = "copies"});
    ASSERT_TRUE(k);
    // a copy and a moved-from handle are the same key
    p11::private_key copy = *k;
    p11::private_key taken = std::move(copy);
    auto from_moved = copy.sign(bytes("moved"));
    ASSERT_TRUE(from_moved);
    EXPECT_TRUE(taken.public_key().p256().verify(bytes("moved"), *from_moved));
    // the async form, its message owned by the frame
    auto task = async::spawn([](p11::private_key key) -> async::task<bool> {
        auto sig = co_await key.async_sign(vector<byte>(from_range, bytes("async")));
        co_return sig && key.public_key().p256().verify(bytes("async"), *sig);
    }(*k));
    EXPECT_TRUE(task.wait());
    // the token's errors, as sign(h, message) gives them
    control(3);
    auto dev = k->sign(bytes("x"));
    EXPECT_EQ(code(dev), crypto::errc::unavailable);
    EXPECT_NE(message(dev).find("CKR_DEVICE_ERROR"), std::string::npos) << message(dev);
    control(4, crypto::detail::ck::M_ECDSA);
    EXPECT_EQ(code(k->sign(bytes("x"))), crypto::errc::unsupported);
    control(5);
    EXPECT_TRUE(k->sign(bytes("x")));
    control(1);
    auto gone = k->sign(bytes("x"));
    EXPECT_EQ(code(gone), crypto::errc::unavailable);
    EXPECT_NE(message(gone).find("CKR_DEVICE_REMOVED"), std::string::npos) << message(gone);
    auto gone_async = async::spawn([](p11::private_key key) -> async::task<crypto::errc> {
        auto sig = co_await key.async_sign(vector<byte>(from_range, bytes("x")));
        co_return sig ? crypto::errc{} : sig.error().code();
    }(*k));
    EXPECT_EQ(gone_async.wait(), crypto::errc::unavailable);
    control(2);
    ASSERT_TRUE(s.close());
    EXPECT_EQ(code(k->sign(bytes("x"))), crypto::errc::unavailable);
}

// The key on a token is a handle of the atomic protocol (DESIGN 267, 788):
// one word that atomic<private_key> and atomic_ref<private_key> hold, a
// copy loaded from either the same key (its signature verifies under the
// stored key's public half), a compare-exchange that fails loads what is
// there
TEST(Pkcs11, AKeyIsAHandleOfTheAtomicProtocol) {
    static_assert(sgcl::req::handle<p11::private_key> && sizeof(p11::private_key) == sizeof(void*));
    auto s = fresh();
    auto a = s.generate(x509::key_kind::p256, {.label = "atomic-a"});
    ASSERT_TRUE(a) << message(a);
    auto b = s.generate(x509::key_kind::ed25519, {.label = "atomic-b"});
    ASSERT_TRUE(b) << message(b);
    sgcl::atomic<p11::private_key> shared(*a);
    EXPECT_EQ(shared.load().kind(), x509::key_kind::p256);
    shared.store(*b);
    p11::private_key loaded = shared.load();
    EXPECT_EQ(loaded.kind(), x509::key_kind::ed25519);
    auto sig = loaded.sign(bytes("through the atomic"));
    ASSERT_TRUE(sig) << message(sig);
    EXPECT_TRUE(b->public_key().ed25519().verify(bytes("through the atomic"), *sig));
    p11::private_key expected = *a;   // not what is there: the exchange fails and loads b
    EXPECT_FALSE(shared.compare_exchange_strong(expected, *a));
    EXPECT_EQ(expected.kind(), x509::key_kind::ed25519);
    EXPECT_TRUE(shared.compare_exchange_strong(expected, *a));
    EXPECT_EQ(shared.load().kind(), x509::key_kind::p256);
    p11::private_key slot = *a;
    sgcl::atomic_ref<p11::private_key> ref(slot);
    p11::private_key previous = ref.exchange(*b);
    EXPECT_EQ(previous.kind(), x509::key_kind::p256);
    EXPECT_EQ(slot.kind(), x509::key_kind::ed25519);
    ref.store(*a);
    EXPECT_EQ(slot.kind(), x509::key_kind::p256);
}

// RSA's other operations: PSS, OAEP decryption on the token
TEST(Pkcs11, RsaPssAndOaep) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::rsa, {.label = "rsa", .bits = 2048});
    ASSERT_TRUE(k);
    const std::string m = "a message";
    auto pss = k->sign_pss(crypto::hash_id::sha256, bytes(m));
    ASSERT_TRUE(pss) << message(pss);
    EXPECT_TRUE(k->public_key().rsa().verify_pss(crypto::hash_id::sha256, bytes(m), *pss));
    EXPECT_TRUE(openssl_verify(spki_of(*k), EVP_sha256(), m, *pss, true));
    auto ct = k->public_key().rsa().encrypt_oaep(crypto::hash_id::sha256, bytes("the content key"));
    auto pt = k->decrypt_oaep(crypto::hash_id::sha256, ct);
    ASSERT_TRUE(pt) << message(pt);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(pt->as_span().data()), pt->size()), "the content key");
    // a ciphertext changed: authentication
    auto bad = ct;
    bad[10] ^= byte{1};
    EXPECT_EQ(code(k->decrypt_oaep(crypto::hash_id::sha256, bad)), crypto::errc::authentication);
    // PSS and OAEP of an EC key
    auto e = s.generate(x509::key_kind::p256, {.label = "ec"});
    ASSERT_TRUE(e);
    EXPECT_EQ(code(e->sign_pss(crypto::hash_id::sha256, bytes(m))), crypto::errc::unsupported);
    EXPECT_EQ(code(e->decrypt_oaep(crypto::hash_id::sha256, ct)), crypto::errc::unsupported);
}

// An Ed448 key (and a key of no kind) is not made on a token: refused with
// errc::unsupported before the token is asked (no C_GenerateKeyPair reaches
// it: before the fix the request went out as CKM_EC_KEY_PAIR_GEN with
// Ed25519's OID, the token answered CKR_ATTRIBUTE_VALUE_INVALID, read as
// errc::unavailable); an Ed25519 key after it is one call of the token
TEST(Pkcs11, GenerateOfEd448IsUnsupported) {
    auto s = fresh();
    const unsigned long before = count(6);
    auto k = s.generate(x509::key_kind::ed448, {.label = "ed448"});
    EXPECT_EQ(code(k), crypto::errc::unsupported) << message(k);
    EXPECT_EQ(count(6), before) << "no C_GenerateKeyPair for Ed448";
    EXPECT_EQ(code(s.generate(x509::key_kind::none, {.label = "none"})), crypto::errc::unsupported);
    EXPECT_EQ(count(6), before) << "no C_GenerateKeyPair for no kind";
    auto e = s.generate(x509::key_kind::ed25519, {.label = "ed25519"});
    ASSERT_TRUE(e) << message(e);
    EXPECT_EQ(count(6), before + 1);
    EXPECT_EQ(count(2), 2u) << "the Ed25519 pair alone on the token";
}

// ECDH on the token against the module's own ECDH key
TEST(Pkcs11, Ecdh) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "dh"});
    ASSERT_TRUE(k);
    auto mine = crypto::p256::ecdh_key::generate();
    auto z = k->derive(mine.public_key());
    ASSERT_TRUE(z) << message(z);
    auto want = mine.shared_secret(crypto::p256::public_key::from_bytes(k->public_key().p256().bytes()).value());
    ASSERT_TRUE(want);
    EXPECT_TRUE(z->as_span().size() == 32 && std::memcmp(z->as_span().data(), want->bytes().data(), 32) == 0);
    // a peer of another curve
    auto other = crypto::p384::ecdh_key::generate();
    EXPECT_EQ(code(k->derive(other.public_key())), crypto::errc::invalid_key);
    // the derived object is gone
    EXPECT_EQ(count(2), 2u) << "the key pair alone";
}

// A certificate and a CMS signature made with a key on the token, verified by OpenSSL and the module
TEST(Pkcs11, CertificatesAndCmsWithATokenKey) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "invoices"});
    ASSERT_TRUE(k);
    auto cert = value_of(x509::create_certificate({.common_name = "Invoices", .email_addresses = {"invoices@example.test"},
                                          .ext_key_usages = {x509::ext_key_usage::email_protection}},
                                         *k));
    const unsigned char* p = reinterpret_cast<const unsigned char*>(cert.raw().data());
    X509* x = d2i_X509(nullptr, &p, long(cert.raw().size()));
    ASSERT_NE(x, nullptr);
    EVP_PKEY* pk = X509_get0_pubkey(x);
    EXPECT_EQ(X509_verify(x, pk), 1) << "OpenSSL verifies the token's signature of the certificate";
    X509_free(x);
    // stored and read back
    ASSERT_TRUE(s.store(cert, "invoices", k->id()));
    auto back = s.certificate("invoices");
    ASSERT_TRUE(back);
    EXPECT_TRUE(*back == cert);
    auto all = s.certificates();
    ASSERT_TRUE(all);
    EXPECT_EQ(all->size(), 1u);
    // CMS
    auto signed_data = value_of(crypto::cms::sign(bytes("content"), cert, *k));
    x509::certificate_pool roots;
    roots.add(cert);
    crypto::cms::verify_options vo;
    vo.chain.roots = roots;
    auto v = crypto::cms::verify(signed_data, vo);
    ASSERT_TRUE(v) << message(v);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(v->content.data()), v->content.size()), "content");
    // the key of the certificate's id: the public half from the certificate when no public object holds it
    auto by_id = s.key_by_id(k->id());
    ASSERT_TRUE(by_id);
    EXPECT_EQ(by_id->kind(), x509::key_kind::p256);
    // a token's key is not exported: pkcs12::encode
    x509::chain chain;
    chain.push_back(cert);
    EXPECT_THROW(crypto::pkcs12::encode(*k, chain, crypto::secret_text("pw").as_span()), std::logic_error);
}

namespace {
    // A CAdES signature's task (it runs when awaited) of a token's key made
    // from a copy of the key's handle that is gone when this returns: the
    // signing_key kept the handle object's address (module review D1)
    SGCL_NOINLINE async::task<expected<vector<byte>, crypto::error>> sign_later(const p11::private_key& k, const x509::certificate& cert) {
        p11::private_key copy = k;
        return crypto::cades::async_sign(vector<byte>(from_range, bytes("later")), cert, x509::signing_key(copy), {});
    }

    // The same through a stamper, whose callable keeps the key
    SGCL_NOINLINE crypto::tsp::stamper stamper_later(const p11::private_key& k, const x509::certificate& cert) {
        p11::private_key copy = k;
        return crypto::tsp::local_stamper(cert, x509::signing_key(copy), {.policy = "1.3.6.1.4.1.99999.1"});
    }

    // The stack where those frames lay written over, as the next calls would
    SGCL_NOINLINE void scrub_stack() {
        volatile unsigned char b[65536];
        for (size_t i = 0; i < sizeof b; ++i) {
            b[i] = 0xa5;
        }
    }
}

// A signing_key of a token's key holds the key's handle, not a view of the
// handle object it was made from: a task or a stamper that keeps it signs
// after that object is gone (RULES 3.5: a view made from a handle binds to
// its state). The old view read the dead stack copy as a handle
TEST(Pkcs11, ASigningKeyKeepsTheTokensKey) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "kept"});
    ASSERT_TRUE(k);
    auto cert = value_of(x509::create_certificate({.common_name = "Kept"}, *k));
    auto tsa = value_of(x509::create_certificate({.common_name = "Kept TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true}, *k));
    auto task = sign_later(*k, cert);
    scrub_stack();
    auto signature = task.wait();
    ASSERT_TRUE(signature) << message(signature);
    x509::certificate_pool roots;
    roots.add(cert);
    crypto::esig::verify_options vo;
    vo.chain.roots = roots;
    auto v = crypto::cades::verify(*signature, vo);
    EXPECT_TRUE(v) << message(v);
    auto stamper = stamper_later(*k, tsa);
    scrub_stack();
    crypto::tsp::request rq(crypto::sha256::of(bytes("stamped")));
    auto stamp = stamper(rq).wait();
    EXPECT_TRUE(stamp) << message(stamp);
}

// A token that fails while a format signs (the device removed after the
// certificate was made): every function that signs through
// x509::signing_key and has an error answers the token's error, its code
// and its message as pkcs11::private_key::sign gives them (RULES §4
// "Errors": a device's failure is data from outside), nothing thrown:
// x509::create_certificate, create_certificate_request, cms::sign,
// smime::sign and tsp::respond among them (DESIGN 1035; on the code before
// they threw std::runtime_error, the others too before review 1000 O-3).
// The same once the key's session is closed: the token's answer to a
// closed session
TEST(Pkcs11, ATokensFailureIsTheSigningFunctionsError) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "failing"});
    ASSERT_TRUE(k);
    auto cert = value_of(x509::create_certificate({.common_name = "Failing"}, *k));
    auto tsa = value_of(x509::create_certificate({.common_name = "Failing TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true}, *k));
    const x509::signing_key key(*k);
    const vector<byte> leaf_key = key.public_key_der();
    control(1);   // the token removed: every C_Sign from here fails
    auto direct = k->sign(bytes("data"));
    ASSERT_FALSE(direct);
    crypto::errc want = direct.error().code();
    std::string said = message(direct);
    auto same = [&](auto&& f, const char* what) {
        try {
            auto r = f();
            ASSERT_FALSE(r) << what;
            EXPECT_EQ(r.error().code(), want) << what;
            EXPECT_EQ(message(r), said) << what;
        } catch (const std::exception& e) {
            ADD_FAILURE() << what << " threw: " << e.what();
        }
    };
    crypto::tsp::request rq(crypto::sha256::of(bytes("stamped")));
    auto every = [&] {
        same([&] { return crypto::cades::sign(bytes("data"), cert, key); }, "cades::sign");
        same([&] { return crypto::cades::sign_detached(bytes("data"), cert, key); }, "cades::sign_detached");
        same([&] { return crypto::cades::async_sign(vector<byte>(from_range, bytes("data")), cert, key, {}).wait(); }, "cades::async_sign");
        same([&] { return crypto::jades::sign(bytes("data"), cert, key); }, "jades::sign");
        same([&] { return crypto::jades::sign_detached(bytes("data"), cert, key); }, "jades::sign_detached");
        same([&] { return crypto::jades::async_sign(vector<byte>(from_range, bytes("data")), cert, key, {}).wait(); }, "jades::async_sign");
        same([&] { return crypto::xades::sign_enveloping(bytes("data"), cert, key); }, "xades::sign_enveloping");
        same([&] { return crypto::xades::sign_detached(bytes("data"), "data.bin", cert, key); }, "xades::sign_detached");
        same([&] { return crypto::xades::sign_enveloped("<doc><a>1</a></doc>", cert, key); }, "xades::sign_enveloped");
        auto stamper = crypto::tsp::local_stamper(tsa, key, {.policy = "1.3.6.1.4.1.99999.1"});
        same([&] { return stamper(rq).wait(); }, "tsp::local_stamper");
        same([&] { return x509::create_certificate({.common_name = "Again"}, key); }, "x509::create_certificate");
        same([&] { return x509::create_certificate({.common_name = "Leaf"}, leaf_key, cert, key); },
             "x509::create_certificate (issuer)");
        same([&] { return x509::create_certificate_request({.common_name = "Again"}, key); }, "x509::create_certificate_request");
        same([&] { return crypto::cms::sign(bytes("data"), cert, key); }, "cms::sign");
        same([&] { return crypto::cms::sign(bytes("data"), cert, key, {.detached = true}); }, "cms::sign (options)");
        same([&] { return crypto::smime::sign(bytes("Content-Type: text/plain\r\n\r\nx\r\n"), cert, key); }, "smime::sign");
        same([&] { return crypto::smime::sign(bytes("Content-Type: text/plain\r\n\r\nx\r\n"), cert, key, {}); }, "smime::sign (options)");
        same([&] { return crypto::tsp::respond(rq.to_der(), tsa, key, {.policy = "1.3.6.1.4.1.99999.1"}); }, "tsp::respond");
    };
    every();
    control(2);   // inserted again: the same key signs
    EXPECT_TRUE(crypto::cades::sign(bytes("data"), cert, key));
    EXPECT_TRUE(x509::create_certificate({.common_name = "Again"}, key));
    // the key's session closed: the token's answer, by every function alike
    ASSERT_TRUE(s.close());
    auto closed = k->sign(bytes("data"));
    ASSERT_FALSE(closed);
    want = closed.error().code();
    said = message(closed);
    every();
}

// RFC 7512's rules on repeats and empty values (rfc7512.txt:436-442, 475-477,
// 511-512, 567; the grammar at 262-269): an attribute of the path given
// twice, a query attribute the RFC defines given twice, a type, slot-id or
// library-version that is empty or not of its grammar, pin-source beside
// pin-value: malformed, each named; a vendor attribute of the query may
// repeat; an empty token, object or id names the empty value; an empty
// module-path is given and is not an absolute path; %2F in a path decodes to
// '/', %00 in a module-path is refused (review 1000 O-2). On the code before
// the last of a repeat won and an empty module-path counted as none
TEST(Pkcs11, UriRepeatsAndEmptyValues) {
    namespace d = p11::detail;
    auto refused = [](const char* uri, const char* why) {
        d::Uri u;
        const char* r = d::parse_uri(uri, u);
        ASSERT_NE(r, nullptr) << uri;
        EXPECT_NE(std::string(r).find(why), std::string::npos) << uri << ": " << r;
    };
    for (const char* name : {"token", "manufacturer", "serial", "model", "library-manufacturer", "library-description", "object", "id",
                             "slot-manufacturer", "slot-description", "vendor-x"}) {
        refused(("pkcs11:" + std::string(name) + "=a;" + name + "=b").c_str(), "given twice in the path");
        refused(("pkcs11:" + std::string(name) + "=a;object=c;" + name + "=a").c_str(), "given twice in the path");   // the same value twice too
    }
    refused("pkcs11:type=private;type=private", "given twice in the path");
    refused("pkcs11:slot-id=1;slot-id=2", "given twice in the path");
    refused("pkcs11:library-version=1.2;library-version=1", "given twice in the path");
    for (const char* name : {"pin-source", "pin-value", "module-name", "module-path"}) {
        refused(("pkcs11:object=a?" + std::string(name) + "=/x&" + name + "=/y").c_str(), "given twice");
    }
    refused("pkcs11:object=a?pin-source=file:/p&pin-value=1234", "pin-source and pin-value");
    refused("pkcs11:type=", "a type that is not");
    refused("pkcs11:type=bogus", "a type that is not");
    refused("pkcs11:slot-id=", "slot-id");
    refused("pkcs11:slot-id=1a", "slot-id");
    refused("pkcs11:library-version=", "library-version");
    refused("pkcs11:library-version=1.", "library-version");
    refused("pkcs11:library-version=.2", "library-version");
    // what the RFC allows
    d::Uri u;
    EXPECT_EQ(d::parse_uri("pkcs11:token=;object=;id=?x-vendor=1&x-vendor=2", u), nullptr) << "empty values of the path, a vendor query attribute repeated";
    EXPECT_TRUE(u.has_token && u.token.empty());
    EXPECT_TRUE(u.has_object && u.object.empty());
    EXPECT_TRUE(u.has_id && u.id.empty());
    EXPECT_FALSE(u.has_module_path);
    d::Uri v;
    EXPECT_EQ(d::parse_uri("pkcs11:slot-id=17;library-version=3;type=cert;object=a%2Fb?module-path=", v), nullptr);
    EXPECT_EQ(v.object, "a/b");
    EXPECT_TRUE(v.has_module_path && v.module_path.empty());
    d::Uri w;
    EXPECT_EQ(d::parse_uri("pkcs11:library-version=3.14;id=%00%01%00", w), nullptr);
    EXPECT_EQ(w.id, (std::vector<uint8_t>{0, 1, 0})) << "an id is bytes: %00 is one";
    // the public forms: an empty module-path is a module-path
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "uri key"});
    ASSERT_TRUE(k);
    const auto pin = crypto::secret_text("1234");
    const p11::uri_options allow{.allow_module_path = true};
    auto empty_path = p11::private_key::from_uri("pkcs11:object=uri%20key?module-path=", pin.as_span(), allow);
    ASSERT_FALSE(empty_path);
    EXPECT_EQ(empty_path.error().code(), crypto::errc::malformed);
    EXPECT_NE(message(empty_path).find("not an absolute path"), std::string::npos) << message(empty_path);
    auto m = p11::module::load(string(token_path()));
    ASSERT_TRUE(m) << message(m);
    auto beside = p11::private_key::from_uri(*m, "pkcs11:object=uri%20key?module-path=", pin.as_span());
    ASSERT_FALSE(beside);
    EXPECT_NE(message(beside).find("beside its module"), std::string::npos) << message(beside);
    auto twice = p11::private_key::from_uri(*m, "pkcs11:object=uri%20key;object=other", pin.as_span());
    ASSERT_FALSE(twice);
    EXPECT_EQ(twice.error().code(), crypto::errc::malformed);
    EXPECT_NE(message(twice).find("given twice"), std::string::npos) << message(twice);
    // a path written with %2F reads as the path; a %00 in it is refused
    std::string escaped = token_path();
    for (size_t at = 0; (at = escaped.find('/', at)) != std::string::npos; at += 3) {
        escaped.replace(at, 1, "%2F");
    }
    auto by_escaped = p11::private_key::from_uri(string("pkcs11:object=uri%20key?module-path=" + escaped), pin.as_span(), allow);
    EXPECT_TRUE(by_escaped) << message(by_escaped);
    auto nul = p11::private_key::from_uri(string("pkcs11:object=uri%20key?module-path=" + escaped + "%00"), pin.as_span(), allow);
    ASSERT_FALSE(nul);
    EXPECT_EQ(nul.error().code(), crypto::errc::malformed);
}

// cms::decrypt and smime::decrypt with a token's key: refused by name. They
// read a signing_key's key as the module's own key of its kind, and a
// token's key is a handle of another type (module review, the type
// confusion of the key a signing_key views)
TEST(Pkcs11, DecryptionWithATokensKeyIsRefused) {
    auto s = fresh();
    for (auto kind : {x509::key_kind::p256, x509::key_kind::rsa}) {
        auto k = s.generate(kind, {.label = "decrypting"});
        ASSERT_TRUE(k);
        auto cert = value_of(x509::create_certificate({.common_name = "Decrypting", .email_addresses = {"d@example.test"}}, *k));
        x509::chain to;
        to.push_back(cert);
        auto env = crypto::cms::encrypt(bytes("sealed"), to);
        auto d = crypto::cms::decrypt(env, cert, x509::signing_key(*k));
        ASSERT_FALSE(d);
        EXPECT_EQ(d.error().code(), crypto::errc::unsupported) << message(d);
        auto mail = crypto::smime::encrypt(bytes("Content-Type: text/plain\r\n\r\nsealed\r\n"), to);
        auto m = crypto::smime::decrypt(mail, cert, x509::signing_key(*k));
        ASSERT_FALSE(m);
        EXPECT_EQ(m.error().code(), crypto::errc::unsupported) << message(m);
    }
}

// The objects a session lists, found by label and id, destroyed
TEST(Pkcs11, ObjectsFindAndDestroy) {
    auto s = fresh();
    auto a = s.generate(x509::key_kind::p256, {.label = "a", .id = vector<byte>{byte{1}}});
    ASSERT_TRUE(a);
    EXPECT_EQ(a->id(), (vector<byte>{byte{1}}));
    auto b = s.generate(x509::key_kind::ed25519, {.label = "b", .token = false});
    ASSERT_TRUE(b);
    auto all = s.objects();
    ASSERT_TRUE(all);
    EXPECT_EQ(all->size(), 4u);
    auto priv = s.objects(p11::object_class::private_key);
    ASSERT_TRUE(priv);
    ASSERT_EQ(priv->size(), 2u);
    for (const auto& o : *priv) {
        EXPECT_TRUE(o.key == x509::key_kind::p256 || o.key == x509::key_kind::ed25519);
    }
    EXPECT_TRUE(s.key("a"));
    EXPECT_EQ(code(s.key("c")), crypto::errc::not_found);
    EXPECT_EQ(code(s.key_by_id(slice<const byte>(vector<byte>{byte{9}}))), crypto::errc::not_found);
    // two keys of one label
    ASSERT_TRUE(s.generate(x509::key_kind::p256, {.label = "a"}));
    auto twice = s.key("a");
    EXPECT_EQ(code(twice), crypto::errc::invalid_key);
    EXPECT_NE(message(twice).find("two private keys"), std::string::npos);
    // destroyed
    p11::object o;
    o.kind = p11::object_class::private_key;
    o.label = "b";
    o.id = b->id();
    ASSERT_TRUE(s.destroy(o));
    EXPECT_EQ(code(s.key("b")), crypto::errc::not_found);
    EXPECT_EQ(code(s.destroy(o)), crypto::errc::not_found);
    // random bytes
    auto r = s.random(32);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size(), 32u);
    EXPECT_TRUE(s.random(0));
}

// The PIN: wrong, then right, twice, logged out; locked after three wrong
TEST(Pkcs11, Pin) {
    control(0);
    auto m = p11::module::load(string(token_path()));
    ASSERT_TRUE(m);
    auto s = m->open(0, true);
    ASSERT_TRUE(s);
    // a key needs the login
    EXPECT_FALSE(s->generate(x509::key_kind::p256, {.label = "x"}));
    auto wrong = s->login(crypto::secret_text("0000").as_span());
    EXPECT_EQ(code(wrong), crypto::errc::authentication);
    EXPECT_NE(message(wrong).find("CKR_PIN_INCORRECT"), std::string::npos);
    EXPECT_TRUE(s->login(crypto::secret_text("1234").as_span()));
    EXPECT_TRUE(s->login(crypto::secret_text("1234").as_span())) << "a user already logged in is not an error";
    EXPECT_TRUE(s->logout());
    EXPECT_TRUE(s->logout()) << "logged out twice";
    EXPECT_EQ(code(s->login(crypto::secret_text("0000").as_span())), crypto::errc::authentication);
    EXPECT_EQ(code(s->login(crypto::secret_text("0000").as_span())), crypto::errc::authentication);
    auto locked = s->login(crypto::secret_text("0000").as_span());
    EXPECT_EQ(code(locked), crypto::errc::unavailable);
    EXPECT_NE(message(locked).find("CKR_PIN_LOCKED"), std::string::npos);
    EXPECT_EQ(code(s->login(crypto::secret_text("1234").as_span())), crypto::errc::unavailable);
    // a PIN pad
    control(0);
    control(7, 1);
    auto pad = m->open(0);
    ASSERT_TRUE(pad);
    EXPECT_TRUE(m->token(0)->protected_authentication_path);
    EXPECT_TRUE(pad->login_with_reader());
    control(7, 0);
}

// The faults: the token removed, a device error, a mechanism missing, a key
// whose public half is nowhere, use after close
TEST(Pkcs11, Faults) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "f"});
    ASSERT_TRUE(k);
    control(3);
    auto dev = k->sign(crypto::hash_id::sha256, bytes("x"));
    EXPECT_EQ(code(dev), crypto::errc::unavailable);
    EXPECT_NE(message(dev).find("CKR_DEVICE_ERROR"), std::string::npos) << message(dev);
    EXPECT_TRUE(k->sign(crypto::hash_id::sha256, bytes("x"))) << "the next call works";
    control(4, crypto::detail::ck::M_ECDSA);
    EXPECT_EQ(code(k->sign(crypto::hash_id::sha256, bytes("x"))), crypto::errc::unsupported);
    control(5);
    // public objects not made: RSA's half from the private key's modulus, EC's nowhere
    control(6, 1);
    auto r = s.generate(x509::key_kind::rsa, {.label = "r", .bits = 2048});
    ASSERT_TRUE(r) << message(r);
    EXPECT_TRUE(r->public_key().rsa().verify(crypto::hash_id::sha256, bytes("y"), *r->sign(crypto::hash_id::sha256, bytes("y"))));
    auto e = s.generate(x509::key_kind::p256, {.label = "e", .id = vector<byte>{byte{7}}});
    EXPECT_EQ(code(e), crypto::errc::invalid_key);
    control(6, 0);
    // removed
    control(1);
    auto gone = k->sign(crypto::hash_id::sha256, bytes("x"));
    EXPECT_EQ(code(gone), crypto::errc::unavailable);
    EXPECT_NE(message(gone).find("CKR_DEVICE_REMOVED"), std::string::npos);
    control(2);
    // closed: the session, then the module
    ASSERT_TRUE(s.close());
    EXPECT_TRUE(s.close()) << "closed twice";
    EXPECT_EQ(code(k->sign(crypto::hash_id::sha256, bytes("x"))), crypto::errc::unavailable);
    EXPECT_EQ(code(s.login(crypto::secret_text("1234").as_span())), crypto::errc::unavailable);
}

// A path that is not a module, a library without C_GetFunctionList, a
// second load of a path, close() of one
TEST(Pkcs11, Loading) {
    EXPECT_EQ(code(p11::module::load("/nonexistent/module.so")), crypto::errc::unavailable);
    // libSystem has no C_GetFunctionList
    auto no_list = p11::module::load("/usr/lib/libSystem.B.dylib");
    EXPECT_EQ(code(no_list), crypto::errc::unavailable);
    EXPECT_NE(message(no_list).find("C_GetFunctionList"), std::string::npos) << message(no_list);
    EXPECT_THROW(p11::module("/nonexistent/module.so"), std::exception);
    control(0);
    auto a = p11::module::load(string(token_path()));
    ASSERT_TRUE(a);
    const unsigned long before = count(0);
    auto b = p11::module::load(string(token_path()));
    ASSERT_TRUE(b);
    EXPECT_EQ(count(0), before) << "a second load of the path is not a second C_Initialize";
    auto sb = b->open(0);
    ASSERT_TRUE(sb);
    // closing one closes the path's initialization
    const unsigned long finals = count(1);
    EXPECT_TRUE(a->close());
    EXPECT_EQ(count(1), finals + 1);
    EXPECT_TRUE(a->close()) << "closed twice";
    EXPECT_EQ(count(1), finals + 1);
    EXPECT_EQ(code(b->slots()), crypto::errc::unavailable);
    EXPECT_EQ(code(sb->login(crypto::secret_text("1234").as_span())), crypto::errc::unavailable);
    EXPECT_EQ(b->description(), "");
    // a new load after: initialized again
    auto c = p11::module::load(string(token_path()));
    ASSERT_TRUE(c) << message(c);
    EXPECT_EQ(count(0), before + 1);
    EXPECT_TRUE(c->slots());
}

// The async forms on the blocking pool, and four threads on one session
TEST(Pkcs11, AsyncAndThreads) {
    auto s = fresh();
    ASSERT_TRUE(s.logout());
    auto task = async::spawn([](p11::session s) -> async::task<bool> {
        auto wrong = co_await s.async_login(crypto::secret_bytes(4));   // a wrong PIN of four zero bytes
        if (wrong || wrong.error().code() != crypto::errc::authentication) {
            co_return false;
        }
        crypto::secret_bytes pin(4);
        std::memcpy(pin.as_span().data(), "1234", 4);
        if (!co_await s.async_login(std::move(pin))) {
            co_return false;
        }
        auto k = co_await s.async_generate(x509::key_kind::p256, {.label = "async"});
        if (!k) {
            co_return false;
        }
        auto sig = co_await k->async_sign(crypto::hash_id::sha256, vector<byte>(from_range, bytes("async")));
        co_return sig && k->public_key().p256().verify_digest(crypto::sha256::of(bytes("async")), *sig);
    }(s));
    EXPECT_TRUE(task.wait());
    auto k = s.generate(x509::key_kind::p256, {.label = "threads"});
    ASSERT_TRUE(k);
    // the threads sign through copies of the key held on their own stacks
    std::vector<std::thread> signers;
    std::atomic<int> ok{0};
    for (int t = 0; t < 4; ++t) {
        signers.emplace_back([&ok, &k] {
            p11::private_key mine = *k;
            for (int i = 0; i < 20; ++i) {
                auto sig = mine.sign(crypto::hash_id::sha256, span<const byte>(reinterpret_cast<const byte*>("t"), 1));
                if (sig && mine.public_key().p256().verify_digest(crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>("t"), 1)), *sig)) {
                    ++ok;
                }
            }
        });
    }
    for (auto& th : signers) {
        th.join();
    }
    EXPECT_EQ(ok.load(), 80);
}

namespace {
    bool token_wait(int what, unsigned long ms) {
        return reinterpret_cast<bool (*)(int, unsigned long)>(token_symbol("sgcl_test_token_wait"))(what, ms);
    }
}

// module::close() while four threads sign on the module (the review of
// c1-g13's M2): C_Finalize waits for the call inside the token, no call
// reaches the token after it, and each sign either succeeds or is
// errc::unavailable. One C_Sign is held inside the token (the token's
// gate) while close() runs on another thread; when a call of this thread
// is refused, close() has begun. The token opens its gate itself when
// C_Finalize comes beside the held call (the defect: close() called
// C_Finalize at once, and the token counted it, count 4); a correct close()
// waits for the call, so the gate stays shut until this test opens it — the
// wait for it to open is bounded (500 ms) only for the defect, which shows
// in microseconds; correct code never opens it, whatever the load
TEST(Pkcs11, CloseWaitsForCallsInFlight) {
    auto s = fresh();
    auto m = p11::module::load(string(token_path()));   // the same initialization
    ASSERT_TRUE(m);
    auto k = s.generate(x509::key_kind::p256, {.label = "close"});
    ASSERT_TRUE(k);
    const unsigned long finals = count(1);
    control(8);   // the next C_Sign waits inside the token
    std::atomic<int> signed_ok{0}, refused{0}, other{0};
    std::vector<std::thread> signers;
    for (int t = 0; t < 4; ++t) {
        signers.emplace_back([&] {
            p11::private_key mine = *k;
            for (;;) {
                auto sig = mine.sign(crypto::hash_id::sha256, span<const byte>(reinterpret_cast<const byte*>("c"), 1));
                if (sig) {
                    ++signed_ok;
                } else {
                    ++(sig.error().code() == crypto::errc::unavailable ? refused : other);
                    return;
                }
            }
        });
    }
    ASSERT_TRUE(token_wait(0, 60000)) << "no C_Sign reached the gate";
    std::atomic<bool> closed{false};
    std::thread closer([&] {
        p11::module mine = *m;
        closed = mine.close().has_value();
    });
    while (code(m->slots()) != crypto::errc::unavailable) {
        std::this_thread::yield();   // close() has not begun
    }
    const bool opened_by_finalize = token_wait(1, 500);
    control(9);
    closer.join();
    for (auto& th : signers) {
        th.join();
    }
    EXPECT_FALSE(opened_by_finalize) << "C_Finalize came while a call was inside the token";
    EXPECT_EQ(count(4), 0u) << "C_Finalize beside a call";
    EXPECT_EQ(count(5), 0u) << "a call after C_Finalize";
    EXPECT_EQ(count(1), finals + 1);
    EXPECT_TRUE(closed.load());
    EXPECT_EQ(refused.load(), 4);
    EXPECT_EQ(other.load(), 0);
    EXPECT_GE(signed_ok.load(), 1);   // the held call ends as it began: signed
}

// What the collector does with a module nobody holds (DESIGN 666, 685: the
// path's initialization a managed object, held by the module's states and
// their sessions', counted, and by the process's registry while it is the
// path's live one): a
// session dropped while its module lives is closed by its destructor in
// the sweep (C_CloseSession); a session keeps the initialization of a
// module whose own handle is gone; once neither is held the initialization
// is finalized (C_Finalize, which ends the token's sessions), and a load
// after it initializes again. Expected counts from the token's own
// counters (pkcs11_token/token.cpp: 0 C_Initialize, 1 C_Finalize, 3 the
// sessions open)
TEST(Pkcs11, AModuleNobodyHoldsIsFinalized) {
    collector::force_collect(true);   // what earlier tests let go: finalized before the counts are read
    control(0);
    const unsigned long inits = count(0), finals = count(1);
    optional<p11::module> held;
    optional<p11::session> kept;
    off_frame([&] {
        auto m = p11::module::load(string(token_path()));
        ASSERT_TRUE(m) << message(m);
        auto first = m->open(0);
        ASSERT_TRUE(first) << message(first);
        auto second = m->open(0);
        ASSERT_TRUE(second) << message(second);
        held = *m;
        kept = *second;
    });
    ASSERT_TRUE(held && kept);
    EXPECT_EQ(count(0), inits + 1);
    EXPECT_EQ(count(3), 2u);
    collector::force_collect(true);   // the first session: unreachable, its module held
    EXPECT_EQ(count(3), 1u) << "a session dropped beside a live module is closed by the sweep";
    EXPECT_EQ(count(1), finals);
    held.reset();
    collector::force_collect(true);   // the module's handle gone, the session holds the initialization
    EXPECT_EQ(count(1), finals) << "finalized while a session held it";
    EXPECT_TRUE(kept->login(crypto::secret_text("1234").as_span())) << "the session's module still initialized";
    kept.reset();
    collector::force_collect(true);
    EXPECT_EQ(count(1), finals + 1) << "the initialization nobody holds not finalized";
    EXPECT_EQ(count(3), 0u);
    off_frame([&] {
        auto again = p11::module::load(string(token_path()));
        ASSERT_TRUE(again) << message(again);
        EXPECT_EQ(count(0), inits + 2) << "a load after the finalization initializes again";
        EXPECT_TRUE(again->slots());
    });
}

// A module loaded and dropped, then loaded again after the collection's
// weak phase and before its sweep (review of fix-shared-ptr D1): the new
// load shares the path's initialization, which the old state's sweep does
// not finalize under it. Fails with the registry naming the initialization by
// a weak_ptr: the load then found the entry cleared, got
// CKR_CRYPTOKI_ALREADY_INITIALIZED (not its own), and the old state's sweep
// ran C_Finalize: slots() CKR_CRYPTOKI_NOT_INITIALIZED for good
TEST(Pkcs11, AModuleReloadedBeforeTheSweepWorks) {
    collector::force_collect(true);
    control(0);
    std::thread([] {
        auto m = p11::module::load(string(token_path()));
        EXPECT_TRUE(m) << message(m);
    }).join();
    const unsigned long finals = count(1);
    optional<p11::module> again;
    {
        collector::stepper step(true);
        step.advance_to(collector::stepper::phase::marked);   // the dropped state found dead, not yet swept
        off_frame([&] {
            auto m = p11::module::load(string(token_path()));
            ASSERT_TRUE(m) << message(m);
            again = *m;
        });
        step.finish_cycle();   // the old state swept
    }
    ASSERT_TRUE(again);
    collector::force_collect(true);
    EXPECT_TRUE(again->slots()) << message(again->slots());
    EXPECT_EQ(count(1), finals) << "finalized under a live module";
}

// A session dropped together with its module, the module initialized by
// another part of the process (owned = false: not the library's to
// finalize) (review of fix-shared-ptr D2): the session's destructor closes
// its session (C_CloseSession). Fails when the session's destructor left it
// to C_Finalize, which the library never calls for a module it does not
// own: the session stayed open. The test initializes the token itself first
// and finalizes it at its end
TEST(Pkcs11, ASessionOfAModuleNotOursIsClosed) {
    namespace ck = sgcl::crypto::detail::ck;
    collector::force_collect(true);   // the earlier tests' modules finalized: the token is not initialized
    control(0);
    ck::FUNCTION_LIST* fl = nullptr;
    ASSERT_EQ(reinterpret_cast<ck::RV (*)(ck::FUNCTION_LIST**)>(token_symbol("C_GetFunctionList"))(&fl), ck::OK);
    ck::C_INITIALIZE_ARGS args{};
    args.flags = ck::F_OS_LOCKING_OK;
    ASSERT_EQ(fl->C_Initialize(&args), ck::OK);   // the program's own initialization
    std::thread([] {
        auto m = p11::module::load(string(token_path()));   // CKR_CRYPTOKI_ALREADY_INITIALIZED: not owned
        ASSERT_TRUE(m) << message(m);
        auto s = m->open(0);
        ASSERT_TRUE(s) << message(s);
        EXPECT_EQ(count(3), 1u);
    }).join();
    collector::force_collect(true);
    collector::force_collect(true);
    EXPECT_EQ(count(3), 0u) << "the session of a module not the library's left open";
    EXPECT_EQ(fl->C_Finalize(nullptr), ck::OK);   // the program's initialization ended
}

// A collection whose sweep reaches a dropped module and its session (DESIGN
// 685): their destructors take the registry's lock, the last one runs
// C_Finalize under it, and a load after it initializes again. Nothing
// allocates managed memory under that lock (NothingAllocatesUnderTheRegistrysLock
// counts it), so no sweep waits on an allocation that waits for it. In its
// own process, with an alarm of 60 s as the net: a destructor that hangs on
// the lock ends the child with SIGALRM
TEST(Pkcs11, ASweepFinalizesUnderTheRegistrysLock) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            ::alarm(60);
            collector::force_collect(true);
            control(0);
            const unsigned long finals = count(1);
            std::thread([] {
                auto m = p11::module::load(string(token_path()));
                if (!m || !m->open(0)) {
                    std::exit(2);
                }
            }).join();
            collector::force_collect(true);
            collector::force_collect(true);
            const bool closed = count(3) == 0 && count(1) == finals + 1;   // the session closed, the module finalized
            off_frame([] {
                auto again = p11::module::load(string(token_path()));   // the path's entry stored again
                if (!again || !again->slots()) {
                    std::exit(3);
                }
            });
            std::exit(closed ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}

namespace {
    // A child program's case, its stderr read until it closes; the child's
    // own alarm (60 s) ends a hang
    struct ChildRun {
        int status = -1;
        std::string err;
    };

    ChildRun run_child(const char* program, const char* argument) {
        ChildRun run;
        int fd[2];
        if (::pipe(fd) != 0) {
            return run;
        }
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, fd[1], 2);
        posix_spawn_file_actions_addclose(&actions, fd[0]);
        posix_spawn_file_actions_addclose(&actions, fd[1]);
        std::string path(program), arg(argument);
        char* argv[] = {path.data(), arg.data(), nullptr};
        pid_t pid = 0;
        const int spawned = ::posix_spawn(&pid, path.c_str(), &actions, nullptr, argv, environ);
        posix_spawn_file_actions_destroy(&actions);
        ::close(fd[1]);
        if (spawned != 0) {
            ::close(fd[0]);
            return run;
        }
        char buf[512];
        for (ssize_t n; (n = ::read(fd[0], buf, sizeof buf)) > 0;) {
            run.err.append(buf, size_t(n));
        }
        ::close(fd[0]);
        ::waitpid(pid, &run.status, 0);
        return run;
    }
}

// No managed memory is allocated under the registry's lock (RULES 3.8, DESIGN
// 685), which the states' destructors in the sweep take: counted by the
// engine's count of each thread's allocations, in a child built with
// assertions on and with pkcs11.cpp compiled so (crypto/assert/pkcs11_cases.cpp).
// self_check: an allocation under the lock is counted (the count is live);
// lifecycle: every section of the lock — the first load of a path, a shared
// load, sessions opened, dropped states swept, a load after the
// finalization, a load during a close that waits for a call in flight, a
// close — and 0 counted. Fails (lifecycle counted 6) on fix-shared-ptr's FIX
// 3, whose load made the Initialized and inserted the path's node and the
// tree's header under the lock
TEST(Pkcs11, NothingAllocatesUnderTheRegistrysLock) {
#if defined(SGCL_PKCS11_ASSERT_CASES)
    const ChildRun self = run_child(helper_path(SGCL_PKCS11_ASSERT_CASES), "self_check");
    EXPECT_TRUE(WIFEXITED(self.status) && WEXITSTATUS(self.status) == 0) << self.status << ": " << self.err;
    EXPECT_NE(self.err.find("self_check: 1 counted"), std::string::npos) << self.err;
    const ChildRun life = run_child(helper_path(SGCL_PKCS11_ASSERT_CASES), "lifecycle");
    EXPECT_TRUE(WIFEXITED(life.status) && WEXITSTATUS(life.status) == 0) << life.status << ": " << life.err;
    EXPECT_NE(life.err.find("lifecycle: 0 allocated under the lock"), std::string::npos) << life.err;
#else
    GTEST_SKIP() << "the shared library: the assertion cases link pkcs11.cpp beside the static library only";
#endif
}

// The ceiling test's pieces (DESIGN 1117): the counts its child and its
// terminate handler read, in static storage (plain atomics, no tracked word;
// the child is a process of its own), and the hold its collector is given
namespace {
    namespace ceiling {
        std::atomic<int> rounds{0};          // main's rounds begun
        std::atomic<int> loader_rounds{0};   // the loader's rounds ended
        std::atomic<long> progress{0};       // loads, sessions and pieces of both threads
        std::atomic<long> main_pieces{0};
        std::atomic<long> loader_pieces{0};
        std::atomic<long> main_mark{0};      // main's pieces when it last saw a cycle end
        std::atomic<long> loader_mark{0};    // the loader's
        std::atomic<size_t> main_cycles{0};
        std::atomic<size_t> loader_cycles{0};
        std::atomic<size_t> limit{0};
        std::atomic<size_t> held_cycle{0};   // the cycle whose sweep a hold held last
        std::atomic<long> holds{0};
        std::atomic<long> reached{0};        // holds that saw the heap at the ceiling
        std::atomic<bool> stop{false};
        std::atomic<pthread_t> main_thread{};
        std::atomic<pthread_t> loader_thread{};
        std::atomic<long> main_tid{0};       // Linux's thread ids, for /proc
        std::atomic<long> loader_tid{0};

        long own_tid() noexcept {
#if defined(__APPLE__)
            return 0;
#else
            return long(::syscall(SYS_gettid));
#endif
        }

        // Whether a thread is blocked (on a lock, a futex, a condition, a
        // collection), as against running or runnable: the kernel's own answer
        // (Mach's thread_info; Linux's state in /proc/self/task/<tid>/stat, S
        // or D), so a thread a busy machine keeps from its core reads as
        // runnable. No answer reads as runnable. The Linux form is UNTESTED
        bool blocked(pthread_t thread, long tid) noexcept {
#if defined(__APPLE__)
            (void)tid;
            if (!thread) {
                return false;
            }
            thread_basic_info_data_t info{};
            mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
            if (thread_info(pthread_mach_thread_np(thread), THREAD_BASIC_INFO, reinterpret_cast<thread_info_t>(&info), &count) != KERN_SUCCESS) {
                return false;
            }
            return info.run_state == TH_STATE_WAITING || info.run_state == TH_STATE_UNINTERRUPTIBLE;
#else
            (void)thread;
            if (tid == 0) {
                return false;
            }
            char path[64];
            std::snprintf(path, sizeof path, "/proc/self/task/%ld/stat", tid);
            const int fd = ::open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                return false;
            }
            char text[512];
            const ssize_t n = ::read(fd, text, sizeof text - 1);
            ::close(fd);
            if (n <= 0) {
                return false;
            }
            text[n] = 0;
            const char* end = std::strrchr(text, ')');   // the state follows the name's ") "
            return end && end[1] == ' ' && (end[2] == 'S' || end[2] == 'D');
#endif
        }

        // A managed object whose destructor, run by a sweep, holds that sweep
        // (one hold a cycle) until the two threads have made 512 units more (a
        // round is 67 units, 48 of them pieces: about 367 pieces, 11.5 MiB), so
        // that the collector stays most of a heap behind them and their
        // allocations meet the ceiling in every run whatever the machine's load
        // (57 to 74 of the 95 to 110 holds a run of 600 rounds saw it, Release;
        // at least one is asserted): before, a run
        // reached it only when the machine kept the collector from running
        // (in 8 runs of the form before without a hold, Release, none waited
        // at the ceiling, 4.6 to 7.6 MiB in use at most, and a mutant load
        // that allocated a piece under the registry's lock passed 3 of 3;
        // with the hold this test hangs on it, 6 of 6). The hold ends at
        // once when the heap is at the ceiling and the threads have stopped,
        // waiting for a collection, and when both threads are blocked (the
        // kernel's state, 10 polls in a row) with no unit made: they wait for
        // each other behind one that waits for this sweep (a load waiting for
        // the close of its path, which a dropped state's destructor in this
        // sweep runs: settled() in src/crypto/pkcs11.cpp), never a wait on
        // itself. A
        // thread kept from its core by a busy machine is runnable, not
        // blocked, so the hold waits for it: no clock decides (an idle limit
        // of 10 ms x the sanitizer's slowdown ended every hold of a run of the
        // thread sanitizer's build at a load of 100, the ceiling never met).
        // It reads atomics and the threads' states only and touches no other
        // object (RULES 3.8)
        struct SweepHold {
            int unused = 0;

            ~SweepHold() {
                const size_t cycle = collector::get_statistics().cycles + 1;   // the one this sweep ends
                size_t last = held_cycle.load();
                if (stop.load() || last == cycle || !held_cycle.compare_exchange_strong(last, cycle)) {
                    return;
                }
                ++holds;
                const long start = progress.load();
                bool at_ceiling = false;
                long seen = start;
                int both_blocked = 0;   // polls in a row
                while (!stop.load() && seen - start < 512) {
                    std::this_thread::sleep_for(std::chrono::microseconds(100));
                    const size_t live = collector::get_statistics().live_bytes;
                    at_ceiling = at_ceiling || live + (size_t(1) << 20) >= limit.load();   // within the two threads' caches of 8 pages
                    const long now = progress.load();
                    if (now != seen) {
                        seen = now;
                        both_blocked = 0;
                    } else if (at_ceiling) {
                        break;
                    } else if (blocked(main_thread.load(), main_tid.load()) && blocked(loader_thread.load(), loader_tid.load())) {
                        if (++both_blocked == 10) {
                            break;
                        }
                    } else {
                        both_blocked = 0;
                    }
                }
                reached += at_ceiling;
            }
        };

        void note_cycle(std::atomic<size_t>& cycles, std::atomic<long>& mark, const std::atomic<long>& pieces) {
            if (const size_t c = collector::get_statistics().cycles; c != cycles.load()) {
                cycles = c;
                mark = pieces.load();
            }
        }

        void piece(std::atomic<long>& pieces) {
            vector<byte> garbage(32752);   // the class of two to a page (maker.h: buffer_classes)
            garbage[0] = byte{1};
            ++pieces;
            ++progress;
        }

        // On failure (the child's end at the ceiling): who ended, what each
        // thread had made since the last cycle it saw end, the collector's
        // counts, and the live objects by type after a full cycle
        [[noreturn]] void report_and_abort() {
            const auto s = collector::get_statistics();
            const pthread_t self = pthread_self();
            const char* who = pthread_equal(self, main_thread.load()) ? "main" : pthread_equal(self, loader_thread.load()) ? "the loader" : "another thread";
            char line[512];
            int n = std::snprintf(line, sizeof line,
                                  "ceiling: ended on %s (sweeping %d); round %d, loader rounds %d; pieces since the last cycle each saw: main %ld, loader %ld; "
                                  "holds %ld, at the ceiling %ld; cycles %zu (full %zu), live objects %zu, live %zu, committed %zu\n",
                                  who, int(sgcl::detail::sweeping), rounds.load(), loader_rounds.load(), main_pieces.load() - main_mark.load(),
                                  loader_pieces.load() - loader_mark.load(), holds.load(), reached.load(), s.cycles, s.full_cycles, s.live_objects,
                                  s.live_bytes, s.committed_bytes);
            (void)!::write(2, line, size_t(n));
            stop = true;   // no hold in the cycle below
            if (sgcl::detail::sweeping) {
                std::abort();   // a sweep's thread waits for no cycle (collector.h: collect_for_allocation)
            }
            const auto rows = collector::get_type_statistics();
            size_t pages = 0;
            for (const auto& r : rows) {
                pages += r.pages;
            }
            n = std::snprintf(line, sizeof line, "ceiling: after a full cycle %zu types, %zu pages of objects, live %zu\n", rows.size(), pages,
                              collector::get_statistics().live_bytes);
            (void)!::write(2, line, size_t(n));
            for (size_t i = 0; i < rows.size() && i < 8; ++i) {
                n = std::snprintf(line, sizeof line, "ceiling:   %s%s: %zu objects, %zu B, %zu pages\n", rows[i].buffers ? "buffers of " : "",
                                  rows[i].type->name(), rows[i].live_objects, rows[i].live_bytes, rows[i].pages);
                (void)!::write(2, line, size_t(n));
            }
            std::abort();
        }
    }
}

// Modules and sessions dropped on one thread while another loads the same
// path, under a memory ceiling of 16 MiB above what the process holds, so
// that allocations wait for collections whose sweeps run the dropped
// states' destructors, which take the registry's lock (DESIGN 685): a load
// that allocated under that lock would wait for such a sweep while the sweep
// waits for the lock. A behaviour check beside the deterministic count of
// NothingAllocatesUnderTheRegistrysLock; in its own process (the ceiling and
// a hang stay there), with an alarm of 120 s as the net: a hang ends the
// child with SIGALRM.
// At the ceiling an allocation gets one full collection and one more try
// (page_allocator.h); what another thread allocates meanwhile is not kept
// from it. So the two threads meet each round: the loader makes 16 loads,
// each with a piece of garbage of 32 752 bytes (two to a page), beside
// main's load, two sessions, a close every third round and 32 pieces (a
// mebibyte), and neither begins a round before the other has ended its
// own. What one thread allocates while the other waits for a collection is
// then at most a round of its own, 16 pages and a cache of 8, against the
// 256 of the ceiling: the room is bounded by construction, whatever the
// scheduling. A
// SweepHold a round keeps the collector behind them, so that the ceiling
// is met in every run (the holds that saw it are counted and at least one
// asserted). The 600 rounds are counted work, divided by the sanitizer's
// work factor (DESIGN 944, 1117): in the thread sanitizer's build (-O1,
// DESIGN 1128) its 60 took 20 to 38 s at loads of 50 to 130, against the
// child's alarm of 120 s, and met the ceiling 5 to 8 times in 6 runs; 600
// would take ten times that. In Release 57 to 69 holds of a run met it (20
// runs), 34 to 40 ended with both threads blocked.
// DESIGN 1117: the form before let both threads run free, and in the stage
// close's run under the undefined behaviour sanitizer at a load of 21 one
// ended at its retry with every page in use: with the hold, the form before
// ended so in 6 runs of 125 (each on the loader, main having made 444 to 466
// pieces, about 14 MiB, since the last cycle it saw; 1.3 KB of live objects
// after a full cycle), this one in none of 32 (Release, at loads of 48 to 113).
// On failure the child prints what report_and_abort above says
TEST(Pkcs11, DroppedModulesAndALoopOfLoadsAtTheMemoryCeiling) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(
        {
            using namespace ceiling;
            ::alarm(120);
            collector::force_collect(true);
            limit = collector::get_committed_memory() + (size_t(16) << 20);
            collector::set_memory_limit(limit.load());
            main_thread = pthread_self();
            main_tid = own_tid();
            std::set_terminate(&report_and_abort);
            std::atomic<int> failed{0};
            std::atomic<int> turn{0};   // the round the loader may run
            std::thread loader([&] {
                loader_tid = own_tid();
                loader_thread = pthread_self();
                for (int r = 1;; ++r) {
                    for (int t = turn.load(); t < r; t = turn.load()) {
                        turn.wait(t);
                    }
                    if (stop.load()) {
                        return;
                    }
                    note_cycle(loader_cycles, loader_mark, loader_pieces);
                    for (int k = 0; k < 16; ++k) {
                        off_frame([&] {
                            auto m = p11::module::load(string(token_path()));
                            failed += !m;
                            ++progress;
                            piece(loader_pieces);
                        });
                    }
                    loader_rounds = r;
                    loader_rounds.notify_one();
                }
            });
            const int round_count = 600 / int(sanitizer::work_factor);   // 60 under the thread sanitizer
            for (int i = 0; i < round_count; ++i) {
                rounds = i;
                turn = i + 1;
                turn.notify_one();
                note_cycle(main_cycles, main_mark, main_pieces);
                off_frame([&] {
                    auto m = p11::module::load(string(token_path()));
                    if (!m) {
                        ++failed;
                        return;
                    }
                    auto a = m->open(0);
                    auto b = m->open(0);
                    failed += !a || !b;
                    progress += 3;
                    if (i % 3 == 0) {
                        (void)m->close();   // a close beside the other thread's loads
                    }
                    {
                        tracked_ptr<SweepHold> hold = make_tracked<SweepHold>();   // garbage at once
                        failed += hold->unused;
                    }
                    for (int k = 0; k < 32; ++k) {
                        piece(main_pieces);
                    }
                });
                for (int d = loader_rounds.load(); d < i + 1; d = loader_rounds.load()) {
                    loader_rounds.wait(d);
                }
            }
            stop = true;
            turn = 1 << 30;
            turn.notify_one();
            loader.join();
            collector::force_collect(true);
            std::fprintf(stderr, "ceiling: %ld holds, %ld at the ceiling\n", holds.load(), reached.load());
            std::exit(failed.load() == 0 && reached.load() > 0 ? 0 : 1);
        },
        ::testing::ExitedWithCode(0), "");
}

// RULES 3.13 (DESIGN 1082 I): from_uri closes every session it opened but
// the one the key it gives holds: a login refused (a wrong PIN), a URI that
// names no key here, one that names two, each leaves no session open on the
// token, with no collection (the collector held paused); the key taken holds
// one. On the old code each refusal left its session (and with the PIN's
// login, the token logged in) until the session's state was swept: 1, 2, 3
// sessions after the three refusals
TEST(Pkcs11, AUriWhoseKeyIsNotTakenLeavesNoSessionOpen) {
    auto m = p11::module::load(string(token_path()));
    ASSERT_TRUE(m) << message(m);
    {
        auto s = fresh();
        ASSERT_TRUE(s.generate(x509::key_kind::p256, {.label = "uri key"}));
        ASSERT_TRUE(s.generate(x509::key_kind::p256, {.label = "twice"}));
        ASSERT_TRUE(s.generate(x509::key_kind::p256, {.label = "twice"}));
        ASSERT_TRUE(s.close());
    }
    const auto sessions = reinterpret_cast<unsigned long (*)()>(token_symbol("sgcl_test_token_sessions"));
    ASSERT_NE(sessions, nullptr);
    const auto pin = crypto::secret_text("1234");
    const auto wrong = crypto::secret_text("4321");
    auto [paused, live] = collector::get_live_objects();   // no sweep until the test ends
    live.clear();
    ASSERT_EQ(sessions(), 0u);
    off_frame([&] {
        EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:object=uri%20key", wrong.as_span())), crypto::errc::authentication);
    });
    EXPECT_EQ(sessions(), 0u) << "a login refused";
    off_frame([&] {
        EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:object=absent", pin.as_span())), crypto::errc::not_found);
    });
    EXPECT_EQ(sessions(), 0u) << "no key the URI names";
    off_frame([&] {
        EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:object=twice", pin.as_span())), crypto::errc::invalid_key);
    });
    EXPECT_EQ(sessions(), 0u) << "two keys the URI names";
    off_frame([&] {
        auto k = p11::private_key::from_uri(*m, "pkcs11:object=uri%20key", pin.as_span());
        ASSERT_TRUE(k) << message(k);
        EXPECT_EQ(sessions(), 1u) << "the key's own";
    });
}

// RFC 7512 URIs: the module, the token, the object, the id. The form the
// program names its module in, and the one that loads the URI's
// module-path only when asked (DESIGN 1000: a URI from outside would choose
// the library the process runs)
TEST(Pkcs11, Uri) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "uri key", .id = vector<byte>{byte{0xab}, byte{0x01}}});
    ASSERT_TRUE(k);
    const auto pin = crypto::secret_text("1234");
    const std::string module = "?module-path=" + std::string(token_path());
    const p11::uri_options allow{.allow_module_path = true};
    auto by_label = p11::private_key::from_uri(string("pkcs11:token=signing;object=uri%20key;type=private" + module), pin.as_span(), allow);
    ASSERT_TRUE(by_label) << message(by_label);
    EXPECT_EQ(by_label->label(), "uri key");
    auto by_id = p11::private_key::from_uri(string("pkcs11:id=%ab%01" + module), pin.as_span(), allow);
    ASSERT_TRUE(by_id) << message(by_id);
    EXPECT_TRUE(by_id->public_key().p256() == k->public_key().p256());
    EXPECT_EQ(code(p11::private_key::from_uri(string("pkcs11:object=none" + module), pin.as_span(), allow)), crypto::errc::not_found);
    EXPECT_EQ(code(p11::private_key::from_uri(string("pkcs11:object=uri%20key"), pin.as_span(), allow)), crypto::errc::malformed) << "no module-path";
    EXPECT_EQ(code(p11::private_key::from_uri(string("pkcs11:object=%zz" + module), pin.as_span(), allow)), crypto::errc::malformed);
    EXPECT_EQ(code(p11::private_key::from_uri(string("http://example.test" + module), pin.as_span(), allow)), crypto::errc::malformed);
    EXPECT_EQ(code(p11::private_key::from_uri(string("pkcs11:type=cert" + module), pin.as_span(), allow)), crypto::errc::unsupported);
    // by default a module-path is refused before anything is loaded, the
    // error naming the option; without one the URI is malformed as before
    auto refused = p11::private_key::from_uri(string("pkcs11:object=uri%20key" + module), pin.as_span());
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
    EXPECT_NE(message(refused).find("allow_module_path"), std::string::npos) << message(refused);
    EXPECT_EQ(code(p11::private_key::from_uri(string("pkcs11:object=uri%20key"), pin.as_span())), crypto::errc::malformed);
    EXPECT_EQ(code(p11::private_key::from_uri(string(""), pin.as_span())), crypto::errc::malformed);
    // the program's module: the token, object, id and type of the URI
    auto m = p11::module::load(string(token_path()));
    ASSERT_TRUE(m) << message(m);
    auto mine = p11::private_key::from_uri(*m, "pkcs11:token=signing;object=uri%20key;type=private", pin.as_span());
    ASSERT_TRUE(mine) << message(mine);
    EXPECT_TRUE(mine->public_key().p256() == k->public_key().p256());
    auto mine_by_id = p11::private_key::from_uri(*m, "pkcs11:id=%ab%01", pin.as_span());
    ASSERT_TRUE(mine_by_id) << message(mine_by_id);
    EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:token=absent;object=uri%20key", pin.as_span())), crypto::errc::not_found);
    EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:object=absent", pin.as_span())), crypto::errc::not_found);
    EXPECT_EQ(code(p11::private_key::from_uri(*m, "", pin.as_span())), crypto::errc::malformed);
    EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:type=cert", pin.as_span())), crypto::errc::unsupported);
    // a module-path beside the module: refused, never passed over
    auto both = p11::private_key::from_uri(*m, string("pkcs11:object=uri%20key" + module), pin.as_span());
    ASSERT_FALSE(both);
    EXPECT_EQ(both.error().code(), crypto::errc::malformed);
    EXPECT_NE(message(both).find("module-path"), std::string::npos);
    // the login is the token's, shared by its sessions: a wrong PIN once logged out
    ASSERT_TRUE(s.logout());
    EXPECT_EQ(code(p11::private_key::from_uri(string("pkcs11:object=uri%20key" + module), crypto::secret_text("0000").as_span(), allow)),
              crypto::errc::authentication);
    EXPECT_EQ(code(p11::private_key::from_uri(*m, "pkcs11:object=uri%20key", crypto::secret_text("0000").as_span())), crypto::errc::authentication);
    // a module closed (a module has no empty handle: its state is made by load)
    ASSERT_TRUE(m->close());
    auto closed = p11::private_key::from_uri(*m, "pkcs11:object=uri%20key", pin.as_span());
    ASSERT_FALSE(closed);
    EXPECT_EQ(closed.error().code(), crypto::errc::unavailable) << message(closed);
}

// A URI with a module-path is refused by default: the library it names is
// not loaded (module review D8); on the code before, it was loaded and the
// key found
TEST(Pkcs11, AUrisModulePathIsRefusedByDefault) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "path key"});
    ASSERT_TRUE(k);
    auto r = p11::private_key::from_uri(string("pkcs11:object=path%20key?module-path=" + std::string(token_path())), crypto::secret_text("1234").as_span());
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::unsupported);
}

// With uri_options::allow_module_path the library loaded is the path the
// URI names and nothing else (DESIGN 1000, review R-3): a bare name (which
// the dynamic loader would search for, the working directory too), a
// relative path (joined to the working directory) and a path a %00 cuts are
// errc::malformed; the absolute path itself loads. On the code before, the
// bare name went to the loader's search (errc::unavailable here, no such
// library around) and the cut path loaded the token
TEST(Pkcs11, AUrisModulePathIsThePathItself) {
    auto s = fresh();
    auto k = s.generate(x509::key_kind::p256, {.label = "path key"});
    ASSERT_TRUE(k);
    const std::string path = token_path();
    ASSERT_EQ(path.front(), '/');
    const std::string name = path.substr(path.rfind('/') + 1);
    const p11::uri_options allow{.allow_module_path = true};
    auto pin = crypto::secret_text("1234");
    for (const std::string& module_path : {name, "./" + name, "lib/" + name, path + "%00junk", path + "%00"}) {
        auto r = p11::private_key::from_uri(string("pkcs11:object=path%20key?module-path=" + module_path), pin.as_span(), allow);
        ASSERT_FALSE(r) << module_path;
        EXPECT_EQ(r.error().code(), crypto::errc::malformed) << module_path << ": " << message(r);
    }
    auto ok = p11::private_key::from_uri(string("pkcs11:object=path%20key?module-path=" + path), pin.as_span(), allow);
    ASSERT_TRUE(ok) << message(ok);
}

// macOS's own provider: the ABI against a module this tree did not write.
// It is built for arm64e alone: a program of arm64 (this one) cannot call
// it, its function list's pointers being signed (pointer authentication);
// the load refuses it or the test is skipped, the reason stated
TEST(Pkcs11, SystemModule) {
    const char* path = "/usr/lib/ssh-keychain.dylib";
#if defined(__arm64e__)
    auto m = p11::module::load(path);
    ASSERT_TRUE(m) << message(m);
    EXPECT_EQ(m->version().first, 2) << "Cryptoki 2.x";
    auto slots = m->slots(false);
    ASSERT_TRUE(slots) << message(slots);
    EXPECT_TRUE(m->close());
#else
    (void)path;
    GTEST_SKIP() << "macOS's ssh-keychain.dylib is arm64e only and this program is arm64: the ABI is held to an "
                    "independent module by SoftHSM (brew install softhsm), not on this machine";
#endif
}

// The attribute values a module hands back, decoded
TEST(Pkcs11, AttributeDecoding) {
    namespace d = p11::detail;
    namespace ck = crypto::detail::ck;
    EXPECT_EQ(d::kind_of(ck::K_RSA, {}), x509::key_kind::rsa);
    EXPECT_EQ(d::kind_of(ck::K_EC, {0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07}), x509::key_kind::p256);
    EXPECT_EQ(d::kind_of(ck::K_EC, {0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x22}), x509::key_kind::p384);
    EXPECT_EQ(d::kind_of(ck::K_EC, {0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x23}), x509::key_kind::p521);
    EXPECT_EQ(d::kind_of(ck::K_EC, {0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x0a}), x509::key_kind::none) << "secp256k1";
    EXPECT_EQ(d::kind_of(ck::K_EC_EDWARDS, {0x06, 0x03, 0x2b, 0x65, 0x70}), x509::key_kind::ed25519);
    EXPECT_EQ(d::kind_of(ck::K_EC_EDWARDS, {0x13, 0x0c, 'e', 'd', 'w', 'a', 'r', 'd', 's', '2', '5', '5', '1', '9'}), x509::key_kind::ed25519);
    EXPECT_EQ(d::kind_of(ck::K_EC_EDWARDS, {0x06, 0x03, 0x2b, 0x65, 0x71}), x509::key_kind::none) << "Ed448";
    EXPECT_EQ(d::kind_of(0x1F, {}), x509::key_kind::none);
    // CKA_EC_POINT in an OCTET STRING, bare, and neither
    std::vector<uint8_t> point(65, 0x11);
    point[0] = 0x04;
    std::vector<uint8_t> wrapped{0x04, 0x41};
    wrapped.insert(wrapped.end(), point.begin(), point.end());
    EXPECT_EQ(d::ec_point_of(wrapped, 65), point);
    EXPECT_EQ(d::ec_point_of(point, 65), point);
    EXPECT_FALSE(d::ec_point_of(std::vector<uint8_t>(64, 0x04), 65));
    EXPECT_FALSE(d::ec_point_of({}, 65));
    // r || s to DER, leading zeros and high bits
    std::vector<uint8_t> rs(64, 0);
    rs[31] = 0x01;
    rs[32] = 0x80;
    auto der = d::ecdsa_der_of_raw(rs.data(), rs.size());
    const std::vector<uint8_t> want{0x30, 0x26, 0x02, 0x01, 0x01, 0x02, 0x21, 0x00, 0x80};
    ASSERT_GE(der.size(), want.size());
    EXPECT_EQ(std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(der.data()), reinterpret_cast<const uint8_t*>(der.data()) + want.size()), want);
    EXPECT_EQ(der.size(), 40u);
    // the DigestInfo of SHA-256 (RFC 8017 §9.2)
    auto info = d::digest_info(crypto::hash_id::sha256, crypto::sha256::of(bytes("abc")));
    EXPECT_EQ(info.size(), 19u + 32u);
    EXPECT_EQ(info[0], 0x30);
    EXPECT_EQ(info[1], 0x31);
    // URIs
    d::Uri u;
    EXPECT_EQ(d::parse_uri("pkcs11:token=a%20b;object=c;id=%01%02?module-path=/x/y.so&pin-value=1", u), nullptr);
    EXPECT_EQ(u.token, "a b");
    EXPECT_EQ(u.object, "c");
    EXPECT_EQ(u.id, (std::vector<uint8_t>{1, 2}));
    EXPECT_EQ(u.module_path, "/x/y.so");
    d::Uri v;
    EXPECT_NE(d::parse_uri("pkcs11:token", v), nullptr);
    EXPECT_NE(d::parse_uri("pkcs11:id=%1", v), nullptr);
    EXPECT_NE(d::parse_uri("pkcs12:token=a", v), nullptr);
}
