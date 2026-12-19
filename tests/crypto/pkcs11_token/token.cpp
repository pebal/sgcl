//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The test token of tests/crypto/pkcs11.cpp: a PKCS #11 module (a shared
// library exporting C_GetFunctionList) whose cryptography is OpenSSL's, an
// implementation independent of the module's under test. Two slots: slot 0
// with the token "signing" (user PIN 1234, three tries, then locked), slot 1
// a reader without a token. RSA, P-256/384/521 and Ed25519 key pairs made by
// C_GenerateKeyPair; CKM_RSA_PKCS (over a DigestInfo), CKM_RSA_PKCS_PSS,
// CKM_ECDSA, CKM_EDDSA, CKM_RSA_PKCS_OAEP, CKM_ECDH1_DERIVE; certificates
// stored by C_CreateObject. sgcl_test_token_control injects faults: the
// token removed, a device error, a mechanism missing, the public objects of
// a key pair not made. State is per process, reset by the control.
#include <src/crypto/detail/pkcs11_abi.h>

#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/crypto.h>
#include <openssl/ec.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/rsa.h>

#include <cstring>
#include <map>
#include <memory>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace ck = sgcl::crypto::detail::ck;

namespace {
    using bytes = std::vector<uint8_t>;

    struct Object {
        std::map<ck::ATTRIBUTE_TYPE, bytes> attrs;
        EVP_PKEY* pkey = nullptr;           // a key's (private or public), owned
        bool is_private = false;            // CKA_PRIVATE: seen only when logged in
        bool sensitive = false;             // CKA_VALUE and the private parts not revealed
        ck::SESSION_HANDLE session = 0;     // a session object's session; 0: a token object

        // The values zeroed when the object goes, as a token keeps a
        // derived secret: the secret surface's watch (secret_surface.cpp)
        // looks at the blocks of the whole process, this module's included
        ~Object() {
            for (auto& a : attrs) {
                OPENSSL_cleanse(a.second.data(), a.second.size());
            }
            EVP_PKEY_free(pkey);
        }
    };

    struct Operation {
        bool active = false;
        ck::MECHANISM_TYPE mech = 0;
        ck::OBJECT_HANDLE key = 0;
        bytes params;
    };

    struct Session {
        ck::SLOT_ID slot = 0;
        bool rw = false;
        std::vector<ck::OBJECT_HANDLE> found;
        size_t found_at = 0;
        bool finding = false;
        Operation sign, decrypt;
    };

    struct Token {
        std::mutex m;
        bool initialized = false;
        bool present = true;
        bool logged_in = false;
        bool pin_pad = false;
        int tries = 3;
        bool device_error_next = false;
        bool no_public_objects = false;
        std::set<ck::MECHANISM_TYPE> disabled;
        std::map<ck::OBJECT_HANDLE, std::unique_ptr<Object>> objects;
        std::map<ck::SESSION_HANDLE, Session> sessions;
        ck::OBJECT_HANDLE next_object = 100;
        ck::SESSION_HANDLE next_session = 1;
        unsigned long initializations = 0, finalizations = 0;
        // the gate (control 8, 9): the next C_Sign waits inside the token
        // until the test opens it or C_Finalize comes (which a correct
        // caller never lets happen beside a call); what it saw counted
        std::condition_variable cv;
        bool gate_armed = false, gate_open = false;
        int in_gate = 0;
        unsigned long finalize_beside_call = 0;   // C_Finalize while a call was inside
        unsigned long after_finalize = 0;         // a session call that came after C_Finalize
        unsigned long generate_calls = 0;         // C_GenerateKeyPair calls, whatever they answered
    };

    Token& token() {
        static Token t;
        return t;
    }

    bytes ulong_bytes(ck::ULONG v) {
        bytes b(sizeof v);
        std::memcpy(b.data(), &v, sizeof v);
        return b;
    }

    bytes bool_bytes(bool v) {
        return bytes{uint8_t(v ? 1 : 0)};
    }

    bytes der_octets(const bytes& v) {
        bytes out{0x04};
        if (v.size() < 0x80) {
            out.push_back(uint8_t(v.size()));
        } else {
            out.push_back(0x81);
            out.push_back(uint8_t(v.size()));
        }
        out.insert(out.end(), v.begin(), v.end());
        return out;
    }

