//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenPGP's framing, armor, hashing, key material and signatures (pgp.h),
// written from RFC 9580.
#include <src/crypto/openpgp/pgp.h>
#include <src/crypto/detail/ct_text.h>
#include <src/crypto/detail/secret_digest.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha3.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/encoding/base64.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace sgcl::inline v1::crypto::openpgp::detail {
    namespace {
        error malformed(const char* what, size_t at = 0) {
            return error(errc::malformed, uint64_t(at), string(std::string("OpenPGP: ") + what));
        }

        error unsupported(const std::string& what) {
            return error(errc::unsupported, string("OpenPGP: " + what));
        }

        span<const byte> view(const U8* p, size_t n) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(p), n);
        }
    }

    size_t native_public_size(U8 a) noexcept {
        switch (a) {
            case algo::x25519:
            case algo::ed25519: return 32;
            case algo::x448: return 56;
            case algo::ed448: return 57;
            default: return 0;
        }
    }

    size_t native_secret_size(U8 a) noexcept {
        return native_public_size(a);
    }

    size_t digest_size_of(U8 h) noexcept {
        switch (h) {
            case hash::sha1: return 20;
            case hash::sha224: return 28;
            case hash::sha256:
            case hash::sha3_256: return 32;
            case hash::sha384: return 48;
            case hash::sha512:
            case hash::sha3_512: return 64;
            default: return 0;
        }
    }

    size_t salt_size_of(U8 h) noexcept {
        switch (h) {
            case hash::sha224:
            case hash::sha256:
            case hash::sha3_256: return 16;
            case hash::sha384: return 24;
            case hash::sha512:
            case hash::sha3_512: return 32;
            default: return 0;
        }
    }

    size_t key_size_of(U8 c) noexcept {
        switch (c) {
            case cipher::aes128: return 16;
            case cipher::aes192: return 24;
            case cipher::aes256: return 32;
            default: return 0;
        }
    }

    size_t nonce_size_of(U8 m) noexcept {
        switch (m) {
            case aead::eax: return 16;
            case aead::ocb: return 15;
            case aead::gcm: return 12;
            default: return 0;
        }
    }

    // --- bytes -----------------------------------------------------------------------

    void Writer::mpi(const U8* p, size_t n) {
        while (n && *p == 0) {
            ++p;
            --n;
        }
        size_t bits = n ? 8 * (n - 1) : 0;
        if (n) {
            for (U8 top = p[0]; top; top >>= 1) {
                ++bits;
            }
        }
        put16(uint32_t(bits));
        put(p, n);
    }

    bool Reader::mpi(const U8*& data, size_t& size, bool strict) noexcept {
        const uint32_t bits = get16();
        size = (bits + 7) / 8;
        data = take(size);
        if (!data) {
            return false;
        }
        if (size == 0) {
            return true;
        }
        // the bits above the count zero (§3.2); strict: the top one of
        // the count set, so that the count is the value's bit length
        const unsigned top_bits = bits % 8 ? bits % 8 : 8;
        if (top_bits < 8 && (data[0] >> top_bits) != 0) {
            ok = false;
            return false;
        }
        if (strict && !(data[0] >> (top_bits - 1))) {
            ok = false;
            return false;
        }
        return true;
    }

    // --- packets ----------------------------------------------------------------------

    // §4.2.1.4: "Partial Body Lengths MUST NOT be used for any other packet types"
    bool may_be_partial(U8 t) noexcept {
        return t == tag::literal || t == tag::compressed || t == tag::sed || t == tag::seipd;
    }

    expected<std::vector<Packet>, error> packets_of(const U8* data, size_t size, size_t max) {
        std::vector<Packet> out;
        Reader r(data, size);
        while (!r.empty()) {
            Packet pk;
            pk.offset = r.at;
            const U8 h = r.get();
            if (!(h & 0x80)) {
                return unexpected<error>(malformed("a packet header without its top bit", pk.offset));
            }
            if (out.size() >= max) {
                return unexpected<error>(malformed("too many packets", pk.offset));
            }
            if ((h & 0x40 ? h & 0x3f : (h >> 2) & 0x0f) == 0) {
                return unexpected<error>(malformed("a packet of type 0 (§5: never used)", pk.offset));
            }
            if (h & 0x40) {   // OpenPGP format
                pk.tag = h & 0x3f;
                const U8 o1 = r.get();
                if (!r.ok) {
                    return unexpected<error>(malformed("a packet header cut short", pk.offset));
                }
                size_t len;
                if (o1 < 192) {
                    len = o1;
                } else if (o1 < 224) {
                    const U8 o2 = r.get();
                    len = (size_t(o1 - 192) << 8) + o2 + 192;
                } else if (o1 == 255) {
                    len = r.get32();
                } else {
                    // partial lengths: the parts joined, each declared
                    // length checked against what is left
                    if (!may_be_partial(pk.tag)) {
                        return unexpected<error>(malformed("a partial length on a packet that cannot have one", pk.offset));
                    }
                    size_t part = size_t(1) << (o1 & 0x1f);
                    if (part < 512) {
                        return unexpected<error>(malformed("a first partial length under 512 bytes", pk.offset));
                    }
                    // two walks over the parts: the first checks them and
                    // sums their sizes (each within the data), the second
                    // copies them into one block of that size: no growth,
                    // no copy of a copy, no room left unwritten (zeroed
                    // when let go, it would be touched for nothing)
                    auto joined = std::make_unique<secret_bytes>();
                    const Reader start = r;
                    const size_t first = part;
                    size_t total = 0;
                    for (int copy = 0; copy < 2; ++copy) {
                        if (copy) {
                            r = start;
                            part = first;
                            reserve(*joined, total);
                        }
                        for (;;) {
                            const U8* p = r.take(part);
                            if (!p) {
                                return unexpected<error>(malformed("a partial body longer than the data", pk.offset));
                            }
                            if (copy) {
                                append(*joined, p, part);
                            } else {
                                total += part;
                            }
                            const U8 o = r.get();
                            if (!r.ok) {
                                return unexpected<error>(malformed("a partial body without its last part", pk.offset));
                            }
                            if (o < 192) {
                                part = o;
                            } else if (o < 224) {
                                part = (size_t(o - 192) << 8) + r.get() + 192;
                            } else if (o == 255) {
                                part = r.get32();
                            } else {
                                part = size_t(1) << (o & 0x1f);
                                continue;
                            }
                            const U8* q = r.take(part);
                            if (!q) {
                                return unexpected<error>(malformed("a partial body longer than the data", pk.offset));
                            }
                            if (copy) {
                                append(*joined, q, part);
                            } else {
                                total += part;
                            }
                            break;
                        }
                    }
                    pk.body = ptr(*joined);
                    pk.size = joined->size();
                    pk.joined = std::move(joined);
                    out.push_back(std::move(pk));
                    continue;
                }
                if (!r.ok) {
                    return unexpected<error>(malformed("a packet header cut short", pk.offset));
                }
                pk.body = r.take(len);
                if (!pk.body) {
                    return unexpected<error>(malformed("a packet longer than the data", pk.offset));
                }
                pk.size = len;
            } else {   // legacy format
                pk.legacy = true;
                pk.tag = (h >> 2) & 0x0f;
                size_t len = 0;
                switch (h & 3) {
                    case 0: len = r.get(); break;
                    case 1: len = r.get16(); break;
                    case 2: len = r.get32(); break;
                    default:   // indeterminate: to the end
                        len = r.left();
                        // past what a definite length says only a data
                        // packet can be written again (in partial lengths):
                        // another, a key's or a user ID's, would be cut
                        // (DESIGN 1035)
                        if (len > max_definite && !may_be_partial(pk.tag)) {
                            return unexpected<error>(malformed("a packet of indeterminate length past 2^32 - 1 bytes, of a type no length can say", pk.offset));
                        }
                        break;
                }
                if (!r.ok) {
                    return unexpected<error>(malformed("a packet header cut short", pk.offset));
                }
                pk.body = r.take(len);
                if (!pk.body) {
                    return unexpected<error>(malformed("a packet longer than the data", pk.offset));
                }
                pk.size = len;
            }
            out.push_back(std::move(pk));
        }
        return out;
    }

    size_t header_to(U8 out[6], U8 t, size_t n) {
        // a length past the five-octet form would go out cut (DESIGN 1035):
        // a data packet takes partial lengths (data_packet_to), the others
        // are refused where they are made or read
        if (n > max_definite) [[unlikely]] {
            throw std::length_error("sgcl::crypto::openpgp: a packet of a type that cannot be partial longer than 2^32 - 1 bytes");
        }
        size_t h = 0;
        out[h++] = U8(0xc0 | t);
        if (n < 192) {
            out[h++] = U8(n);
        } else if (n < 8384) {
            out[h++] = U8(((n - 192) >> 8) + 192);
            out[h++] = U8(n - 192);
        } else {
            out[h++] = 255;
            for (int k = 3; k >= 0; --k) {
                out[h++] = U8(n >> (8 * k));
            }
        }
        return h;
    }

    void header(Bytes& out, U8 t, size_t n) {
        U8 head[6];
        const size_t h = header_to(head, t, n);
        out.insert(out.end(), head, head + h);
    }

    void packet(Bytes& out, U8 t, const Bytes& body) {
        header(out, t, body.size());
        out.insert(out.end(), body.begin(), body.end());
    }

    namespace {
        // the test hook of partial_above(): read once a packet
        constinit std::atomic<size_t> partial_threshold{max_definite};
    }

    size_t partial_above() noexcept {
        return partial_threshold.load(std::memory_order_relaxed);
    }

    void set_partial_above(size_t n) noexcept {
        partial_threshold.store(n < 512 ? 512 : n > max_definite ? max_definite : n, std::memory_order_relaxed);
    }

    size_t data_packet_size(size_t n, size_t above) noexcept {
        if (n <= above) {
            return header_size(n) + n;
        }
        const size_t part = std::bit_floor(above < (size_t(1) << 30) ? above : size_t(1) << 30);
        const size_t parts = (n - above + part - 1) / part;   // while more than `above` is left
        const size_t last = n - parts * part;
        return 1 + parts + (header_size(last) - 1) + n;
    }

    void data_packet(Bytes& out, U8 t, const U8* body, size_t n) {
        const size_t above = partial_above();
        out.reserve(out.size() + data_packet_size(n, above));
        auto put = [&](const U8* p, size_t k) { out.insert(out.end(), p, p + k); };
        data_packet_to(put, [&](size_t from, size_t k) { put(body + from, k); }, t, n, above);
    }

    void subpacket(Bytes& out, U8 type, const U8* data, size_t n, bool critical) {
        const size_t len = n + 1;
        Writer w{out};
        if (len < 192) {
            w.put(U8(len));
        } else if (len < 16320) {
            w.put(U8(((len - 192) >> 8) + 192));
            w.put(U8(len - 192));
        } else {
            w.put(255);
            w.put32(uint32_t(len));
        }
        w.put(U8(type | (critical ? 0x80 : 0)));
        w.put(data, n);
    }

    // --- armor --------------------------------------------------------------------------

    namespace {
        bool space(U8 c) noexcept {
            return c == ' ' || c == '\t' || c == '\r' || c == '\n';
        }

        // The line at i (without its end), i moved past it
        std::string_view line_at(const U8* d, size_t n, size_t& i) noexcept {
            const size_t start = i;
            while (i < n && d[i] != '\n') {
                ++i;
            }
            size_t end = i;
            if (i < n) {
                ++i;
            }
            while (end > start && (d[end - 1] == '\r' || d[end - 1] == ' ' || d[end - 1] == '\t')) {
                --end;
            }
            return std::string_view(reinterpret_cast<const char*>(d + start), end - start);
        }
    }

    bool armored(const U8* data, size_t size) noexcept {
        size_t i = 0;
        while (i < size && space(data[i])) {
            ++i;
        }
        static constexpr char begin[] = "-----BEGIN PGP ";
        return size - i >= sizeof begin - 1 && std::memcmp(data + i, begin, sizeof begin - 1) == 0;
    }

    namespace {
        // the armor of a secret key (§6.2), whose base64 is read and
        // written in constant time
        constexpr std::string_view secret_key_label = "PRIVATE KEY BLOCK";
    }

    expected<secret_bytes, error> dearmor(const U8* data, size_t size, std::string* label) {
        if (!armored(data, size)) {
            secret_bytes s(size);
            if (size) {
                sgcl::detail::copy_bytes(ptr(s), data, size);
            }
            return s;
        }
        size_t i = 0;
        std::string_view first;
        do {
            first = line_at(data, size, i);
        } while (first.empty() && i < size);
        // -----BEGIN PGP <label>----- (the white space before it skipped, as
        // armored() skips it)
        while (!first.empty() && (first.front() == ' ' || first.front() == '\t')) {
            first.remove_prefix(1);
        }
        if (first.size() < 20 || first.substr(first.size() - 5) != "-----") {
            return unexpected<error>(malformed("an armor line that is not one"));
        }
        const std::string_view lab = first.substr(15, first.size() - 20);
        if (label) {
            *label = std::string(lab);
        }
        // the tail line: the header line with END for BEGIN (RFC 9580 6.2),
        // its label the same; a line that starts as one and is not it (cut,
        // another label, without its dashes) is no end line
        const auto tail = [lab](std::string_view l) noexcept {
            return l.size() == lab.size() + 18 && l.starts_with("-----END PGP ") && l.substr(13, lab.size()) == lab && l.ends_with("-----");
        };
        // the headers, to an empty line
        for (;;) {
            if (i >= size) {
                return unexpected<error>(malformed("armor without its data"));
            }
            const size_t at = i;
            auto l = line_at(data, size, i);
            if (l.empty()) {
                break;
            }
            if (l.find(": ") == std::string_view::npos) {
                i = at;   // no header and no empty line: the data starts here (tolerated)
                break;
            }
        }
        // the base64, to the CRC or the end line
        const size_t body = i;
        size_t body_end = i;
        bool ended = false;
        while (i < size) {
            const size_t at = i;
            auto l = line_at(data, size, i);
            if (l.starts_with("-----END PGP ")) {
                body_end = at;
                ended = tail(l);
                break;
            }
            if (l.size() == 5 && l[0] == '=') {   // the CRC24: not checked (§6.1)
                body_end = at;
                ended = tail(line_at(data, size, i));
                break;
            }
        }
        if (!ended) {
            return unexpected<error>(malformed("armor without its end line"));
        }
        // the base64 with every white space dropped (§6: MUST be ignored)
        secret_bytes chars(body_end - body);
        size_t kept = 0;
        for (size_t j = body; j < body_end; ++j) {
            if (!space(data[j])) {
                ptr(chars)[kept++] = data[j];
            }
        }
        const auto& codec = encoding::base64::standard.lenient();
        secret_bytes out(codec.max_decoded_size(kept));
        const char* text = reinterpret_cast<const char*>(ptr(chars));
        if (lab == secret_key_label) {
            // a secret key's packets: in constant time, no table a
            // character indexes (ct_text.h; DESIGN 1484), what the codec
            // reads
            size_t n = 0;
            if (!crypto::detail::ct_text::base64_decode_lenient(text, kept, ptr(out), &n)) {
                return unexpected<error>(malformed("armor whose data is not base64", body));
            }
            out.resize(n);
            return out;
        }
        // rules-lint: ok K6: armor of public data; a secret key's armor takes ct_text above
        auto n = codec.decode_to(span<byte>(reinterpret_cast<byte*>(ptr(out)), out.size()), string_view(text, kept));
        if (!n) {
            return unexpected<error>(malformed("armor whose data is not base64", body));
        }
        out.resize(*n);
        return out;
    }

    namespace {
        constexpr std::string_view begin_line = "-----BEGIN PGP ";
        constexpr std::string_view end_line = "-----END PGP ";
        constexpr std::string_view begin_close = "-----\n\n";
        constexpr std::string_view end_close = "-----\n";

        char* put(char* at, std::string_view s) noexcept {
            sgcl::detail::copy_bytes(at, s.data(), s.size());
            return at + s.size();
        }
    }

    size_t armored_size(std::string_view label, size_t size) noexcept {
        const size_t b64 = encoding::base64::standard.encoded_size(size);
        return begin_line.size() + label.size() + begin_close.size() + b64 + (b64 + 63) / 64 + end_line.size() + label.size() +
               end_close.size();
    }

    void armor_to(char* out, std::string_view label, const U8* data, size_t size) {
        const auto& codec = encoding::base64::standard;
        const size_t b64 = codec.encoded_size(size);
        const size_t lines = (b64 + 63) / 64;
        char* const body = put(put(put(out, begin_line), label), begin_close);
        // the base64 at body + lines (where it ends where the last line's
        // newline will be), then line i moved to body + 65 i: never past
        // where line i + 1 still lies (65 i + 64 <= lines + 64 (i + 1))
        char* const encoded = body + lines;
        if (label == secret_key_label) {
            crypto::detail::ct_text::base64_encode(data, size, encoded);   // a secret key's: in constant time (DESIGN 1484)
        } else {
            codec.encode_to(span<char>(encoded, b64), view(data, size));
        }
        for (size_t i = 0; i < lines; ++i) {
            const size_t n = std::min<size_t>(64, b64 - 64 * i);
            sgcl::detail::move_bytes(body + 65 * i, encoded + 64 * i, n);
            body[65 * i + n] = '\n';
        }
        put(put(put(body + b64 + lines, end_line), label), end_close);
    }

    std::string armor(std::string_view label, const U8* data, size_t size) {
        std::string out(armored_size(label, size), '\0');
        armor_to(out.data(), label, data, size);
        return out;
    }

    // --- hashing ---------------------------------------------------------------------------

    Hasher::Hasher(U8 id) noexcept
    : _id(0) {
        switch (id) {
            case hash::sha1: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha1>); break;
            case hash::sha224: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha224>); break;
            case hash::sha256: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha256>); break;
            case hash::sha384: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha384>); break;
            case hash::sha512: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha512>); break;
            case hash::sha3_256: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha3_256>); break;
            case hash::sha3_512: ::new (static_cast<void*>(&_s.h)) Any(std::in_place_type<sha3_512>); break;
            default: return;
        }
        _id = id;
    }

    Hasher::~Hasher() {
        if (_id) {
            _s.h.~Any();
        }
        crypto::detail::secure_zero(&_s, sizeof _s);
    }

    Hasher::Hasher(const Hasher& o) noexcept
    : _id(o._id) {
        if (_id) {
            ::new (static_cast<void*>(&_s.h)) Any(o._s.h);
        }
    }

    uint64_t& hashed_bytes() noexcept {
        thread_local uint64_t n = 0;
        return n;
    }

    uint64_t& public_key_checks() noexcept {
        thread_local uint64_t n = 0;
        return n;
    }

    void Hasher::update(const U8* p, size_t n) {
        hashed_bytes() += n;
        if (_id && n) {
            std::visit([&](auto& h) { h.update(view(p, n)); }, _s.h);
        }
    }

    void Hasher::finish(U8* out) {
        if (!_id) {
            return;
        }
        // the digest may be a key (an iterated S2K's, an ECDH KEK): finished
        // in a copy that is zeroed, straight into out (DESIGN 1484)
        std::visit([&](const auto& h) {
            crypto::detail::digest_secret(h, out);
        }, _s.h);
    }

    // --- key material -----------------------------------------------------------------------

    namespace {
        // The OIDs of the curves (§9.2), their DER content bytes
        constexpr U8 oid_p256[] = {0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07};
        constexpr U8 oid_p384[] = {0x2b, 0x81, 0x04, 0x00, 0x22};
        constexpr U8 oid_p521[] = {0x2b, 0x81, 0x04, 0x00, 0x23};
        constexpr U8 oid_ed25519_legacy[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0xda, 0x47, 0x0f, 0x01};
        constexpr U8 oid_curve25519_legacy[] = {0x2b, 0x06, 0x01, 0x04, 0x01, 0x97, 0x55, 0x01, 0x05, 0x01};

        template<size_t N>
        bool oid_is(const U8* p, size_t n, const U8 (&o)[N]) noexcept {
            return n == N && std::memcmp(p, o, N) == 0;
        }

        size_t curve_size(Curve c) noexcept {
            switch (c) {
                case Curve::p256: return 32;
                case Curve::p384: return 48;
                case Curve::p521: return 66;
                case Curve::ed25519_legacy:
                case Curve::curve25519_legacy: return 32;
                default: return 0;
            }
        }

        void fingerprint_of(PublicKey& k) {
            if (k.version == 6) {
                Hasher h(hash::sha256);
                U8 head[5] = {0x9b, U8(k.body.size() >> 24), U8(k.body.size() >> 16), U8(k.body.size() >> 8), U8(k.body.size())};
                h.update(head, 5);
                h.update(k.body);
                k.fingerprint.resize(32);
                h.finish(k.fingerprint.data());
            } else {
                Hasher h(hash::sha1);
                U8 head[3] = {0x99, U8(k.body.size() >> 8), U8(k.body.size())};
                h.update(head, 3);
                h.update(k.body);
                k.fingerprint.resize(20);
                h.finish(k.fingerprint.data());
            }
        }
    }

    std::array<U8, 8> PublicKey::key_id() const noexcept {
        std::array<U8, 8> id{};
        if (fingerprint.size() == 32) {
            std::memcpy(id.data(), fingerprint.data(), 8);
        } else if (fingerprint.size() == 20) {
            std::memcpy(id.data(), fingerprint.data() + 12, 8);
        }
        return id;
    }

    bool PublicKey::can_sign() const noexcept {
        return algorithm == algo::ed25519 || algorithm == algo::ed448 || algorithm == algo::eddsa_legacy || algorithm == algo::ecdsa
            || algorithm == algo::rsa || algorithm == algo::rsa_s;
    }

    bool PublicKey::can_encrypt() const noexcept {
        return algorithm == algo::x25519 || algorithm == algo::x448 || algorithm == algo::ecdh || algorithm == algo::rsa || algorithm == algo::rsa_e;
    }

    expected<PublicKey, error> public_key_of(const U8* body, size_t size) {
        Reader r(body, size);
        PublicKey k;
        k.version = r.get();
        if (r.ok && k.version != 6 && k.version != 4) {
            return unexpected<error>(unsupported("a key of version " + std::to_string(k.version) + " (only 6, and 4 to read)"));
        }
        k.created = r.get32();
        k.algorithm = r.get();
        size_t material_end_limit = size;
        if (k.version == 6) {
            const uint32_t count = r.get32();
            if (!r.ok || count > r.left()) {
                return unexpected<error>(malformed("a key's material longer than its packet"));
            }
            material_end_limit = r.at + count;
        }
        if (!r.ok) {
            return unexpected<error>(malformed("a key packet cut short"));
        }
        const size_t start = r.at;
        switch (k.algorithm) {
            case algo::x25519:
            case algo::x448:
            case algo::ed25519:
            case algo::ed448: {
                const size_t n = native_public_size(k.algorithm);
                const U8* p = r.take(n);
                if (!p) {
                    return unexpected<error>(malformed("a key's material cut short"));
                }
                k.native_at = {uint32_t(p - body), uint32_t(n)};
                break;
            }
            case algo::rsa:
            case algo::rsa_e:
            case algo::rsa_s: {
                const U8 *n, *e;
                size_t nn, en;
                if (!r.mpi(n, nn, k.version == 6) || !r.mpi(e, en, k.version == 6)) {
                    return unexpected<error>(malformed("an RSA key cut short, or its MPIs malformed"));
                }
                while (nn && *n == 0) {   // a v4 MPI's zero bytes in front
                    ++n;
                    --nn;
                }
                if (nn > 8192 / 8) {
                    return unexpected<error>(unsupported("an RSA key above 8192 bits"));
                }
                k.n_at = {uint32_t(n - body), uint32_t(nn)};
                k.e_at = {uint32_t(e - body), uint32_t(en)};
                break;
            }
            case algo::ecdsa:
            case algo::ecdh:
            case algo::eddsa_legacy: {
                const U8 olen = r.get();
                const U8* oid = r.take(olen);
                const U8* pt;
                size_t pn;
                if (!oid || olen == 0 || olen == 0xff || !r.mpi(pt, pn, k.version == 6)) {
                    return unexpected<error>(malformed("an EC key cut short"));
                }
                k.oid_at = {uint32_t(oid - body), uint32_t(olen)};
                if (oid_is(oid, olen, oid_p256)) {
                    k.curve = Curve::p256;
                } else if (oid_is(oid, olen, oid_p384)) {
                    k.curve = Curve::p384;
                } else if (oid_is(oid, olen, oid_p521)) {
                    k.curve = Curve::p521;
                } else if (oid_is(oid, olen, oid_ed25519_legacy) && k.algorithm == algo::eddsa_legacy) {
                    k.curve = Curve::ed25519_legacy;
                } else if (oid_is(oid, olen, oid_curve25519_legacy) && k.algorithm == algo::ecdh) {
                    k.curve = Curve::curve25519_legacy;
                } else {
                    return unexpected<error>(unsupported("an EC key of a curve the module does not read"));
                }
                if (k.algorithm == algo::eddsa_legacy && k.curve != Curve::ed25519_legacy) {
                    return unexpected<error>(unsupported("EdDSALegacy on another curve than Ed25519"));
                }
                if (k.version == 6 && (k.curve == Curve::ed25519_legacy || k.curve == Curve::curve25519_legacy)) {
                    return unexpected<error>(malformed("a v6 key of a legacy curve (§5.5.5.5)"));
                }
                if (k.curve == Curve::ed25519_legacy || k.curve == Curve::curve25519_legacy) {
                    if (pn != 33 || pt[0] != 0x40) {
                        return unexpected<error>(malformed("a Curve25519 point that is not 0x40 and 32 bytes"));
                    }
                    k.native_at = {uint32_t(pt + 1 - body), 32};
                } else {
                    const size_t cs = curve_size(k.curve);
                    if (pn != 1 + 2 * cs || pt[0] != 0x04) {
                        return unexpected<error>(malformed("an EC point that is not uncompressed"));
                    }
                    k.native_at = {uint32_t(pt - body), uint32_t(pn)};
                }
                if (k.algorithm == algo::ecdh) {
                    const U8 klen = r.get();
                    const U8* kdf = r.take(klen);
                    if (!kdf || klen != 3 || kdf[0] != 1) {
                        return unexpected<error>(malformed("ECDH KDF parameters that are not version 1"));
                    }
                    k.kdf_hash = kdf[1];
                    k.kdf_cipher = kdf[2];
                    if (digest_size_of(k.kdf_hash) < 32 || key_size_of(k.kdf_cipher) == 0) {
                        return unexpected<error>(unsupported("ECDH with a KDF hash or a cipher the module does not use"));
                    }
                }
                break;
            }
            default:
                return unexpected<error>(unsupported("a key of algorithm " + std::to_string(k.algorithm)));
        }
        if (k.version == 6 && r.at != material_end_limit) {
            return unexpected<error>(malformed("a v6 key whose material is not its declared length"));
        }
        (void)start;
        k.material_end = r.at;
        k.body.assign(body, body + r.at);
        fingerprint_of(k);
        return k;
    }

    void hash_key(Hasher& h, const PublicKey& k) {
        const size_t n = k.body.size();
        if (k.version == 6) {
            U8 head[5] = {0x9b, U8(n >> 24), U8(n >> 16), U8(n >> 8), U8(n)};
            h.update(head, 5);
        } else {
            U8 head[3] = {0x99, U8(n >> 8), U8(n)};
            h.update(head, 3);
        }
        h.update(k.body);
    }

    // --- signatures ------------------------------------------------------------------------

    namespace {
        // The subpackets of an area into s (hashed: whether they count)
        bool read_subpackets(Signature& s, const U8* p, size_t n, bool hashed) {
            Reader r(p, n);
            while (!r.empty()) {
                const U8 o1 = r.get();
                size_t len;
                if (o1 < 192) {
                    len = o1;
                } else if (o1 < 255) {
                    len = (size_t(o1 - 192) << 8) + r.get() + 192;
                } else {
                    len = r.get32();
                }
                if (!r.ok || len == 0 || len > r.left()) {
                    return false;
                }
                const U8* d = r.take(len);
                const U8 type = d[0] & 0x7f;
                const bool critical = d[0] & 0x80;
                const U8* v = d + 1;
                const size_t vn = len - 1;
                auto be32 = [&] {
                    return uint32_t(v[0]) << 24 | uint32_t(v[1]) << 16 | uint32_t(v[2]) << 8 | v[3];
                };
                bool known = true;
                switch (type) {
                    case sub::created:
                        if (vn != 4) {
                            return false;
                        }
                        if (hashed) {
                            s.created = be32();
                            s.has_created = true;
                        }
                        break;
                    case sub::sig_expires:
                        if (vn != 4) {
                            return false;
                        }
                        if (hashed) {
                            s.expires = be32();
                        }
                        break;
                    case sub::key_expires:
                        if (vn != 4) {
                            return false;
                        }
                        if (hashed) {
                            s.key_expires = be32();
                            s.has_key_expires = true;
                        }
                        break;
                    case sub::key_flags:
                        if (hashed && vn >= 1) {
                            s.key_flags = v[0];
                            s.has_key_flags = true;
                        }
                        break;
                    case sub::primary_uid:
                        if (hashed && vn >= 1) {
                            s.primary_uid = v[0] != 0;
                        }
                        break;
                    case sub::features:
                        if (hashed && vn >= 1) {
                            s.features = v[0];
                        }
                        break;
                    case sub::issuer_id:
                        if (vn != 8) {
                            return false;
                        }
                        std::memcpy(s.issuer_id.data(), v, 8);
                        s.has_issuer_id = true;
                        break;
                    case sub::issuer_fp:
                        if (vn != 33 && vn != 21) {
                            return false;
                        }
                        // the version the fingerprint's length says, and
                        // the signature's (§5.2.3.35: else malformed)
                        if (v[0] != (vn == 33 ? 6 : 4) || v[0] != s.version) {
                            s.malformed = true;
                        }
                        if (s.issuer_fp.empty() || hashed) {
                            s.issuer_fp.assign(v + 1, v + vn);
                            s.hashed_issuer = hashed;
                        }
                        break;
                    case sub::revocation_reason:
                        if (hashed && vn >= 1) {
                            s.revocation_code = v[0];
                            s.has_revocation_reason = true;
                        }
                        break;
                    case sub::embedded:
                        if (s.embedded.empty()) {
                            s.embedded.assign(v, v + vn);
                        }
                        break;
                    case sub::exportable:
                    case sub::trust:
                    case sub::revocable:
                    case sub::pref_symmetric:
                    case sub::revocation_key:
                    case sub::notation:
                    case sub::pref_hash:
                    case sub::pref_compression:
                    case sub::server_prefs:
                    case sub::pref_server:
                    case sub::policy:
                    case sub::signer_uid:
                    case sub::target:
                    case sub::recipient_fp:
                    case sub::pref_aead:
                        break;
                    default:
                        known = false;
                        break;
                }
                // a critical subpacket the module does not know (and the
                // critical ones whose meaning it does not apply: regular
                // expressions, notations): the signature is not valid (§5.2.3.7)
                if (critical && (!known || type == sub::regex || type == sub::notation)) {
                    s.unknown_critical = true;
                }
            }
            return true;
        }
    }

    expected<Signature, error> signature_of(const U8* body, size_t size) {
        Reader r(body, size);
        Signature s;
        s.raw.assign(body, body + size);
        s.version = r.get();
        if (r.ok && s.version != 6 && s.version != 4) {
            return unexpected<error>(unsupported("a signature of version " + std::to_string(s.version)));
        }
        s.type = r.get();
        s.algorithm = r.get();
        s.hash = r.get();
        const size_t hashed_len = s.version == 6 ? r.get32() : r.get16();
        if (!r.ok || hashed_len > r.left() || hashed_len > 65536) {
            return unexpected<error>(malformed("a signature's hashed area longer than its packet"));
        }
        const U8* hashed = r.take(hashed_len);
        s.hashed.assign(body, body + r.at);
        if (!read_subpackets(s, hashed, hashed_len, true)) {
            return unexpected<error>(malformed("a signature's hashed subpackets"));
        }
        const size_t unhashed_len = s.version == 6 ? r.get32() : r.get16();
        if (!r.ok || unhashed_len > r.left() || unhashed_len > 65536) {
            return unexpected<error>(malformed("a signature's unhashed area longer than its packet"));
        }
        const U8* unhashed = r.take(unhashed_len);
        if (!read_subpackets(s, unhashed, unhashed_len, false)) {
            return unexpected<error>(malformed("a signature's unhashed subpackets"));
        }
        const U8* left = r.take(2);
        if (!left) {
            return unexpected<error>(malformed("a signature cut short"));
        }
        s.left16[0] = left[0];
        s.left16[1] = left[1];
        if (s.version == 6) {
            const U8 sl = r.get();
            const U8* salt = r.take(sl);
            if (!salt) {
                return unexpected<error>(malformed("a signature's salt cut short"));
            }
            s.salt.assign(salt, salt + sl);
        }
        switch (s.algorithm) {
            case algo::ed25519:
            case algo::ed448: {
                const size_t n = s.algorithm == algo::ed25519 ? 64 : 114;
                const U8* m = r.take(n);
                if (!m) {
                    return unexpected<error>(malformed("a signature's material cut short"));
                }
                s.material.assign(m, m + n);
                break;
            }
            case algo::rsa:
            case algo::rsa_s: {
                const U8* m;
                size_t mn;
                if (!r.mpi(m, mn, s.version == 6)) {
                    return unexpected<error>(malformed("an RSA signature cut short, or its MPI malformed"));
                }
                s.material.assign(m, m + mn);
                break;
            }
            case algo::ecdsa:
            case algo::eddsa_legacy: {
                const U8 *a, *b;
                size_t an, bn;
                if (!r.mpi(a, an, s.version == 6) || !r.mpi(b, bn, s.version == 6)) {
                    return unexpected<error>(malformed("an EC signature cut short, or its MPIs malformed"));
                }
                s.r.assign(a, a + an);
                s.s.assign(b, b + bn);
                // EdDSALegacy never in a v6 signature (§5.2.3.3.1)
                if (s.algorithm == algo::eddsa_legacy && s.version == 6) {
                    s.malformed = true;
                }
                break;
            }
            default:
                return unexpected<error>(unsupported("a signature of algorithm " + std::to_string(s.algorithm)));
        }
        if (!r.empty()) {
            return unexpected<error>(malformed("data after a signature's material"));
        }
        // §5.2.3.35: with a v4 issuer fingerprint, an issuer key ID its low 64 bits
        if (s.has_issuer_id && s.issuer_fp.size() == 20 && std::memcmp(s.issuer_fp.data() + 12, s.issuer_id.data(), 8) != 0) {
            s.malformed = true;
        }
        return s;
    }

    void Revocation::add(const Signature& s) noexcept {
        // superseded (1) or retired (3): what was signed before stands;
        // anything else, or no reason, revokes everything (§5.2.3.31)
        const bool soft_one = s.has_revocation_reason && (s.revocation_code == 1 || s.revocation_code == 3);
        if (!revoked) {
            revoked = true;
            soft = soft_one;
            at = s.created;
        } else if (!soft_one) {
            soft = false;
        } else if (soft && s.created < at) {
            at = s.created;
        }
    }

    void hash_trailer(Hasher& h, const Signature& s) {
        h.update(s.hashed);
        const size_t n = s.hashed.size();
        U8 t[6] = {s.version, 0xff, U8(n >> 24), U8(n >> 16), U8(n >> 8), U8(n)};
        h.update(t, 6);
    }

    namespace {
        // A big-endian number left-padded to n bytes into out; false when it is longer
        bool padded(const Bytes& v, size_t n, U8* out) noexcept {
            size_t skip = 0;
            while (skip < v.size() && v[skip] == 0) {
                ++skip;
            }
            const size_t len = v.size() - skip;
            if (len > n) {
                return false;
            }
            sgcl::detail::fill_bytes(out, 0, n - len);
            if (len) {
                sgcl::detail::copy_bytes(out + n - len, v.data() + skip, len);
            }
            return true;
        }

        hash_id hash_id_of(U8 h) noexcept {
            switch (h) {
                case hash::sha224: return hash_id::sha224;
                case hash::sha256: return hash_id::sha256;
                case hash::sha384: return hash_id::sha384;
                case hash::sha512: return hash_id::sha512;
                case hash::sha3_256: return hash_id::sha3_256;
                case hash::sha3_512: return hash_id::sha3_512;
                default: return hash_id::sha1;
            }
        }
    }

    bool verify_digest(const PublicKey& k, const Signature& s, const U8* digest, size_t n) {
        ++public_key_checks();
        if (s.algorithm != k.algorithm && !(k.algorithm == algo::rsa && s.algorithm == algo::rsa_s)
            && !(k.algorithm == algo::rsa_s && s.algorithm == algo::rsa)) {
            return false;
        }
        // the digest at least as strong as the curve (§5.2.3.3 / §9.2)
        if (digest_size_of(s.hash) < 32 || s.hash == hash::sha1) {
            return false;
        }
        if (digest[0] != s.left16[0] || digest[1] != s.left16[1]) {
            return false;
        }
        const auto msg = view(digest, n);
        switch (k.algorithm) {
            case algo::ed25519: {
                auto p = ed25519::public_key::from_bytes(view(k.native().data(), 32));
                return p && p->verify(msg, view(s.material.data(), s.material.size()));
            }
            case algo::ed448: {
                if (digest_size_of(s.hash) < 64) {
                    return false;
                }
                auto p = ed448::public_key::from_bytes(view(k.native().data(), 57));
                return p && p->verify(msg, view(s.material.data(), s.material.size()));
            }
            case algo::eddsa_legacy: {
                U8 sig[64];
                if (!padded(s.r, 32, sig) || !padded(s.s, 32, sig + 32)) {
                    return false;
                }
                auto p = ed25519::public_key::from_bytes(view(k.native().data(), 32));
                return p && p->verify(msg, view(sig, 64));
            }
            case algo::ecdsa: {
                const size_t cs = curve_size(k.curve);
                // a digest at least the curve's size; P-521: 512 bits (§5.2.3.2)
                if (digest_size_of(s.hash) < (k.curve == Curve::p521 ? 64 : cs)) {
                    return false;
                }
                U8 sig[2 * 66];
                if (!padded(s.r, cs, sig) || !padded(s.s, cs, sig + cs)) {
                    return false;
                }
                const auto pt = view(k.native().data(), k.native().size());
                const auto rs = view(sig, 2 * cs);
                switch (k.curve) {
                    case Curve::p256: {
                        auto p = p256::public_key::from_bytes(pt);
                        return p && p->verify_digest_raw(msg, rs);
                    }
                    case Curve::p384: {
                        auto p = p384::public_key::from_bytes(pt);
                        return p && p->verify_digest_raw(msg, rs);
                    }
                    case Curve::p521: {
                        auto p = p521::public_key::from_bytes(pt);
                        return p && p->verify_digest_raw(msg, rs);
                    }
                    default: return false;
                }
            }
            case algo::rsa:
            case algo::rsa_s: {
                if (k.n().size() < 256 || (k.n().size() == 256 && k.n()[0] < 0x80)) {   // under 2048 bits (§12.4); n has no zero byte in front
                    return false;
                }
                uint64_t e = 0;
                if (k.e().size() > 8) {
                    return false;
                }
                for (U8 b : k.e()) {
                    e = e << 8 | b;
                }
                auto p = rsa::public_key::from_modulus(view(k.n().data(), k.n().size()), e);
                if (!p) {
                    return false;
                }
                // the signature padded to the modulus's length (§5.2.3.1: an
                // MPI, its leading zeros dropped)
                std::vector<U8> sig(k.n().size());
                if (!padded(s.material, k.n().size(), sig.data())) {
                    return false;
                }
                return p->verify_digest(hash_id_of(s.hash), msg, view(sig.data(), sig.size()));
            }
            default: return false;
        }
    }
}
