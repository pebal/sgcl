//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/sealer.h: the key set, its derived keys, the
// formats of sealed data, tokens and streams, written from the header's
// description (XChaCha20-Poly1305 and ChaCha20-Poly1305 of chacha20_poly1305.h,
// HKDF and HMAC over SHA-256, age's STREAM construction for the chunks).
#include <sgcl/crypto/sealer.h>
#include <src/crypto/detail/key_gate.h>
#include <src/encoding/detail/kind_values.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/keyring.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto {
    namespace {
        constexpr size_t key_size = 32;
        constexpr size_t max_keys = 1024;
        constexpr size_t max_token_text = 64 * 1024;
        constexpr size_t max_export_text = 1024 * 1024;
        constexpr size_t chunk = 64 * 1024;
        constexpr size_t tag = 16;
        constexpr size_t xnonce = 24;
        constexpr unsigned char v_sealed = 1, v_signed = 2, v_sealed_token = 3, v_stream = 4;

        // One key of the set and the keys derived from it, in plain memory
        struct Key {
            uint32_t id = 0;
            int64_t created_ms = 0;
            unsigned char key[key_size];
            unsigned char aead[key_size];
            unsigned char mac[key_size];
            unsigned char wrap[key_size];
        };

        span<const byte> view(const void* p, size_t n) noexcept {
            return span<const byte>(static_cast<const byte*>(p), n);
        }

        span<byte> view_mut(void* p, size_t n) noexcept {
            return span<byte>(static_cast<byte*>(p), n);
        }

        void store32(unsigned char* p, uint32_t v) noexcept {
            p[0] = (unsigned char)(v >> 24);
            p[1] = (unsigned char)(v >> 16);
            p[2] = (unsigned char)(v >> 8);
            p[3] = (unsigned char)v;
        }

        uint32_t load32(const unsigned char* p) noexcept {
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        }

        void store64(unsigned char* p, uint64_t v) noexcept {
            for (int i = 0; i < 8; ++i) {
                p[i] = (unsigned char)(v >> (56 - 8 * i));
            }
        }

        uint64_t load64(const unsigned char* p) noexcept {
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i) {
                v = v << 8 | p[i];
            }
            return v;
        }

        // The key's id and its three keys (HKDF-SHA256, no salt)
        void derive(Key& k) noexcept {
            auto id = hmac<sha256>::of(view("id", 2), view(k.key, key_size));
            k.id = load32(reinterpret_cast<const unsigned char*>(id.data()));
            const auto ikm = view(k.key, key_size);
            hkdf<sha256>::derive_to(view_mut(k.aead, key_size), slice<const byte>(), ikm, view("sgcl sealer v1 aead", 19));
            hkdf<sha256>::derive_to(view_mut(k.mac, key_size), slice<const byte>(), ikm, view("sgcl sealer v1 mac", 18));
            hkdf<sha256>::derive_to(view_mut(k.wrap, key_size), slice<const byte>(), ikm, view("sgcl sealer v1 wrap", 19));
        }

        std::string ad_of(char version, string_view purpose) {
            std::string ad = "sgcl-sealer-";
            ad += version;
            ad.append(purpose.data(), purpose.size());
            return ad;
        }

        error fail(errc e, const char* what) {
            return error(e, string(what));
        }

        io::error io_fail(errc e, const char* op, const char* what) {
            return io::error(make_error_code(e), string(op), string(what));
        }
    }

    struct sealer::State {
        // plain: the keys, zeroed by their holder (RULES 3.17), the program's few (DESIGN 886)
        std::vector<Key> keys;   // the primary first; plain memory, zeroed at close() or when the state goes
        detail::KeyGate gate;    // the uses of the keys, close() (DESIGN 1001)

        State() = default;
        State(const State&) = delete;
        State& operator=(const State&) = delete;

        // The sweep (RULES 3.8): the gate ended first, so that a use from
        // another destructor of the same sweep answers closed rather than
        // read the emptied keys; the gate's dying test answers so before
        // the state is read at all (review 1001 O3, DESIGN 1035)
        ~State() {
            gate.retire();
            wipe();
        }

        // The keys zeroed and their block freed: by close() or the last use
        // after it (the gate: no use reads them then), or when the state goes
        void wipe() noexcept {
            if (!keys.empty()) {
                detail::secure_zero(keys.data(), keys.size() * sizeof(Key));
            }
            std::vector<Key>().swap(keys);
        }

        const Key& primary() const noexcept {
            return keys.front();
        }

        // The key of id, or nullptr; a scan of at most 1024 ids
        const Key* find(uint32_t id) const noexcept {
            for (const auto& k : keys) {
                if (k.id == id) {
                    return &k;
                }
            }
            return nullptr;
        }

        bool add(const unsigned char* key, int64_t created_ms) {
            Key k;
            std::memcpy(k.key, key, key_size);
            k.created_ms = created_ms;
            derive(k);
            const bool fresh = find(k.id) == nullptr;
            if (fresh) {
                keys.push_back(k);
            }
            detail::secure_zero(&k, sizeof k);
            return fresh;
        }

        void add_random(int64_t created_ms) {
            for (;;) {   // a new id: one of 2^32 taken by the set is drawn again
                unsigned char key[key_size];
                random::fill(view_mut(key, key_size));
                const bool ok = add(key, created_ms);
                detail::secure_zero(key, key_size);
                if (ok) {
                    return;
                }
            }
        }
    };

    sealer::sealer(tracked_ptr<State> s) noexcept
    : _s(std::move(s)) {
    }

    void sealer::close() noexcept {
        detail::close_keys(*sgcl::detail::nonnull(_s));
    }

    namespace {
        // An operation without an error channel on a closed set: the
        // program's mistake, knowable before the call (RULES 4, Errors)
        [[noreturn]] SGCL_NOINLINE void closed_set(const char* who) {
            throw std::logic_error(std::string("sgcl::crypto::sealer::") + who + ": the key set is closed");
        }

        error closed_error(const char* who) {
            return error(errc::closed, string(std::string("sgcl::crypto::sealer::") + who + ": the key set is closed"));
        }

        io::error closed_io(const char* who) {
            return io::error(io::errc::closed, string(std::string("sgcl::crypto::sealer::") + who), string("the key set is closed"));
        }
    }

    namespace {
        int64_t now_ms() noexcept {
            return time::now().unix_milli();
        }
    }

    sealer sealer::generate() {
        auto s = make_tracked<State>();
        s->keys.reserve(1);
        s->add_random(now_ms());
        return sealer(std::move(s));
    }

    expected<sealer, error> sealer::from_key(span<const byte> key) {
        if (key.size() != key_size) {
            return unexpected<error>(fail(errc::invalid_key, "sgcl::crypto::sealer: a key is 32 bytes"));
        }
        auto s = make_tracked<State>();
        s->add(reinterpret_cast<const unsigned char*>(key.data()), now_ms());
        return sealer(std::move(s));
    }

    expected<sealer, error> sealer::from_keys(span<const byte> primary, span<const secret_bytes> previous) {
        if (primary.size() != key_size) {
            return unexpected<error>(fail(errc::invalid_key, "sgcl::crypto::sealer: a key is 32 bytes"));
        }
        if (previous.size() + 1 > max_keys) {
            return unexpected<error>(fail(errc::invalid_key, "sgcl::crypto::sealer: more than 1024 keys"));
        }
        auto s = make_tracked<State>();
        s->keys.reserve(previous.size() + 1);
        const int64_t t = now_ms();
        s->add(reinterpret_cast<const unsigned char*>(primary.data()), t);
        for (const auto& p : previous) {
            if (p.size() != key_size) {
                return unexpected<error>(fail(errc::invalid_key, "sgcl::crypto::sealer: a key is 32 bytes"));
            }
            if (!s->add(reinterpret_cast<const unsigned char*>(p.as_span().data()), t)) {
                return unexpected<error>(fail(errc::invalid_key, "sgcl::crypto::sealer: two keys of one id"));
            }
        }
        return sealer(std::move(s));
    }

    sealer sealer::rotate() const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("rotate");
        }
        if (_s->keys.size() + 1 > max_keys) {
            throw std::length_error("sgcl::crypto::sealer::rotate: 1024 keys (retire some)");
        }
        auto s = make_tracked<State>();
        s->keys.reserve(_s->keys.size() + 1);
        s->keys.push_back(Key{});   // the new primary's place
        for (const auto& k : _s->keys) {
            s->keys.push_back(k);
        }
        // the new primary: a random key whose id the set has not
        for (;;) {
            Key& k = s->keys.front();
            random::fill(view_mut(k.key, key_size));
            k.created_ms = now_ms();
            derive(k);
            bool taken = false;
            for (size_t i = 1; i < s->keys.size(); ++i) {
                taken = taken || s->keys[i].id == k.id;
            }
            if (!taken) {
                break;
            }
        }
        return sealer(std::move(s));
    }

    sealer sealer::retire(uint32_t id) const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("retire");
        }
        if (_s->primary().id == id) {
            throw std::invalid_argument("sgcl::crypto::sealer::retire: the primary key");
        }
        auto s = make_tracked<State>();
        s->keys.reserve(_s->keys.size());
        for (const auto& k : _s->keys) {
            if (k.id != id) {
                s->keys.push_back(k);
            }
        }
        return sealer(std::move(s));
    }

    vector<sealer::key_info> sealer::keys() const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("keys");
        }
        vector<key_info> out;
        out.reserve(_s->keys.size());
        for (size_t i = 0; i < _s->keys.size(); ++i) {
            out.push_back(key_info{_s->keys[i].id, time::datetime::from_unix_milli(_s->keys[i].created_ms, time::zone::utc()), i == 0});
        }
        return out;
    }

    // --- sealed data ---------------------------------------------------------

    vector<byte> sealer::seal(span<const byte> data, string_view purpose) const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("seal");
        }
        const Key& k = _s->primary();
        const std::string ad = ad_of('1', purpose);
        vector<byte> out(1 + 4 + xnonce + data.size() + tag);
        auto* o = reinterpret_cast<unsigned char*>(out.data());
        o[0] = v_sealed;
        store32(o + 1, k.id);
        random::fill(view_mut(o + 5, xnonce));
        xchacha20_poly1305 a(view(k.aead, key_size));
        a.seal_to(view_mut(o + 5 + xnonce, data.size() + tag), view(o + 5, xnonce), data, view(ad.data(), ad.size()));
        return out;
    }

    namespace {
        // The key of a sealed message's id; the primary for an unknown id,
        // so that its open fails after the same work
        const Key& key_or_primary(const std::vector<Key>& keys, uint32_t id, bool& known) noexcept {
            for (const auto& k : keys) {
                if (k.id == id) {
                    known = true;
                    return k;
                }
            }
            known = false;
            return keys.front();
        }

        // A sealed message's parts: its key (the primary for an unknown id),
        // the nonce and the ciphertext with its tag; malformed when it is too
        // short or of another version
        struct Sealed {
            const Key* key;
            bool known;
            const unsigned char* nonce;
            span<const byte> body;
            size_t size;   // of the plaintext
        };

        expected<Sealed, error> parts_of(const std::vector<Key>& keys, span<const byte> sealed) {
            const auto* p = reinterpret_cast<const unsigned char*>(sealed.data());
            if (sealed.size() < 1 + 4 + xnonce + tag || p[0] != v_sealed) {
                return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::open: not sealed data of this version"));
            }
            Sealed r;
            r.key = &key_or_primary(keys, load32(p + 1), r.known);
            r.nonce = p + 5;
            r.size = sealed.size() - (1 + 4 + xnonce + tag);
            r.body = sealed.subspan(5 + xnonce, r.size + tag);
            return r;
        }

        // The open of parts into out (r.size bytes); authentication when it fails
        expected<void, error> open_parts(const Sealed& r, span<byte> out, string_view purpose) {
            const std::string ad = ad_of('1', purpose);
            xchacha20_poly1305 a(view(r.key->aead, key_size));
            auto o = a.open_to(out, view(r.nonce, xnonce), r.body, view(ad.data(), ad.size()));
            if (!o || !r.known) {
                if (o) {   // opened under the primary for an unknown id: nothing of it kept
                    detail::secure_zero(out.data(), out.size());
                }
                return unexpected<error>(fail(errc::authentication, "sgcl::crypto::sealer::open: the data does not open (another key, purpose or data)"));
            }
            return {};
        }
    }

    expected<vector<byte>, error> sealer::open(span<const byte> sealed, string_view purpose) const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected<error>(closed_error("open"));
        }
        auto r = parts_of(_s->keys, sealed);
        if (!r) {
            return unexpected<error>(r.error());
        }
        vector<byte> out(r->size);
        if (auto o = open_parts(*r, out.as_slice(), purpose); !o) {
            return unexpected<error>(o.error());
        }
        return out;
    }

    expected<secret_bytes, error> sealer::open_secret(span<const byte> sealed, string_view purpose) const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected<error>(closed_error("open_secret"));
        }
        auto r = parts_of(_s->keys, sealed);
        if (!r) {
            return unexpected<error>(r.error());
        }
        secret_bytes out(r->size);
        if (auto o = open_parts(*r, out.as_span(), purpose); !o) {
            return unexpected<error>(o.error());
        }
        return out;
    }

    // --- tokens ----------------------------------------------------------------

    namespace {
        int64_t expiry_of(duration valid_for) noexcept {
            const int64_t now = now_ms();
            const int64_t d = valid_for.milliseconds();
            return d > 0 && now > INT64_MAX - d ? INT64_MAX : now + d;
        }

        // The MAC of a signed token: HMAC(mac key, the token's bytes before
        // the MAC || the purpose's length (4) || the purpose)
        array<byte, 32> token_mac(const Key& k, const unsigned char* head, size_t n, string_view purpose) noexcept {
            hmac<sha256> h(view(k.mac, key_size));
            h.update(view(head, n));
            unsigned char len[4];
            store32(len, uint32_t(purpose.size()));
            h.update(view(len, 4));
            h.update(view(purpose.data(), purpose.size()));
            return h.value();
        }

        // The bytes of a token's text: base64url without padding, written
        // back the same (no second spelling of one token)
        expected<vector<byte>, error> token_bytes(string_view token) {
            if (token.size() > max_token_text) {
                return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer: a token longer than 64 KiB"));
            }
            // decoded where the text lies (the view's text is the caller's):
            // the most it decodes to, then the bytes it gave
            const auto& radix = encoding::base64::raw_url;
            vector<byte> b;
            b.resize(radix.max_decoded_size(token.size()));
            // rules-lint: ok K6: a token, ciphertext and tag
            auto n = radix.decode_to(span<byte>(b.data(), b.size()), token);
            // rules-lint: ok K6: a token, ciphertext and tag
            if (!n || !(radix.encode(span<const byte>(b.data(), *n)) == token)) {
                return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer: a token that is not base64url without padding"));
            }
            b.resize(*n);
            return b;
        }
    }

    namespace {
        // A token's text is at most 64 KiB (what verify_token and
        // open_token read): a payload that makes a longer one is a broken
        // contract
        void check_token_size(size_t bytes, const char* who) {
            if ((bytes + 2) / 3 * 4 > max_token_text) {
                throw std::invalid_argument(std::string("sgcl::crypto::sealer::") + who + ": a payload whose token would pass 64 KiB of text");
            }
        }
    }

    string sealer::sign_token(string_view payload, string_view purpose, duration valid_for) const {
        check_token_size(1 + 4 + 8 + payload.size() + 32, "sign_token");
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("sign_token");
        }
        const Key& k = _s->primary();
        std::vector<unsigned char> t(1 + 4 + 8 + payload.size() + 32);
        t[0] = v_signed;
        store32(t.data() + 1, k.id);
        store64(t.data() + 5, uint64_t(expiry_of(valid_for)));
        if (!payload.empty()) {
            sgcl::detail::copy_bytes(t.data() + 13, payload.data(), payload.size());
        }
        auto mac = token_mac(k, t.data(), 13 + payload.size(), purpose);
        std::memcpy(t.data() + 13 + payload.size(), mac.data(), 32);
        return encoding::base64::raw_url.encode(view(t.data(), t.size()));
    }

    expected<string, error> sealer::verify_token(string_view token, string_view purpose) const {
        // rules-lint: ok K6: a token, ciphertext and tag
        auto b = token_bytes(token);
        if (!b) {
            return unexpected<error>(b.error());
        }
        const auto* p = reinterpret_cast<const unsigned char*>(b->data());
        const size_t n = b->size();
        if (n < 1 + 4 + 8 + 32 || p[0] != v_signed) {
            return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::verify_token: not a signed token of this version"));
        }
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected<error>(closed_error("verify_token"));
        }
        bool known = false;
        const Key& k = key_or_primary(_s->keys, load32(p + 1), known);
        auto mac = token_mac(k, p, n - 32, purpose);
        if (!constant_time::equal(span<const byte>(mac.data(), 32), view(p + n - 32, 32)) || !known) {
            return unexpected<error>(fail(errc::verification, "sgcl::crypto::sealer::verify_token: the token is not this set's for this purpose"));
        }
        if (now_ms() > int64_t(load64(p + 5))) {
            return unexpected<error>(fail(errc::expired, "sgcl::crypto::sealer::verify_token: the token has expired"));
        }
        return string(reinterpret_cast<const char*>(p + 13), n - 13 - 32);
    }

    string sealer::seal_token(string_view payload, string_view purpose, duration valid_for) const {
        check_token_size(1 + 4 + xnonce + 8 + payload.size() + tag, "seal_token");
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("seal_token");
        }
        const Key& k = _s->primary();
        const std::string ad = ad_of('3', purpose);
        std::vector<unsigned char> plain(8 + payload.size());
        store64(plain.data(), uint64_t(expiry_of(valid_for)));
        if (!payload.empty()) {
            sgcl::detail::copy_bytes(plain.data() + 8, payload.data(), payload.size());
        }
        std::vector<unsigned char> t(1 + 4 + xnonce + plain.size() + tag);
        t[0] = v_sealed_token;
        store32(t.data() + 1, k.id);
        random::fill(view_mut(t.data() + 5, xnonce));
        xchacha20_poly1305 a(view(k.aead, key_size));
        a.seal_to(view_mut(t.data() + 5 + xnonce, plain.size() + tag), view(t.data() + 5, xnonce), view(plain.data(), plain.size()), view(ad.data(), ad.size()));
        return encoding::base64::raw_url.encode(view(t.data(), t.size()));
    }

    expected<string, error> sealer::open_token(string_view token, string_view purpose) const {
        // rules-lint: ok K6: a token, ciphertext and tag
        auto b = token_bytes(token);
        if (!b) {
            return unexpected<error>(b.error());
        }
        const auto* p = reinterpret_cast<const unsigned char*>(b->data());
        const size_t n = b->size();
        if (n < 1 + 4 + xnonce + 8 + tag || p[0] != v_sealed_token) {
            return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::open_token: not a sealed token of this version"));
        }
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected<error>(closed_error("open_token"));
        }
        bool known = false;
        const Key& k = key_or_primary(_s->keys, load32(p + 1), known);
        const std::string ad = ad_of('3', purpose);
        const size_t m = n - (1 + 4 + xnonce + tag);
        std::vector<unsigned char> plain(m);
        xchacha20_poly1305 a(view(k.aead, key_size));
        auto r = a.open_to(view_mut(plain.data(), m), view(p + 5, xnonce), view(p + 5 + xnonce, m + tag), view(ad.data(), ad.size()));
        if (!r || !known) {
            return unexpected<error>(fail(errc::authentication, "sgcl::crypto::sealer::open_token: the token does not open (another key, purpose or token)"));
        }
        if (now_ms() > int64_t(load64(plain.data()))) {
            return unexpected<error>(fail(errc::expired, "sgcl::crypto::sealer::open_token: the token has expired"));
        }
        return string(reinterpret_cast<const char*>(plain.data() + 8), m - 8);
    }

    // --- streams ---------------------------------------------------------------

    namespace {
        // The STREAM nonce of chunk i: the counter in 11 bytes, then 1 for the last
        void chunk_nonce(unsigned char* nonce, uint64_t i, bool last) noexcept {
            std::memset(nonce, 0, 3);
            store64(nonce + 3, i);
            nonce[11] = last ? 1 : 0;
        }

        // The data key of a header, unwrapped into dek; false when it does not open
        bool unwrap(const std::vector<Key>& keys, const unsigned char* h, unsigned char* dek) noexcept {
            bool known = false;
            const Key& k = key_or_primary(keys, load32(h + 1), known);
            xchacha20_poly1305 a(view(k.wrap, key_size));
            auto r = a.open_to(view_mut(dek, key_size), view(h + 5, xnonce), view(h + 5 + xnonce, key_size + tag), view(h, 5));
            return r.has_value() && known;
        }

        // The header of dek wrapped under k into h
        void wrap(const Key& k, const unsigned char* dek, unsigned char* h) {
            h[0] = v_stream;
            store32(h + 1, k.id);
            random::fill(view_mut(h + 5, xnonce));
            xchacha20_poly1305 a(view(k.wrap, key_size));
            a.seal_to(view_mut(h + 5 + xnonce, key_size + tag), view(h + 5, xnonce), view(dek, key_size), view(h, 5));
        }

        expected<void, io::error> write_all(const io::writer& out, const unsigned char* p, size_t n) {
            if (n == 0) {
                return {};
            }
            auto w = out.write(view(p, n));
            if (!w) {
                return unexpected<io::error>(w.error());
            }
            return {};
        }

        struct DataKey {
            unsigned char b[key_size];

            ~DataKey() {
                detail::secure_zero(b, key_size);
            }
        };
    }

    expected<void, io::error> sealer::seal_stream(const io::reader& in, const io::writer& out, string_view purpose) const {
        DataKey dek;
        random::fill(view_mut(dek.b, key_size));
        unsigned char header[stream_header_size];
        {
            // the set's key read for the header alone: the data key is the stream's own
            detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
            if (!use) {
                return unexpected<io::error>(closed_io("seal_stream"));
            }
            wrap(_s->primary(), dek.b, header);
        }
        if (auto w = write_all(out, header, stream_header_size); !w) {
            return w;
        }
        const std::string ad = ad_of('4', purpose);
        chacha20_poly1305 a(view(dek.b, key_size));
        // two chunks of buffer: the one being sealed is written only once
        // the next one shows whether it is the last
        auto buf = std::make_unique<unsigned char[]>(2 * (chunk + tag));
        unsigned char* cur = buf.get();
        unsigned char* next = buf.get() + chunk + tag;
        auto r = io::read_full(in, view_mut(cur, chunk));
        if (!r && !r.error().is_eof()) {
            return unexpected<io::error>(r.error());
        }
        size_t have = r ? *r : r.error().count();
        uint64_t index = 0;
        for (;;) {
            size_t more = 0;
            if (have == chunk) {
                auto n = io::read_full(in, view_mut(next, chunk));
                if (!n && !n.error().is_eof()) {
                    return unexpected<io::error>(n.error());
                }
                more = n ? *n : n.error().count();
            }
            const bool last = more == 0;
            if (index >= (uint64_t(1) << 32)) {
                throw std::length_error("sgcl::crypto::sealer::seal_stream: more than 2^32 chunks");
            }
            unsigned char nonce[12];
            chunk_nonce(nonce, index, last);
            a.seal_to(view_mut(cur, have + tag), view(nonce, 12), view(cur, have), view(ad.data(), ad.size()));
            if (auto w = write_all(out, cur, have + tag); !w) {
                return w;
            }
            if (last) {
                return {};
            }
            std::swap(cur, next);
            have = more;
            ++index;
        }
    }

    expected<void, io::error> sealer::open_stream(const io::reader& in, const io::writer& out, string_view purpose) const {
        unsigned char header[stream_header_size];
        auto h = io::read_full(in, view_mut(header, stream_header_size));
        if (!h || *h != stream_header_size || header[0] != v_stream) {
            if (!h && !h.error().is_eof()) {
                return unexpected<io::error>(h.error());
            }
            return unexpected<io::error>(io_fail(errc::malformed, "sgcl::crypto::sealer::open_stream", "not a sealed stream of this version"));
        }
        DataKey dek;
        {
            detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
            if (!use) {
                return unexpected<io::error>(closed_io("open_stream"));
            }
            if (!unwrap(_s->keys, header, dek.b)) {
                return unexpected<io::error>(io_fail(errc::authentication, "sgcl::crypto::sealer::open_stream", "the data key does not open (another key set)"));
            }
        }
        const std::string ad = ad_of('4', purpose);
        chacha20_poly1305 a(view(dek.b, key_size));
        // a chunk and one byte more: a chunk followed by a byte is not the
        // last, and the byte is the next chunk's first
        auto buf = std::make_unique<unsigned char[]>(chunk + tag + 1);
        unsigned char* c = buf.get();
        size_t pos = 0;
        for (uint64_t index = 0;; ++index) {
            auto r = io::read_full(in, view_mut(c + pos, chunk + tag + 1 - pos));
            if (!r && !r.error().is_eof()) {
                return unexpected<io::error>(r.error());
            }
            const size_t n = pos + (r ? *r : r.error().count());
            const bool last = n <= chunk + tag;
            const size_t m = last ? n : chunk + tag;
            if (m < tag || index >= (uint64_t(1) << 32) || (last && m == tag && index != 0)) {
                // the stream ends where no chunk can: before its last one
                return unexpected<io::error>(io_fail(errc::authentication, "sgcl::crypto::sealer::open_stream", "the stream is cut short"));
            }
            unsigned char nonce[12];
            chunk_nonce(nonce, index, last);
            if (!a.open_to(view_mut(c, m - tag), view(nonce, 12), view(c, m), view(ad.data(), ad.size()))) {
                return unexpected<io::error>(io_fail(errc::authentication, "sgcl::crypto::sealer::open_stream", "a chunk does not open (changed, moved or cut)"));
            }
            if (auto w = write_all(out, c, m - tag); !w) {
                return w;
            }
            if (last) {
                return {};
            }
            c[0] = c[chunk + tag];
            pos = 1;
        }
    }

    expected<vector<byte>, error> sealer::rewrap(span<const byte> header) const {
        const auto* h = reinterpret_cast<const unsigned char*>(header.data());
        if (header.size() < stream_header_size || h[0] != v_stream) {
            return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::rewrap: not the header of a sealed stream"));
        }
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected<error>(closed_error("rewrap"));
        }
        DataKey dek;
        if (!unwrap(_s->keys, h, dek.b)) {
            return unexpected<error>(fail(errc::authentication, "sgcl::crypto::sealer::rewrap: the data key does not open"));
        }
        vector<byte> out(stream_header_size);
        wrap(_s->primary(), dek.b, reinterpret_cast<unsigned char*>(out.data()));
        return out;
    }

    // --- keeping the set ------------------------------------------------------

    namespace {
        // The key that seals keys for export: HKDF of the wrapping key
        void export_key(unsigned char* out, span<const byte> wrapping_key) noexcept {
            hkdf<sha256>::derive_to(view_mut(out, key_size), slice<const byte>(), wrapping_key, view("sgcl sealer v1 export", 21));
        }
    }

    string sealer::export_keys(span<const byte> wrapping_key) const {
        if (wrapping_key.size() != key_size) {
            throw std::invalid_argument("sgcl::crypto::sealer::export_keys: a wrapping key is 32 bytes");
        }
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            closed_set("export_keys");
        }
        DataKey ek;
        export_key(ek.b, wrapping_key);
        xchacha20_poly1305 a(view(ek.b, key_size));
        std::string t = "{\"v\":1,\"primary\":" + std::to_string(_s->primary().id) + ",\"keys\":[";
        for (size_t i = 0; i < _s->keys.size(); ++i) {
            const Key& k = _s->keys[i];
            unsigned char sealed[xnonce + key_size + tag], ad[4];
            store32(ad, k.id);
            random::fill(view_mut(sealed, xnonce));
            a.seal_to(view_mut(sealed + xnonce, key_size + tag), view(sealed, xnonce), view(k.key, key_size), view(ad, 4));
            if (i) {
                t += ',';
            }
            t += "{\"id\":" + std::to_string(k.id) + ",\"created\":" + std::to_string(k.created_ms) + ",\"sealed\":\"";
            t += encoding::base64::raw_url.encode(view(sealed, sizeof sealed)).as_string_view();
            t += "\"}";
        }
        t += "]}";
        return string(t);
    }

    expected<sealer, error> sealer::import_keys(string_view text, span<const byte> wrapping_key) {
        if (wrapping_key.size() != key_size) {
            return unexpected<error>(fail(errc::invalid_key, "sgcl::crypto::sealer::import_keys: a wrapping key is 32 bytes"));
        }
        if (text.size() > max_export_text) {
            return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::import_keys: more than 1 MiB of text"));
        }
        auto doc = encoding::json::parse(text);
        auto bad = [] {
            return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::import_keys: not the text export_keys writes"));
        };
        if (!doc || !doc->is_object() || encoding::detail::number_int((*doc)["v"]).value_or(0) != 1 || !(*doc)["keys"].is_array()) {
            return bad();
        }
        const auto& list = (*doc)["keys"];
        const auto primary = encoding::detail::number_int((*doc)["primary"]);
        if (!primary || list.size() == 0 || list.size() > max_keys) {
            return bad();
        }
        DataKey ek;
        export_key(ek.b, wrapping_key);
        xchacha20_poly1305 a(view(ek.b, key_size));
        auto s = make_tracked<State>();
        s->keys.reserve(list.size());
        size_t primary_at = list.size();
        for (const auto& e : list.elements()) {
            const auto id = encoding::detail::number_int(e["id"]);
            const auto created = encoding::detail::number_int(e["created"]);
            const auto sealed_text = encoding::detail::string_of(e["sealed"]);
            if (!id || *id < 0 || *id > int64_t(UINT32_MAX) || !created || !sealed_text) {
                return bad();
            }
            auto sealed = encoding::base64::raw_url.decode(*sealed_text);
            if (!sealed || sealed->size() != xnonce + key_size + tag) {
                return bad();
            }
            const auto* p = reinterpret_cast<const unsigned char*>(sealed->data());
            unsigned char ad[4];
            store32(ad, uint32_t(*id));
            DataKey key;
            if (!a.open_to(view_mut(key.b, key_size), view(p, xnonce), view(p + xnonce, key_size + tag), view(ad, 4))) {
                return unexpected<error>(fail(errc::authentication, "sgcl::crypto::sealer::import_keys: a key does not open under the wrapping key"));
            }
            if (!s->add(key.b, *created) || s->keys.back().id != uint32_t(*id)) {
                return bad();   // two keys of one id, or an id not the key's
            }
            if (uint32_t(*id) == uint32_t(*primary)) {
                primary_at = s->keys.size() - 1;
            }
        }
        if (primary_at == list.size()) {
            return bad();
        }
        std::swap(s->keys[0], s->keys[primary_at]);
        if (primary_at > 1) {   // the others in their order: the swapped one back after the primary
            std::rotate(s->keys.begin() + 1, s->keys.begin() + long(primary_at), s->keys.begin() + long(primary_at) + 1);
        }
        return sealer(std::move(s));
    }

    // The keyring's item: 1 || count (4) || per key id (4), created (8), key (32)
    expected<void, error> sealer::to_keyring(string_view service, string_view account) const {
        detail::KeyUse<State> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            return unexpected<error>(closed_error("to_keyring"));
        }
        const size_t n = _s->keys.size();
        secret_bytes blob(1 + 4 + n * (4 + 8 + key_size));
        auto* p = reinterpret_cast<unsigned char*>(blob.as_span().data());
        p[0] = 1;
        store32(p + 1, uint32_t(n));
        p += 5;
        for (const auto& k : _s->keys) {
            store32(p, k.id);
            store64(p + 4, uint64_t(k.created_ms));
            std::memcpy(p + 12, k.key, key_size);
            p += 4 + 8 + key_size;
        }
        return keyring::set(service, account, blob.as_span());
    }

    expected<sealer, error> sealer::from_keyring(string_view service, string_view account) {
        auto item = keyring::get(service, account);
        if (!item) {
            if (item.error().code() != errc::not_found) {
                return unexpected<error>(item.error());
            }
            auto made = generate();
            if (auto w = made.to_keyring(service, account); !w) {
                return unexpected<error>(w.error());
            }
            return made;
        }
        const auto* p = reinterpret_cast<const unsigned char*>(item->as_span().data());
        const size_t size = item->size();
        auto bad = [] {
            return unexpected<error>(fail(errc::malformed, "sgcl::crypto::sealer::from_keyring: the keyring's item is not a key set"));
        };
        if (size < 5 || p[0] != 1) {
            return bad();
        }
        const size_t n = load32(p + 1);
        if (n == 0 || n > max_keys || size != 5 + n * (4 + 8 + key_size)) {
            return bad();
        }
        auto s = make_tracked<State>();
        s->keys.reserve(n);
        p += 5;
        for (size_t i = 0; i < n; ++i, p += 4 + 8 + key_size) {
            if (!s->add(p + 12, int64_t(load64(p + 4))) || s->keys.back().id != load32(p)) {
                return bad();
            }
        }
        return sealer(std::move(s));
    }
}