    const bytes P256{0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
    const bytes P384{0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x22};
    const bytes P521{0x06, 0x05, 0x2b, 0x81, 0x04, 0x00, 0x23};
    const bytes Ed25519{0x06, 0x03, 0x2b, 0x65, 0x70};

    const char* curve_name(const bytes& params) {
        return params == P256 ? "P-256" : params == P384 ? "P-384" : params == P521 ? "P-521" : nullptr;
    }

    size_t field_of(const bytes& params) {
        return params == P256 ? 32 : params == P384 ? 48 : params == P521 ? 66 : 0;
    }

    const EVP_MD* md_of(ck::MECHANISM_TYPE m) {
        switch (m) {
            case ck::M_SHA_1: return EVP_sha1();
            case ck::M_SHA224: return EVP_sha224();
            case ck::M_SHA256: return EVP_sha256();
            case ck::M_SHA384: return EVP_sha384();
            case ck::M_SHA512: return EVP_sha512();
            default: return nullptr;
        }
    }

    const EVP_MD* mgf_md(ck::ULONG g) {
        switch (g) {
            case ck::G_MGF1_SHA1: return EVP_sha1();
            case ck::G_MGF1_SHA224: return EVP_sha224();
            case ck::G_MGF1_SHA256: return EVP_sha256();
            case ck::G_MGF1_SHA384: return EVP_sha384();
            case ck::G_MGF1_SHA512: return EVP_sha512();
            default: return nullptr;
        }
    }

    bytes attr_of(const ck::ATTRIBUTE* t, ck::ULONG n, ck::ATTRIBUTE_TYPE type, bool* has = nullptr) {
        for (ck::ULONG i = 0; i < n; ++i) {
            if (t[i].type == type) {
                if (has) {
                    *has = true;
                }
                const auto* p = static_cast<const uint8_t*>(t[i].pValue);
                return bytes(p, p + t[i].ulValueLen);
            }
        }
        if (has) {
            *has = false;
        }
        return {};
    }

    bool visible(const Token& tk, const Object& o) {
        return !o.is_private || tk.logged_in;
    }

    // The checks every session call starts with
    ck::RV session_of(Token& tk, ck::SESSION_HANDLE h, Session*& s) {
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        if (tk.device_error_next) {
            tk.device_error_next = false;
            return ck::DEVICE_ERROR;
        }
        auto it = tk.sessions.find(h);
        if (it == tk.sessions.end()) {
            return ck::SESSION_HANDLE_INVALID;
        }
        if (!tk.present) {
            return ck::DEVICE_REMOVED;
        }
        s = &it->second;
        return ck::OK;
    }

    ck::OBJECT_HANDLE add(Token& tk, std::unique_ptr<Object> o) {
        const ck::OBJECT_HANDLE h = tk.next_object++;
        tk.objects[h] = std::move(o);
        return h;
    }

    // The public attributes of a key of OpenSSL's
    void put_public(Object& o, EVP_PKEY* k, ck::KEY_TYPE type, const bytes& params) {
        if (type == ck::K_RSA) {
            BIGNUM* n = nullptr;
            BIGNUM* e = nullptr;
            EVP_PKEY_get_bn_param(k, OSSL_PKEY_PARAM_RSA_N, &n);
            EVP_PKEY_get_bn_param(k, OSSL_PKEY_PARAM_RSA_E, &e);
            bytes nb(size_t(BN_num_bytes(n))), eb(size_t(BN_num_bytes(e)));
            BN_bn2bin(n, nb.data());
            BN_bn2bin(e, eb.data());
            BN_free(n);
            BN_free(e);
            o.attrs[ck::A_MODULUS] = nb;
            o.attrs[ck::A_PUBLIC_EXPONENT] = eb;
            o.attrs[ck::A_MODULUS_BITS] = ulong_bytes(ck::ULONG(nb.size() * 8));
        } else {
            o.attrs[ck::A_EC_PARAMS] = params;
        }
    }

    bytes public_point(EVP_PKEY* k, ck::KEY_TYPE type) {
        if (type == ck::K_EC_EDWARDS) {
            size_t n = 32;
            bytes p(32);
            EVP_PKEY_get_raw_public_key(k, p.data(), &n);
            return p;
        }
        bytes p(200);
        size_t n = 0;
        EVP_PKEY_get_octet_string_param(k, OSSL_PKEY_PARAM_ENCODED_PUBLIC_KEY, p.data(), p.size(), &n);
        p.resize(n);
        return p;
    }

    // C_Sign's one shot: the length asked with a null buffer, the operation kept
    ck::RV do_sign(Token& tk, Session& s, const uint8_t* data, size_t n, uint8_t* out, ck::ULONG* out_len) {
        auto it = tk.objects.find(s.sign.key);
        if (it == tk.objects.end() || !it->second->pkey) {
            s.sign.active = false;
            return ck::KEY_HANDLE_INVALID;
        }
        EVP_PKEY* k = it->second->pkey;
        bytes sig;
        if (s.sign.mech == ck::M_EDDSA) {
            EVP_MD_CTX* m = EVP_MD_CTX_new();
            size_t len = 64;
            sig.resize(64);
            const bool ok = EVP_DigestSignInit(m, nullptr, nullptr, nullptr, k) == 1 && EVP_DigestSign(m, sig.data(), &len, data, n) == 1;
            EVP_MD_CTX_free(m);
            if (!ok) {
                s.sign.active = false;
                return ck::FUNCTION_FAILED;
            }
        } else {
            EVP_PKEY_CTX* c = EVP_PKEY_CTX_new(k, nullptr);
            bool ok = EVP_PKEY_sign_init(c) == 1;
            if (s.sign.mech == ck::M_RSA_PKCS) {
                ok = ok && EVP_PKEY_CTX_set_rsa_padding(c, RSA_PKCS1_PADDING) == 1;
            } else if (s.sign.mech == ck::M_RSA_PKCS_PSS) {
                ck::RSA_PKCS_PSS_PARAMS p;
                std::memcpy(&p, s.sign.params.data(), sizeof p);
                ok = ok && EVP_PKEY_CTX_set_rsa_padding(c, RSA_PKCS1_PSS_PADDING) == 1 && EVP_PKEY_CTX_set_signature_md(c, md_of(p.hashAlg)) == 1 &&
                     EVP_PKEY_CTX_set_rsa_mgf1_md(c, mgf_md(p.mgf)) == 1 && EVP_PKEY_CTX_set_rsa_pss_saltlen(c, int(p.sLen)) == 1;
            }
            size_t len = 0;
            ok = ok && EVP_PKEY_sign(c, nullptr, &len, data, n) == 1;
            sig.resize(len);
            ok = ok && EVP_PKEY_sign(c, sig.data(), &len, data, n) == 1;
            EVP_PKEY_CTX_free(c);
            if (!ok) {
                s.sign.active = false;
                return ck::FUNCTION_FAILED;
            }
            sig.resize(len);
            if (s.sign.mech == ck::M_ECDSA) {
                // DER to r || s of the field's size, as PKCS #11 gives it
                const size_t f = field_of(it->second->attrs[ck::A_EC_PARAMS]);
                const unsigned char* p = sig.data();
                ECDSA_SIG* es = d2i_ECDSA_SIG(nullptr, &p, long(sig.size()));
                bytes rs(2 * f);
                BN_bn2binpad(ECDSA_SIG_get0_r(es), rs.data(), int(f));
                BN_bn2binpad(ECDSA_SIG_get0_s(es), rs.data() + f, int(f));
                ECDSA_SIG_free(es);
                sig = rs;
            }
        }
        if (!out) {
            *out_len = ck::ULONG(sig.size());
            return ck::OK;
        }
        if (*out_len < sig.size()) {
            *out_len = ck::ULONG(sig.size());
            return ck::BUFFER_TOO_SMALL;
        }
        std::memcpy(out, sig.data(), sig.size());
        *out_len = ck::ULONG(sig.size());
        s.sign.active = false;
        return ck::OK;
    }

    // --- the functions --------------------------------------------------------

    ck::RV C_Initialize(void*) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (tk.initialized) {
            return ck::CRYPTOKI_ALREADY_INITIALIZED;
        }
        tk.initialized = true;
        ++tk.initializations;
        return ck::OK;
    }

    ck::RV C_Finalize(void*) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        tk.initialized = false;
        tk.sessions.clear();
        tk.logged_in = false;
        ++tk.finalizations;
        if (tk.in_gate > 0) {
            ++tk.finalize_beside_call;
            tk.cv.notify_all();
        }
        return ck::OK;
    }

    void pad(ck::UTF8CHAR* dst, size_t n, const char* s) {
        std::memset(dst, ' ', n);
        std::memcpy(dst, s, std::min(n, std::strlen(s)));
    }

    ck::RV C_GetInfo(ck::INFO* i) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        i->cryptokiVersion = {2, 40};
        pad(i->manufacturerID, 32, "sgcl tests");
        i->flags = 0;
        pad(i->libraryDescription, 32, "sgcl test token");
        i->libraryVersion = {1, 0};
        return ck::OK;
    }

    ck::RV get_function_list(ck::FUNCTION_LIST** out);

    ck::RV C_GetSlotList(ck::BBOOL present, ck::SLOT_ID* list, ck::ULONG* n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        std::vector<ck::SLOT_ID> ids;
        if (!present || tk.present) {
            ids.push_back(0);
        }
        if (!present) {
            ids.push_back(1);
        }
        if (!list) {
            *n = ck::ULONG(ids.size());
            return ck::OK;
        }
        if (*n < ids.size()) {
            *n = ck::ULONG(ids.size());
            return ck::BUFFER_TOO_SMALL;
        }
        for (size_t i = 0; i < ids.size(); ++i) {
            list[i] = ids[i];
        }
        *n = ck::ULONG(ids.size());
        return ck::OK;
    }

    ck::RV C_GetSlotInfo(ck::SLOT_ID id, ck::SLOT_INFO* si) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        if (id > 1) {
            return ck::SLOT_ID_INVALID;
        }
        pad(si->slotDescription, 64, id == 0 ? "test reader 1" : "test reader 2");
        pad(si->manufacturerID, 32, "sgcl tests");
        si->flags = (id == 0 && tk.present ? ck::F_TOKEN_PRESENT : 0) | (id == 1 ? ck::F_REMOVABLE_DEVICE : 0);
        si->hardwareVersion = {1, 0};
        si->firmwareVersion = {1, 0};
        return ck::OK;
    }

    ck::RV C_GetTokenInfo(ck::SLOT_ID id, ck::TOKEN_INFO* ti) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        if (id > 1) {
            return ck::SLOT_ID_INVALID;
        }
        if (id == 1 || !tk.present) {
            return ck::TOKEN_NOT_PRESENT;
        }
        std::memset(ti, 0, sizeof *ti);
        pad(ti->label, 32, "signing");
        pad(ti->manufacturerID, 32, "sgcl tests");
        pad(ti->model, 16, "test token");
        pad(ti->serialNumber, 16, "0001");
        ti->flags = ck::F_RNG | ck::F_LOGIN_REQUIRED | ck::F_USER_PIN_INITIALIZED | ck::F_TOKEN_INITIALIZED | (tk.pin_pad ? ck::F_PROTECTED_AUTHENTICATION_PATH : 0);
        ti->ulMaxPinLen = 32;
        ti->ulMinPinLen = 4;
        return ck::OK;
    }

    ck::RV C_OpenSession(ck::SLOT_ID id, ck::FLAGS flags, void*, ck::NOTIFY, ck::SESSION_HANDLE* h) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        if (id > 1) {
            return ck::SLOT_ID_INVALID;
        }
        if (id == 1 || !tk.present) {
            return ck::TOKEN_NOT_PRESENT;
        }
        if (!(flags & ck::F_SERIAL_SESSION)) {
            return ck::ARGUMENTS_BAD;
        }
        *h = tk.next_session++;
        tk.sessions[*h] = Session{id, (flags & ck::F_RW_SESSION) != 0, {}, 0, false, {}, {}};
        return ck::OK;
    }

    void drop_session_objects(Token& tk, ck::SESSION_HANDLE h) {
        for (auto it = tk.objects.begin(); it != tk.objects.end();) {
            it = it->second->session == h ? tk.objects.erase(it) : std::next(it);
        }
    }

    ck::RV C_CloseSession(ck::SESSION_HANDLE h) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        if (!tk.initialized) {
            return ck::CRYPTOKI_NOT_INITIALIZED;
        }
        if (tk.sessions.erase(h) == 0) {
            return ck::SESSION_HANDLE_INVALID;
        }
        drop_session_objects(tk, h);
        if (tk.sessions.empty()) {
            tk.logged_in = false;
        }
        return ck::OK;
    }

    ck::RV C_CloseAllSessions(ck::SLOT_ID) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        tk.sessions.clear();
        tk.logged_in = false;
        return ck::OK;
    }

    ck::RV C_Login(ck::SESSION_HANDLE h, ck::USER_TYPE u, ck::UTF8CHAR* pin, ck::ULONG n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (u != ck::U_USER) {
            return ck::USER_TYPE_INVALID;
        }
        if (tk.logged_in) {
            return ck::USER_ALREADY_LOGGED_IN;
        }
        if (tk.tries <= 0) {
            return ck::PIN_LOCKED;
        }
        if (!pin) {
            if (!tk.pin_pad) {
                return ck::ARGUMENTS_BAD;
            }
            tk.logged_in = true;
            return ck::OK;
        }
        if (n != 4 || std::memcmp(pin, "1234", 4) != 0) {
            return --tk.tries <= 0 ? ck::PIN_LOCKED : ck::PIN_INCORRECT;
        }
        tk.tries = 3;
        tk.logged_in = true;
        return ck::OK;
    }

    ck::RV C_Logout(ck::SESSION_HANDLE h) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (!tk.logged_in) {
            return ck::USER_NOT_LOGGED_IN;
        }
        tk.logged_in = false;
        return ck::OK;
    }

    ck::RV C_CreateObject(ck::SESSION_HANDLE h, ck::ATTRIBUTE* t, ck::ULONG n, ck::OBJECT_HANDLE* out) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        bool has = false;
        bytes cls = attr_of(t, n, ck::A_CLASS, &has);
        if (!has || cls != ulong_bytes(ck::O_CERTIFICATE)) {
            return ck::TEMPLATE_INCONSISTENT;   // this token stores certificates only
        }
        const bool on_token = attr_of(t, n, ck::A_TOKEN) == bool_bytes(true);
        if (on_token && !s->rw) {
            return ck::SESSION_READ_ONLY;
        }
        auto o = std::make_unique<Object>();
        for (ck::ULONG i = 0; i < n; ++i) {
            const auto* p = static_cast<const uint8_t*>(t[i].pValue);
            o->attrs[t[i].type] = bytes(p, p + t[i].ulValueLen);
        }
        o->session = on_token ? 0 : h;
        *out = add(tk, std::move(o));
        return ck::OK;
    }

    ck::RV C_DestroyObject(ck::SESSION_HANDLE h, ck::OBJECT_HANDLE o) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        auto it = tk.objects.find(o);
        if (it == tk.objects.end() || !visible(tk, *it->second)) {
            return ck::OBJECT_HANDLE_INVALID;
        }
        tk.objects.erase(it);
        return ck::OK;
    }

    ck::RV C_GetAttributeValue(ck::SESSION_HANDLE h, ck::OBJECT_HANDLE o, ck::ATTRIBUTE* t, ck::ULONG n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        auto it = tk.objects.find(o);
        if (it == tk.objects.end() || !visible(tk, *it->second)) {
            return ck::OBJECT_HANDLE_INVALID;
        }
        ck::RV rv = ck::OK;
        for (ck::ULONG i = 0; i < n; ++i) {
            auto a = it->second->attrs.find(t[i].type);
            if (a == it->second->attrs.end()) {
                t[i].ulValueLen = ck::UNAVAILABLE_INFORMATION;
                rv = ck::ATTRIBUTE_TYPE_INVALID;
                continue;
            }
            if (t[i].type == ck::A_VALUE && it->second->sensitive) {
                t[i].ulValueLen = ck::UNAVAILABLE_INFORMATION;
                rv = ck::ATTRIBUTE_SENSITIVE;
                continue;
            }
            if (!t[i].pValue) {
                t[i].ulValueLen = ck::ULONG(a->second.size());
            } else if (t[i].ulValueLen < a->second.size()) {
                t[i].ulValueLen = ck::UNAVAILABLE_INFORMATION;
                rv = ck::BUFFER_TOO_SMALL;
            } else {
                if (!a->second.empty()) {
                    std::memcpy(t[i].pValue, a->second.data(), a->second.size());
                }
                t[i].ulValueLen = ck::ULONG(a->second.size());
            }
        }
        return rv;
    }

    ck::RV C_SetAttributeValue(ck::SESSION_HANDLE h, ck::OBJECT_HANDLE o, ck::ATTRIBUTE* t, ck::ULONG n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        auto it = tk.objects.find(o);
        if (it == tk.objects.end() || !visible(tk, *it->second)) {
            return ck::OBJECT_HANDLE_INVALID;
        }
        for (ck::ULONG i = 0; i < n; ++i) {
            if (t[i].type != ck::A_ID && t[i].type != ck::A_LABEL) {
                return ck::ATTRIBUTE_TYPE_INVALID;
            }
            const auto* p = static_cast<const uint8_t*>(t[i].pValue);
            it->second->attrs[t[i].type] = bytes(p, p + t[i].ulValueLen);
        }
        return ck::OK;
    }

    ck::RV C_FindObjectsInit(ck::SESSION_HANDLE h, ck::ATTRIBUTE* t, ck::ULONG n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (s->finding) {
            return ck::OPERATION_ACTIVE;
        }
        s->found.clear();
        s->found_at = 0;
        s->finding = true;
        for (auto& [handle, o] : tk.objects) {
            if (!visible(tk, *o)) {
                continue;
            }
            bool match = true;
            for (ck::ULONG i = 0; i < n && match; ++i) {
                auto a = o->attrs.find(t[i].type);
                const auto* p = static_cast<const uint8_t*>(t[i].pValue);
                match = a != o->attrs.end() && a->second == bytes(p, p + t[i].ulValueLen);
            }
            if (match) {
                s->found.push_back(handle);
            }
        }
        return ck::OK;
    }

    ck::RV C_FindObjects(ck::SESSION_HANDLE h, ck::OBJECT_HANDLE* out, ck::ULONG max, ck::ULONG* n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (!s->finding) {
            return ck::OPERATION_NOT_INITIALIZED;
        }
        ck::ULONG k = 0;
        while (k < max && s->found_at < s->found.size()) {
            out[k++] = s->found[s->found_at++];
        }
        *n = k;
        return ck::OK;
    }

    ck::RV C_FindObjectsFinal(ck::SESSION_HANDLE h) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        s->finding = false;
        return ck::OK;
    }

    ck::RV op_init(Operation& op, ck::SESSION_HANDLE h, ck::MECHANISM* m, ck::OBJECT_HANDLE key, std::initializer_list<ck::MECHANISM_TYPE> allowed) {
        auto& tk = token();
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (op.active) {
            return ck::OPERATION_ACTIVE;
        }
        bool ok = false;
        for (auto a : allowed) {
            ok = ok || a == m->mechanism;
        }
        if (!ok || tk.disabled.count(m->mechanism)) {
            return ck::MECHANISM_INVALID;
        }
        auto it = tk.objects.find(key);
        if (it == tk.objects.end() || !visible(tk, *it->second) || !it->second->pkey) {
            return ck::KEY_HANDLE_INVALID;
        }
        const bytes type = it->second->attrs[ck::A_KEY_TYPE];
        const bool rsa = type == ulong_bytes(ck::K_RSA), ec = type == ulong_bytes(ck::K_EC), ed = type == ulong_bytes(ck::K_EC_EDWARDS);
        const auto mech = m->mechanism;
        if (((mech == ck::M_RSA_PKCS || mech == ck::M_RSA_PKCS_PSS || mech == ck::M_RSA_PKCS_OAEP) && !rsa) || ((mech == ck::M_ECDSA || mech == ck::M_ECDH1_DERIVE) && !ec) ||
            (mech == ck::M_EDDSA && !ed)) {
            return ck::KEY_TYPE_INCONSISTENT;
        }
        op = Operation{true, m->mechanism, key, {}};
        if (m->pParameter && m->ulParameterLen) {
            const auto* p = static_cast<const uint8_t*>(m->pParameter);
            op.params.assign(p, p + m->ulParameterLen);
        }
        if (mech == ck::M_RSA_PKCS_PSS && op.params.size() != sizeof(ck::RSA_PKCS_PSS_PARAMS)) {
            op.active = false;
            return ck::MECHANISM_PARAM_INVALID;
        }
        if (mech == ck::M_RSA_PKCS_OAEP && op.params.size() != sizeof(ck::RSA_PKCS_OAEP_PARAMS)) {
            op.active = false;
            return ck::MECHANISM_PARAM_INVALID;
        }
        return ck::OK;
    }

    ck::RV C_SignInit(ck::SESSION_HANDLE h, ck::MECHANISM* m, ck::OBJECT_HANDLE key) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        tk.after_finalize += tk.initialized ? 0 : 1;
        auto it = tk.sessions.find(h);
        if (it == tk.sessions.end()) {
            return tk.initialized ? ck::SESSION_HANDLE_INVALID : ck::CRYPTOKI_NOT_INITIALIZED;
        }
        return op_init(it->second.sign, h, m, key, {ck::M_RSA_PKCS, ck::M_RSA_PKCS_PSS, ck::M_ECDSA, ck::M_EDDSA});
    }

    ck::RV C_Sign(ck::SESSION_HANDLE h, ck::BYTE* data, ck::ULONG n, ck::BYTE* sig, ck::ULONG* sig_len) {
        auto& tk = token();
        std::unique_lock<std::mutex> l(tk.m);
        if (tk.gate_armed) {
            tk.gate_armed = false;
            ++tk.in_gate;
            const unsigned long finals = tk.finalizations;
            tk.cv.notify_all();
            tk.cv.wait(l, [&] { return tk.gate_open || tk.finalizations != finals; });
            --tk.in_gate;
            tk.cv.notify_all();
        }
        tk.after_finalize += tk.initialized ? 0 : 1;
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (!s->sign.active) {
            return ck::OPERATION_NOT_INITIALIZED;
        }
        return do_sign(tk, *s, data, n, sig, sig_len);
    }

    ck::RV C_DecryptInit(ck::SESSION_HANDLE h, ck::MECHANISM* m, ck::OBJECT_HANDLE key) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        auto it = tk.sessions.find(h);
        if (it == tk.sessions.end()) {
            return tk.initialized ? ck::SESSION_HANDLE_INVALID : ck::CRYPTOKI_NOT_INITIALIZED;
        }
        return op_init(it->second.decrypt, h, m, key, {ck::M_RSA_PKCS_OAEP});
    }

    ck::RV C_Decrypt(ck::SESSION_HANDLE h, ck::BYTE* data, ck::ULONG n, ck::BYTE* out, ck::ULONG* out_len) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (!s->decrypt.active) {
            return ck::OPERATION_NOT_INITIALIZED;
        }
        EVP_PKEY* k = tk.objects[s->decrypt.key]->pkey;
        ck::RSA_PKCS_OAEP_PARAMS p;
        std::memcpy(&p, s->decrypt.params.data(), sizeof p);
        EVP_PKEY_CTX* c = EVP_PKEY_CTX_new(k, nullptr);
        bool ok = EVP_PKEY_decrypt_init(c) == 1 && EVP_PKEY_CTX_set_rsa_padding(c, RSA_PKCS1_OAEP_PADDING) == 1 &&
                  EVP_PKEY_CTX_set_rsa_oaep_md(c, md_of(p.hashAlg)) == 1 && EVP_PKEY_CTX_set_rsa_mgf1_md(c, mgf_md(p.mgf)) == 1;
        size_t len = 0;
        ok = ok && EVP_PKEY_decrypt(c, nullptr, &len, data, n) == 1;
        bytes plain(len);
        ok = ok && EVP_PKEY_decrypt(c, plain.data(), &len, data, n) == 1;
        EVP_PKEY_CTX_free(c);
        if (!ok) {
            s->decrypt.active = false;
            return ck::ENCRYPTED_DATA_INVALID;
        }
        plain.resize(len);
        if (!out) {
            *out_len = ck::ULONG(n);   // at most the ciphertext's size, as a token may answer
            return ck::OK;
        }
        if (*out_len < plain.size()) {
            *out_len = ck::ULONG(plain.size());
            return ck::BUFFER_TOO_SMALL;
        }
        std::memcpy(out, plain.data(), plain.size());
        *out_len = ck::ULONG(plain.size());
        s->decrypt.active = false;
        return ck::OK;
    }

    ck::RV C_GenerateKeyPair(ck::SESSION_HANDLE h, ck::MECHANISM* m, ck::ATTRIBUTE* pt, ck::ULONG pn, ck::ATTRIBUTE* kt, ck::ULONG kn,
                             ck::OBJECT_HANDLE* pub, ck::OBJECT_HANDLE* priv) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        ++tk.generate_calls;
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (!tk.logged_in) {
            return ck::USER_NOT_LOGGED_IN;
        }
        if (tk.disabled.count(m->mechanism)) {
            return ck::MECHANISM_INVALID;
        }
        EVP_PKEY* k = nullptr;
        ck::KEY_TYPE type;
        bytes params = attr_of(pt, pn, ck::A_EC_PARAMS);
        if (m->mechanism == ck::M_RSA_PKCS_KEY_PAIR_GEN) {
            bytes bits = attr_of(pt, pn, ck::A_MODULUS_BITS);
            ck::ULONG b = 0;
            if (bits.size() != sizeof b) {
                return ck::TEMPLATE_INCOMPLETE;
            }
            std::memcpy(&b, bits.data(), sizeof b);
            k = EVP_PKEY_Q_keygen(nullptr, nullptr, "RSA", size_t(b));
            type = ck::K_RSA;
        } else if (m->mechanism == ck::M_EC_KEY_PAIR_GEN) {
            const char* curve = curve_name(params);
            if (!curve) {
                return ck::ATTRIBUTE_VALUE_INVALID;
            }
            k = EVP_PKEY_Q_keygen(nullptr, nullptr, "EC", curve);
            type = ck::K_EC;
        } else if (m->mechanism == ck::M_EC_EDWARDS_KEY_PAIR_GEN) {
            if (params != Ed25519) {
                return ck::ATTRIBUTE_VALUE_INVALID;
            }
            k = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
            type = ck::K_EC_EDWARDS;
        } else {
            return ck::MECHANISM_INVALID;
        }
        if (!k) {
            return ck::FUNCTION_FAILED;
        }
        const bool on_token = attr_of(kt, kn, ck::A_TOKEN) == bool_bytes(true);
        if (on_token && !s->rw) {
            EVP_PKEY_free(k);
            return ck::SESSION_READ_ONLY;
        }
        auto make = [&](ck::OBJECT_CLASS cls, ck::ATTRIBUTE* t, ck::ULONG n) {
            auto o = std::make_unique<Object>();
            for (ck::ULONG i = 0; i < n; ++i) {
                const auto* p = static_cast<const uint8_t*>(t[i].pValue);
                o->attrs[t[i].type] = bytes(p, p + t[i].ulValueLen);
            }
            o->attrs[ck::A_CLASS] = ulong_bytes(cls);
            o->attrs[ck::A_KEY_TYPE] = ulong_bytes(type);
            if (!o->attrs.count(ck::A_LABEL)) {
                o->attrs[ck::A_LABEL] = {};
            }
            if (!o->attrs.count(ck::A_ID)) {
                o->attrs[ck::A_ID] = {};
            }
            put_public(*o, k, type, params);
            o->session = on_token ? 0 : h;
            EVP_PKEY_up_ref(k);
            o->pkey = k;
            return o;
        };
        auto po = make(ck::O_PUBLIC_KEY, pt, pn);
        if (type != ck::K_RSA) {
            po->attrs[ck::A_EC_POINT] = der_octets(public_point(k, type));
        }
        auto ko = make(ck::O_PRIVATE_KEY, kt, kn);
        ko->is_private = true;
        ko->sensitive = true;
        EVP_PKEY_free(k);
        *pub = tk.no_public_objects ? 0 : add(tk, std::move(po));
        *priv = add(tk, std::move(ko));
        return ck::OK;
    }

    ck::RV C_DeriveKey(ck::SESSION_HANDLE h, ck::MECHANISM* m, ck::OBJECT_HANDLE base, ck::ATTRIBUTE* t, ck::ULONG n, ck::OBJECT_HANDLE* out) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        if (m->mechanism != ck::M_ECDH1_DERIVE || tk.disabled.count(m->mechanism)) {
            return ck::MECHANISM_INVALID;
        }
        if (m->ulParameterLen != sizeof(ck::ECDH1_DERIVE_PARAMS)) {
            return ck::MECHANISM_PARAM_INVALID;
        }
        auto it = tk.objects.find(base);
        if (it == tk.objects.end() || !visible(tk, *it->second) || it->second->attrs[ck::A_KEY_TYPE] != ulong_bytes(ck::K_EC)) {
            return ck::KEY_HANDLE_INVALID;
        }
        ck::ECDH1_DERIVE_PARAMS p;
        std::memcpy(&p, m->pParameter, sizeof p);
        EVP_PKEY* peer = EVP_PKEY_new();
        EVP_PKEY_copy_parameters(peer, it->second->pkey);
        bool ok = EVP_PKEY_set1_encoded_public_key(peer, p.pPublicData, p.ulPublicDataLen) == 1;
        EVP_PKEY_CTX* c = EVP_PKEY_CTX_new(it->second->pkey, nullptr);
        ok = ok && EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, peer) == 1;
        size_t len = 0;
        ok = ok && EVP_PKEY_derive(c, nullptr, &len) == 1;
        bytes z(len);
        ok = ok && EVP_PKEY_derive(c, z.data(), &len) == 1;
        EVP_PKEY_CTX_free(c);
        EVP_PKEY_free(peer);
        if (!ok) {
            return ck::ARGUMENTS_BAD;
        }
        auto o = std::make_unique<Object>();
        for (ck::ULONG i = 0; i < n; ++i) {
            const auto* q = static_cast<const uint8_t*>(t[i].pValue);
            o->attrs[t[i].type] = bytes(q, q + t[i].ulValueLen);
        }
        o->attrs[ck::A_VALUE] = z;
        OPENSSL_cleanse(z.data(), z.size());
        o->sensitive = o->attrs[ck::A_SENSITIVE] != bool_bytes(false) || o->attrs[ck::A_EXTRACTABLE] != bool_bytes(true);
        o->session = h;
        *out = add(tk, std::move(o));
        return ck::OK;
    }

    ck::RV C_GenerateRandom(ck::SESSION_HANDLE h, ck::BYTE* out, ck::ULONG n) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        Session* s = nullptr;
        if (ck::RV r = session_of(tk, h, s); r != ck::OK) {
            return r;
        }
        return RAND_bytes(out, int(n)) == 1 ? ck::OK : ck::FUNCTION_FAILED;
    }

    template<class... A>
    ck::RV unsupported(A...) {
        return ck::FUNCTION_NOT_SUPPORTED;
    }

    ck::FUNCTION_LIST& list() {
        static ck::FUNCTION_LIST fl = [] {
            ck::FUNCTION_LIST f{};
            f.version = {2, 40};
            f.C_Initialize = C_Initialize;
            f.C_Finalize = C_Finalize;
            f.C_GetInfo = C_GetInfo;
            f.C_GetFunctionList = get_function_list;
            f.C_GetSlotList = C_GetSlotList;
            f.C_GetSlotInfo = C_GetSlotInfo;
            f.C_GetTokenInfo = C_GetTokenInfo;
            f.C_GetMechanismList = unsupported<ck::SLOT_ID, ck::MECHANISM_TYPE*, ck::ULONG*>;
            f.C_GetMechanismInfo = unsupported<ck::SLOT_ID, ck::MECHANISM_TYPE, ck::MECHANISM_INFO*>;
            f.C_InitToken = unsupported<ck::SLOT_ID, ck::UTF8CHAR*, ck::ULONG, ck::UTF8CHAR*>;
            f.C_InitPIN = unsupported<ck::SESSION_HANDLE, ck::UTF8CHAR*, ck::ULONG>;
            f.C_SetPIN = unsupported<ck::SESSION_HANDLE, ck::UTF8CHAR*, ck::ULONG, ck::UTF8CHAR*, ck::ULONG>;
            f.C_OpenSession = C_OpenSession;
            f.C_CloseSession = C_CloseSession;
            f.C_CloseAllSessions = C_CloseAllSessions;
            f.C_GetSessionInfo = unsupported<ck::SESSION_HANDLE, ck::SESSION_INFO*>;
            f.C_GetOperationState = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG*>;
            f.C_SetOperationState = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::OBJECT_HANDLE, ck::OBJECT_HANDLE>;
            f.C_Login = C_Login;
            f.C_Logout = C_Logout;
            f.C_CreateObject = C_CreateObject;
            f.C_CopyObject = unsupported<ck::SESSION_HANDLE, ck::OBJECT_HANDLE, ck::ATTRIBUTE*, ck::ULONG, ck::OBJECT_HANDLE*>;
            f.C_DestroyObject = C_DestroyObject;
            f.C_GetObjectSize = unsupported<ck::SESSION_HANDLE, ck::OBJECT_HANDLE, ck::ULONG*>;
            f.C_GetAttributeValue = C_GetAttributeValue;
            f.C_SetAttributeValue = C_SetAttributeValue;
            f.C_FindObjectsInit = C_FindObjectsInit;
            f.C_FindObjects = C_FindObjects;
            f.C_FindObjectsFinal = C_FindObjectsFinal;
            f.C_EncryptInit = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::OBJECT_HANDLE>;
            f.C_Encrypt = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_EncryptUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_EncryptFinal = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG*>;
            f.C_DecryptInit = C_DecryptInit;
            f.C_Decrypt = C_Decrypt;
            f.C_DecryptUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_DecryptFinal = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG*>;
            f.C_DigestInit = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*>;
            f.C_Digest = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_DigestUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG>;
            f.C_DigestKey = unsupported<ck::SESSION_HANDLE, ck::OBJECT_HANDLE>;
            f.C_DigestFinal = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG*>;
            f.C_SignInit = C_SignInit;
            f.C_Sign = C_Sign;
            f.C_SignUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG>;
            f.C_SignFinal = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG*>;
            f.C_SignRecoverInit = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::OBJECT_HANDLE>;
            f.C_SignRecover = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_VerifyInit = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::OBJECT_HANDLE>;
            f.C_Verify = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG>;
            f.C_VerifyUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG>;
            f.C_VerifyFinal = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG>;
            f.C_VerifyRecoverInit = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::OBJECT_HANDLE>;
            f.C_VerifyRecover = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_DigestEncryptUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_DecryptDigestUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_SignEncryptUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_DecryptVerifyUpdate = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG, ck::BYTE*, ck::ULONG*>;
            f.C_GenerateKey = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::ATTRIBUTE*, ck::ULONG, ck::OBJECT_HANDLE*>;
            f.C_GenerateKeyPair = C_GenerateKeyPair;
            f.C_WrapKey = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::OBJECT_HANDLE, ck::OBJECT_HANDLE, ck::BYTE*, ck::ULONG*>;
            f.C_UnwrapKey = unsupported<ck::SESSION_HANDLE, ck::MECHANISM*, ck::OBJECT_HANDLE, ck::BYTE*, ck::ULONG, ck::ATTRIBUTE*, ck::ULONG, ck::OBJECT_HANDLE*>;
            f.C_DeriveKey = C_DeriveKey;
            f.C_SeedRandom = unsupported<ck::SESSION_HANDLE, ck::BYTE*, ck::ULONG>;
            f.C_GenerateRandom = C_GenerateRandom;
            f.C_GetFunctionStatus = unsupported<ck::SESSION_HANDLE>;
            f.C_CancelFunction = unsupported<ck::SESSION_HANDLE>;
            f.C_WaitForSlotEvent = unsupported<ck::FLAGS, ck::SLOT_ID*, void*>;
            return f;
        }();
        return fl;
    }

    ck::RV get_function_list(ck::FUNCTION_LIST** out) {
        if (!out) {
            return ck::ARGUMENTS_BAD;
        }
        *out = &list();
        return ck::OK;
    }
}

extern "C" {
    __attribute__((visibility("default"))) ck::RV C_GetFunctionList(ck::FUNCTION_LIST** out) {
        return get_function_list(out);
    }

    // The faults of the tests: 0 reset (no object, no session, the PIN's
    // tries back, logged out, no fault), 1 the token removed, 2 inserted,
    // 3 the next session call a device error, 4 the mechanism arg missing,
    // 5 every mechanism back, 6 the next key pairs without their public
    // objects (arg 1) or with them (0), 7 a PIN pad (arg 1) or none
    // The sessions open now (DESIGN 1082 I: a test counts the sessions a
    // call leaves open)
    __attribute__((visibility("default"))) unsigned long sgcl_test_token_sessions() {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        return static_cast<unsigned long>(tk.sessions.size());
    }

    __attribute__((visibility("default"))) void sgcl_test_token_control(int what, unsigned long arg) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        switch (what) {
            case 0:
                tk.objects.clear();
                tk.sessions.clear();
                tk.tries = 3;
                tk.logged_in = false;
                tk.present = true;
                tk.device_error_next = false;
                tk.no_public_objects = false;
                tk.pin_pad = false;
                tk.disabled.clear();
                tk.gate_armed = false;
                tk.gate_open = false;
                tk.finalize_beside_call = 0;
                tk.after_finalize = 0;
                break;
            case 1: tk.present = false; break;
            case 2: tk.present = true; break;
            case 3: tk.device_error_next = true; break;
            case 4: tk.disabled.insert(arg); break;
            case 5: tk.disabled.clear(); break;
            case 6: tk.no_public_objects = arg != 0; break;
            case 7: tk.pin_pad = arg != 0; break;
            case 8:
                tk.gate_armed = true;
                tk.gate_open = false;
                break;
            case 9:
                tk.gate_open = true;
                tk.cv.notify_all();
                break;
            default: break;
        }
    }

    // Waits on the gate: 0 until a C_Sign is inside it, 1 until none is or
    // `ms` passed; whether the condition holds
    __attribute__((visibility("default"))) bool sgcl_test_token_wait(int what, unsigned long ms) {
        auto& tk = token();
        std::unique_lock<std::mutex> l(tk.m);
        auto inside = [&] { return tk.in_gate > 0; };
        if (what == 0) {
            return tk.cv.wait_for(l, std::chrono::milliseconds(ms), inside);
        }
        return tk.cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return !inside(); });
    }

    // 0: the C_Initialize calls so far, 1: the C_Finalize calls, 2: the objects, 3: the sessions,
    // 4: the C_Finalize calls beside a call in the gate, 5: the sign calls after C_Finalize,
    // 6: the C_GenerateKeyPair calls
    __attribute__((visibility("default"))) unsigned long sgcl_test_token_count(int what) {
        auto& tk = token();
        std::lock_guard<std::mutex> l(tk.m);
        switch (what) {
            case 0: return tk.initializations;
            case 1: return tk.finalizations;
            case 2: return tk.objects.size();
            case 4: return tk.finalize_beside_call;
            case 5: return tk.after_finalize;
            case 6: return tk.generate_calls;
            default: return tk.sessions.size();
        }
    }
}
