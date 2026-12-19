//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenDocument encryption: the per-entry form of ODF 1.3 and 1.4 Part 2
// (3.4, 4.4-4.16: each entry deflated, then encrypted, stored; the
// manifest names the start key, the key derivation, the cipher and a
// checksum of the first 1024 bytes), read and written; and the form
// LibreOffice writes since 24.8 in its "1.4 extended" mode, which ODF 1.4's
// text does not define: the whole package deflated and encrypted as one
// entry "encrypted-package" (AES-256-GCM, the IV also before the data as
// XML Encryption 1.1 delivers it; Argon2id under LibreOffice's own URN and
// loext attributes), read and written. Blowfish (the legacy form) and PGP
// keys are refused
#include <sgcl/compress/error.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>
#include <src/office/detail/odf_package.h>
#include <src/office/detail/opc.h>
#include <src/office/detail/sheet_text.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>
#include <src/compress/zip_state.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        constexpr std::string_view ManifestNs = "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0";
        constexpr std::string_view LoextNs = "urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0";
        constexpr std::string_view Argon2Urn = "urn:org:documentfoundation:names:experimental:office:manifest:argon2id";
        constexpr std::string_view WholeEntry = "encrypted-package";
        constexpr const char* Manifest = "META-INF/manifest.xml";


        error corrupt(std::string_view part, std::string_view words) {
            return make_error(error::reason::corrupt, part, {}, words);
        }

        error unsupported(std::string_view part, std::string_view words) {
            return make_error(error::reason::unsupported_encryption, part, {}, words);
        }

        SGCL_INLINE_HOT span<const byte> bytes_of(const void* p, size_t n) noexcept {
            return span<const byte>(static_cast<const byte*>(p), n);
        }

        bool decode64(std::string_view text, std::vector<uint8_t>& out) {
            out.resize(encoding::base64::standard.max_decoded_size(text.size()));
            auto n = encoding::base64::standard.decode_to(span<byte>(reinterpret_cast<byte*>(out.data()), out.size()), string_view(text.data(), text.size()));
            if (!n) {
                return false;
            }
            out.resize(*n);
            return true;
        }

        bool number(std::string_view text, uint64_t& v) noexcept {
            if (text.empty() || text.size() > 19) {
                return false;
            }
            uint64_t x = 0;
            for (char c : text) {
                if (c < '0' || c > '9') {
                    return false;
                }
                x = x * 10 + uint64_t(c - '0');
            }
            v = x;
            return true;
        }

        std::string base64_of(const void* p, size_t n) {
            return std::string(encoding::base64::standard.encode(bytes_of(p, n)).as_string_view());
        }

        // The cipher of an algorithm's IRI (4.16.1; XML Encryption 1.0 5.2 and 1.1 5.2.2)
        struct Cipher {
            size_t key = 0;
            bool gcm = false;
        };

        bool cipher_of(std::string_view iri, Cipher& c) noexcept {
            if (iri == "http://www.w3.org/2001/04/xmlenc#aes256-cbc") {
                c = {32, false};
            } else if (iri == "http://www.w3.org/2001/04/xmlenc#aes192-cbc") {
                c = {24, false};
            } else if (iri == "http://www.w3.org/2001/04/xmlenc#aes128-cbc") {
                c = {16, false};
            } else if (iri == "http://www.w3.org/2009/xmlenc11#aes256-gcm") {
                c = {32, true};
            } else if (iri == "http://www.w3.org/2009/xmlenc11#aes192-gcm") {
                c = {24, true};
            } else if (iri == "http://www.w3.org/2009/xmlenc11#aes128-gcm") {
                c = {16, true};
            } else {
                return false;
            }
            return true;
        }

        bool is_blowfish(std::string_view iri) noexcept {
            return iri == "Blowfish CFB" || iri == "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#blowfish";
        }

        bool is_pbkdf2(std::string_view name) noexcept {
            return name == "PBKDF2" || name == "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#pbkdf2";
        }

        // The start key's digest (4.16.6): 1 SHA-1, 2 SHA-256, 3 SHA-512; 0 none read
        int start_key_of(std::string_view name) noexcept {
            if (name == "SHA1" || name == "http://www.w3.org/2000/09/xmldsig#sha1") {
                return 1;
            }
            if (name == "http://www.w3.org/2000/09/xmldsig#sha256" || name == "http://www.w3.org/2001/04/xmlenc#sha256") {
                return 2;
            }
            if (name == "http://www.w3.org/2001/04/xmlenc#sha512") {
                return 3;
            }
            return 0;
        }

        crypto::secret_bytes start_key(int kind, const crypto::secret_bytes& password, size_t size) {
            crypto::secret_bytes out(size);
            auto put = [&](const auto& d) {
                sgcl::detail::copy_bytes(out.as_span().data(), d.data(), size);
            };
            if (kind == 1) {
                crypto::sha1 h;
                h.update(password.as_span());
                auto d = h.value();
                put(d);
                crypto::secure_zero(span<byte>(d.data(), d.size()));
            } else if (kind == 2) {
                crypto::sha256 h;
                h.update(password.as_span());
                auto d = h.value();
                put(d);
                crypto::secure_zero(span<byte>(d.data(), d.size()));
            } else {
                crypto::sha512 h;
                h.update(password.as_span());
                auto d = h.value();
                put(d);
                crypto::secure_zero(span<byte>(d.data(), d.size()));
            }
            return out;
        }

        // The checksum's digest (4.16.3): 1 SHA-1 of 1024 bytes, 2 SHA-256 of 1024; 0 none read
        int checksum_of(std::string_view name) noexcept {
            if (name == "SHA1/1K" || name == "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#sha1-1k") {
                return 1;
            }
            if (name == "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#sha256-1k") {
                return 2;
            }
            return 0;
        }

        const encoding::xml::attr* attr_of(const encoding::xml::token& t, std::string_view ns, std::string_view local) noexcept {
            return attribute_ns(t, ns, local);
        }
    }

    // ---- the manifest (chapter 4)

    expected<std::vector<OdfEntry>, error> odf_manifest(const compress::zip::archive& z, const PartLimits& l) {
        std::vector<OdfEntry> out;
        auto s = open_part(z, l, Manifest);
        if (!s) {
            return unexpected<error>(s.error());
        }
        if (!*s) {
            return out;
        }
        encoding::xml::reader r((*s)->in, part_xml_options());
        OdfEncryption* enc = nullptr;
        while (auto t = r.next()) {
            if (t->type() != encoding::xml::token::kind::start_element || t->namespace_uri().as_string_view() != ManifestNs) {
                continue;
            }
            std::string_view local = t->local_name().as_string_view();
            if (local == "file-entry") {
                OdfEntry e;
                auto path = attr_of(*t, ManifestNs, "full-path");
                if (!path) {
                    return unexpected<error>(corrupt(Manifest, "a file-entry without manifest:full-path"));
                }
                e.path = std::string(path->value.as_string_view());
                if (auto mt = attr_of(*t, ManifestNs, "media-type")) {
                    e.media_type = std::string(mt->value.as_string_view());
                }
                if (auto sz = attr_of(*t, ManifestNs, "size")) {
                    if (!number(sz->value.as_string_view(), e.size)) {
                        return unexpected<error>(corrupt(Manifest, "a manifest:size that is no number"));
                    }
                    e.has_size = true;
                }
                out.push_back(std::move(e));
                enc = nullptr;
            } else if (local == "encryption-data") {
                if (out.empty() || out.back().encryption) {
                    return unexpected<error>(corrupt(Manifest, "encryption-data outside a file-entry, or twice in one"));
                }
                out.back().encryption = std::make_unique<OdfEncryption>();
                enc = out.back().encryption.get();
                if (auto ct = attr_of(*t, ManifestNs, "checksum-type")) {
                    enc->checksum_type = std::string(ct->value.as_string_view());
                    auto cs = attr_of(*t, ManifestNs, "checksum");
                    if (!cs || !decode64(cs->value.as_string_view(), enc->checksum)) {
                        return unexpected<error>(corrupt(Manifest, "a checksum-type without a base64 checksum"));
                    }
                }
            } else if (enc && local == "algorithm") {
                auto name = attr_of(*t, ManifestNs, "algorithm-name");
                if (!name) {
                    return unexpected<error>(corrupt(Manifest, "an algorithm without manifest:algorithm-name"));
                }
                enc->algorithm = std::string(name->value.as_string_view());
                if (auto iv = attr_of(*t, ManifestNs, "initialisation-vector")) {
                    if (!decode64(iv->value.as_string_view(), enc->iv)) {
                        return unexpected<error>(corrupt(Manifest, "an initialisation-vector that is not base64"));
                    }
                }
            } else if (enc && local == "start-key-generation") {
                if (auto name = attr_of(*t, ManifestNs, "start-key-generation-name")) {
                    enc->start_key = std::string(name->value.as_string_view());
                }
                if (auto ks = attr_of(*t, ManifestNs, "key-size")) {
                    uint64_t v = 0;
                    if (!number(ks->value.as_string_view(), v) || v > 64) {
                        return unexpected<error>(corrupt(Manifest, "a start key's key-size that is no number up to 64"));
                    }
                    enc->start_key_size = uint32_t(v);
                }
            } else if (enc && local == "key-derivation") {
                auto name = attr_of(*t, ManifestNs, "key-derivation-name");
                if (!name) {
                    return unexpected<error>(corrupt(Manifest, "a key-derivation without manifest:key-derivation-name"));
                }
                enc->derivation = std::string(name->value.as_string_view());
                if (auto salt = attr_of(*t, ManifestNs, "salt")) {
                    if (!decode64(salt->value.as_string_view(), enc->salt) || enc->salt.size() > 1024) {
                        return unexpected<error>(corrupt(Manifest, "a salt that is not base64 of at most 1 KiB"));
                    }
                }
                if (auto ic = attr_of(*t, ManifestNs, "iteration-count")) {
                    if (!number(ic->value.as_string_view(), enc->iterations)) {
                        return unexpected<error>(corrupt(Manifest, "an iteration-count that is no number"));
                    }
                }
                if (auto ks = attr_of(*t, ManifestNs, "key-size")) {
                    uint64_t v = 0;
                    if (!number(ks->value.as_string_view(), v) || v > 64) {
                        return unexpected<error>(corrupt(Manifest, "a key-size that is no number up to 64"));
                    }
                    enc->key_size = uint32_t(v);
                }
                const char* argon[] = {"argon2-iterations", "argon2-memory", "argon2-lanes"};
                uint64_t* into[] = {&enc->argon2_passes, &enc->argon2_memory, &enc->argon2_lanes};
                for (int k = 0; k < 3; ++k) {
                    if (auto a = attr_of(*t, LoextNs, argon[k])) {
                        if (!number(a->value.as_string_view(), *into[k])) {
                            return unexpected<error>(corrupt(Manifest, std::string("a loext:") + argon[k] + " that is no number"));
                        }
                    }
                }
            }
        }
        if (r.last_error()) {
            return unexpected<error>(part_error(Manifest, r, (*s)->guard.get()));
        }
        for (const auto& e : out) {
            if (e.encryption && e.encryption->algorithm.empty()) {
                return unexpected<error>(corrupt(Manifest, "encryption-data without its algorithm"));
            }
        }
        return out;
    }

    bool odf_any_encrypted(const std::vector<OdfEntry>& manifest) noexcept {
        for (const auto& e : manifest) {
            if (e.encryption) {
                return true;
            }
        }
        return false;
    }

    // ---- the keys of a package being read

    class OdfKeys {
    public:
        OdfKeys(const crypto::secret_bytes& password, const password_limits& l) noexcept
        : _password(password), _limits(l) {
        }

        // The derivations of the entries a call decrypts, before any of them
        // is done: each entry's parameters checked, the distinct sets (equal
        // parameters and salt derived once) counted against the call's one
        // budget (password_limits: PBKDF2's rounds together, Argon2id's runs)
        // The budget of PBKDF2's rounds a call: the caller's cap when set, else
        // 16 rounds a byte of the encrypted entries the call decrypts, at least
        // 1 000 000 (the work bounded by the input, as the readers' other
        // budgets; FIX 5, the coordinator's numbers: ordinary documents read,
        // a hostile 1 MB file ~2.5 s)
        static uint64_t rounds_budget(const password_limits& l, uint64_t encrypted_bytes) noexcept {
            if (l.max_iterations) {
                return l.max_iterations;
            }
            uint64_t scaled = encrypted_bytes > (UINT64_MAX >> 4) ? UINT64_MAX : encrypted_bytes << 4;
            return std::max<uint64_t>(1'000'000, scaled);
        }

        expected<void, error> plan(const std::vector<const OdfEntry*>& entries, uint64_t encrypted_bytes) {
            std::map<Params, bool> sets;
            for (const auto* e : entries) {
                auto p = params(*e);
                if (!p) {
                    return unexpected<error>(p.error());
                }
                sets.emplace(std::move(*p), true);
            }
            uint64_t rounds = 0, runs = 0;
            for (const auto& [p, unused] : sets) {
                (void)unused;
                if (p.argon) {
                    ++runs;
                } else {
                    rounds += p.iterations;
                }
            }
            if (rounds > rounds_budget(_limits, encrypted_bytes)) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, Manifest, {},
                                                    "PBKDF2 rounds of the package together past the call's budget (password_limits::max_iterations, else 16 a byte of the "
                                                    "encrypted entries, at least 1 000 000)"));
            }
            if (runs > _limits.max_argon2_runs) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, Manifest, {}, "Argon2id derivations of the package past password_limits::max_argon2_runs"));
            }
            _planned = true;
            return {};
        }

        // The key of an entry planned before: derived once for a set of parameters
        expected<const crypto::secret_bytes*, error> key(const OdfEntry& e) {
            auto p = params(e);
            if (!p) {
                return unexpected<error>(p.error());
            }
            if (auto it = _cache.find(*p); it != _cache.end()) {
                return &it->second;
            }
            if (!_planned) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, e.path, {}, "a derivation outside the call's budget"));
            }
            const OdfEncryption& x = *e.encryption;
            auto start = start_key(p->start, _password, p->start_size);
            crypto::secret_bytes derived(p->key);
            if (!p->argon) {
                crypto::pbkdf2<crypto::sha1>::derive_to(derived.as_span(), start.as_span(), bytes_of(x.salt.data(), x.salt.size()), uint32_t(x.iterations));
                count_pbkdf2_rounds(x.iterations);
            } else {
                crypto::argon2::options o;
                o.variant = crypto::argon2::variant::id;
                o.iterations = uint32_t(x.argon2_passes);
                o.memory = uint32_t(x.argon2_memory);
                o.parallelism = uint32_t(x.argon2_lanes);
                crypto::argon2::derive_to(derived.as_span(), start.as_span(), bytes_of(x.salt.data(), x.salt.size()), o);
            }
            count_key_derivation();
            auto at = _cache.emplace(std::move(*p), std::move(derived)).first;
            return &at->second;
        }

    private:
        struct Params {
            int start = 0;
            uint32_t start_size = 0;
            bool argon = false;
            std::vector<uint8_t> salt;
            uint64_t iterations = 0, passes = 0, memory = 0, lanes = 0;
            size_t key = 0;

            friend bool operator<(const Params& a, const Params& b) noexcept {
                return std::tie(a.start, a.start_size, a.argon, a.iterations, a.passes, a.memory, a.lanes, a.key, a.salt) <
                       std::tie(b.start, b.start_size, b.argon, b.iterations, b.passes, b.memory, b.lanes, b.key, b.salt);
            }
        };

        // An entry's derivation checked (its cipher, start key, derivation,
        // each parameter against the limits) without any work
        expected<Params, error> params(const OdfEntry& e) const {
            const OdfEncryption& x = *e.encryption;
            std::string_view part = e.path;
            if (is_blowfish(x.algorithm)) {
                return unexpected<error>(unsupported(part, "Blowfish CFB (legacy ODF encryption), which is not read"));
            }
            Cipher c;
            if (!cipher_of(x.algorithm, c)) {
                return unexpected<error>(unsupported(part, "a cipher of " + x.algorithm.substr(0, 80) + ", which is not read"));
            }
            int sk = start_key_of(x.start_key.empty() ? std::string_view("SHA1") : std::string_view(x.start_key));
            if (sk == 0) {
                return unexpected<error>(unsupported(part, "a start key of " + x.start_key.substr(0, 80) + ", which is not read"));
            }
            size_t digest = sk == 1 ? 20 : sk == 2 ? 32 : 64;
            if (x.start_key_size == 0 || x.start_key_size > digest) {
                return unexpected<error>(corrupt(part, "a start key's key-size past its digest"));
            }
            if (x.key_size != c.key) {
                return unexpected<error>(corrupt(part, "a key-size that is not its cipher's"));
            }
            bool pbkdf2 = is_pbkdf2(x.derivation);
            bool argon = x.derivation == Argon2Urn;
            if (x.derivation == "PGP") {
                return unexpected<error>(unsupported(part, "an entry encrypted for a PGP key (4.8-4.15), which is not read"));
            }
            if (!pbkdf2 && !argon) {
                return unexpected<error>(unsupported(part, "a key derivation of " + x.derivation.substr(0, 80) + ", which is not read"));
            }
            if (pbkdf2) {
                if (x.iterations == 0 || x.salt.empty()) {
                    return unexpected<error>(corrupt(part, "PBKDF2 without a salt or an iteration-count"));
                }
                if (x.iterations > UINT32_MAX || (_limits.max_iterations && x.iterations > _limits.max_iterations)) {
                    return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "an iteration-count past password_limits::max_iterations"));
                }
            } else {
                // RFC 9106 3.1: m at least 8 p; the salt at least 8 bytes (crypto's argon2)
                if (x.argon2_passes == 0 || x.argon2_lanes == 0 || x.argon2_memory < 8 * x.argon2_lanes || x.salt.size() < 8 || x.salt.size() > 1024) {
                    return unexpected<error>(corrupt(part, "Argon2id parameters outside RFC 9106 3.1"));
                }
                if (x.argon2_memory > _limits.max_argon2_memory_kib || x.argon2_passes > _limits.max_argon2_passes || x.argon2_lanes > _limits.max_argon2_lanes) {
                    return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "Argon2id parameters past password_limits"));
                }
            }
            return Params{sk, x.start_key_size, argon, x.salt, pbkdf2 ? x.iterations : 0, x.argon2_passes, x.argon2_memory, x.argon2_lanes, c.key};
        }

        const crypto::secret_bytes& _password;
        password_limits _limits;
        std::map<Params, crypto::secret_bytes> _cache;   // keys from the input: an ordered map, never a hash (pitfall 23)
        bool _planned = false;
    };

    error odf_wrong_password(std::string_view part) {
        return make_error(error::reason::wrong_password, part, {}, "the password does not open the package (or the entry is damaged)");
    }

    bool odf_authenticated(const OdfEntry& e) noexcept {
        Cipher c;
        return e.encryption && cipher_of(e.encryption->algorithm, c) && c.gcm;
    }

    namespace {
        // odf_work's counters (white box, relaxed: a test reads them on its own thread)
        std::atomic<uint64_t> work_blocks{0};
        std::atomic<uint64_t> work_hashed{0};
        std::atomic<uint64_t> work_inflated{0};
    }

    OdfWork odf_work() noexcept {
        return OdfWork{work_blocks.load(std::memory_order_relaxed), work_hashed.load(std::memory_order_relaxed), work_inflated.load(std::memory_order_relaxed)};
    }

    optional<uint64_t> inflate_exact(span<const byte> deflated, uint64_t limit, optional<uint64_t> size, vector<byte>* keep, optional<size_t> ends_at) {
        using compress::detail::InflateStatus;
        if (ends_at && *ends_at > deflated.size()) {
            return nullopt;
        }
        if (size) {
            if (*size > limit) {
                return nullopt;
            }
            limit = *size;
        }
        auto state = std::make_unique<compress::detail::InflateState>();   // plain, freed at the return (DESIGN 681)
        state->reset();
        const uint8_t* in = reinterpret_cast<const uint8_t*>(deflated.data());
        const uint8_t* const end = in + deflated.size();
        constexpr size_t Slack = compress::detail::MaxMatch + 16;
        uint64_t made = 0;
        if (keep) {
            // the whole output in one vector, doubled up to the limit (as the one-shot inflate)
            const uint64_t ceiling = limit > UINT64_MAX - Slack ? UINT64_MAX : limit + Slack;
            uint64_t first = size ? *size + Slack : std::max<uint64_t>(uint64_t(deflated.size()) * 4, 1024) + Slack;
            size_t capacity = size_t(std::min<uint64_t>({first, ceiling, uint64_t(64) << 20}));
            vector<byte> out(capacity);
            size_t pos = 0;
            for (;;) {
                auto st = compress::detail::inflate(*state, in, end, reinterpret_cast<uint8_t*>(out.data()), pos, capacity);
                if (st == InflateStatus::done) {
                    break;
                }
                if (st != InflateStatus::need_room || capacity >= ceiling || capacity - Slack >= limit) {
                    return nullopt;
                }
                capacity = size_t(std::min<uint64_t>({uint64_t(capacity) * 2, ceiling, uint64_t(SIZE_MAX)}));
                out.resize(capacity);
            }
            made = pos;
            out.resize(pos);
            *keep = std::move(out);
        } else {
            // counted through a window: the last 32 KiB kept as the history a match reaches
            constexpr size_t Window = compress::detail::WindowSize, Room = size_t(64) << 10;
            auto buf = std::make_unique<uint8_t[]>(Window + Room);   // plain, freed at the return
            size_t pos = 0;
            for (;;) {
                auto st = compress::detail::inflate(*state, in, end, buf.get(), pos, Window + Room);
                if (made + pos > limit) {
                    return nullopt;   // the bytes made so far past the limit
                }
                if (st == InflateStatus::done) {
                    break;
                }
                if (st != InflateStatus::need_room || pos < 2 * Window) {
                    return nullopt;   // need_room comes with fewer than MaxMatch + 8 bytes left of 96 KiB
                }
                std::memcpy(buf.get(), buf.get() + pos - Window, Window);   // a fixed width, apart: the last 32 KiB at the front
                made += pos - Window;
                pos = Window;
            }
            made += pos;
        }
        const uint8_t* const want = ends_at ? reinterpret_cast<const uint8_t*>(deflated.data()) + *ends_at : end;
        if (in != want || made > limit || (size && made != *size)) {
            return nullopt;
        }
        return made;
    }

    expected<vector<byte>, error> odf_decrypt_entry(OdfKeys& keys, const OdfEntry& e, span<const byte> stored, const PartLimits& pl, vector<byte>* plain) {
        const OdfEncryption& x = *e.encryption;
        std::string_view part = e.path;
        if (is_blowfish(x.algorithm)) {
            return unexpected<error>(unsupported(part, "Blowfish CFB (legacy ODF encryption), which is not read"));
        }
        Cipher c;
        if (!cipher_of(x.algorithm, c)) {
            return unexpected<error>(unsupported(part, "a cipher of " + x.algorithm.substr(0, 80) + ", which is not read"));
        }
        int checksum = 0;
        if (!x.checksum_type.empty()) {
            checksum = checksum_of(x.checksum_type);
            if (checksum == 0) {
                return unexpected<error>(unsupported(part, "a checksum of " + x.checksum_type.substr(0, 80) + ", which is not read"));
            }
            if (x.checksum.size() != (checksum == 1 ? 20u : 32u)) {
                return unexpected<error>(corrupt(part, "a checksum that is not its digest's length"));
            }
        }
        if (c.gcm) {
            if (stored.size() < 12 + 16 || (!x.iv.empty() && (x.iv.size() != 12 || std::memcmp(x.iv.data(), stored.data(), 12) != 0))) {
                return unexpected<error>(corrupt(part, "AES-GCM data shorter than its IV and tag, or an IV that is not the data's"));
            }
        } else if (x.iv.size() != 16 || stored.size() < 16 || stored.size() % 16 != 0) {
            return unexpected<error>(corrupt(part, "AES-CBC data that is not whole blocks, or an IV that is not 16 bytes"));
        }
        auto key = keys.key(e);
        if (!key) {
            return unexpected<error>(key.error());
        }
        const crypto::secret_bytes& k = **key;
        vector<byte> out;
        size_t size = 0;
        auto wrong = [&]() {
            return unexpected<error>(odf_wrong_password(part));
        };
        // the checksum (4.16.3): a digest of the first 1 KiB of the deflated plain bytes at most
        auto checked = [&](size_t n) {
            n = std::min<size_t>(n, 1024);
            work_hashed.fetch_add(n, std::memory_order_relaxed);
            if (checksum == 1) {
                crypto::sha1 h;
                h.update(out.as_slice().subslice(0, n));
                auto d = h.value();
                return crypto::constant_time::equal(span<const byte>(d.data(), d.size()), bytes_of(x.checksum.data(), x.checksum.size()));
            }
            crypto::sha256 h;
            h.update(out.as_slice().subslice(0, n));
            auto d = h.value();
            return crypto::constant_time::equal(span<const byte>(d.data(), d.size()), bytes_of(x.checksum.data(), x.checksum.size()));
        };
        if (c.gcm) {
            // authenticated: its tag checked before anything reads the bytes; its failures stay apart
            out = vector<byte>(stored.size() - 28);
            crypto::aes_gcm g(k.as_span());
            auto n = g.open_to(out.as_slice(), stored.first(12), stored.subspan(12));
            if (!n) {
                return wrong();
            }
            size = *n;
            if (checksum && !checked(size)) {
                return wrong();
            }
            out.resize(size);
            return out;
        }
        out = vector<byte>(stored.size());
        crypto::aes_cbc cbc(k.as_span(), bytes_of(x.iv.data(), 16));
        cbc.decrypt_blocks(out.as_slice(), stored);
        work_blocks.fetch_add(stored.size() / 16, std::memory_order_relaxed);
        // XML Encryption 1.0 5.2: the last byte the padding's length, 1 to 16; the others any. A padding
        // that does not read is taken as 16 and the work goes on, the same whatever the byte: the
        // checksum, then the exact inflate over all the bytes, the stream ending where the padding
        // starts; the one answer only after them (review R1: an early return here was a padding
        // oracle by time, and decrypt_package's next entry's key by the part named)
        const size_t pad = size_t(uint8_t(out[out.size() - 1]));
        const bool padded = pad >= 1 && pad <= 16;
        size = out.size() - (padded ? pad : 16);
        const bool sums = !checksum || checked(size);
        work_inflated.fetch_add(out.size(), std::memory_order_relaxed);
        const auto made = inflate_exact(out.as_slice(), part_bound(out.size(), false, pl), e.has_size ? optional<uint64_t>(e.size) : nullopt, plain, size);
        if (!padded || !sums || !made) {
            if (plain) {
                *plain = vector<byte>();
            }
            return wrong();
        }
        out.resize(size);
        return out;
    }

    namespace {
        // An entry's stored bytes whole, within the part limits (stored: ratio
        // 1; an encrypted entry compressed in the zip, which no ODF writer makes,
        // within max_ratio as any part: it held max_part_bytes alone)
        expected<vector<byte>, error> stored_bytes(const compress::zip::archive& z, const compress::zip::entry& e, const PartLimits& pl) {
            compress::limits lim;
            lim.max_size = part_bound(e.compressed_size, e.method == compress::zip::method::store, pl);
            auto b = z.read(e, lim);
            if (!b) {
                if (b.error().code() == compress::errc::too_large) {
                    return unexpected<error>(make_error(error::reason::limit_exceeded, e.name.as_string_view(), {}, "an encrypted entry past sheet_read_options::max_part_bytes"));
                }
                return unexpected<error>(corrupt(e.name.as_string_view(), b.error().message().as_string_view()));
            }
            return std::move(*b);
        }

        // Deflated bytes inflated: at most what the manifest says (when it
        // says) and what max_ratio and max_part_bytes allow
        expected<vector<byte>, error> inflated(const vector<byte>& deflated, const OdfEntry& e, const PartLimits& pl) {
            compress::limits lim;
            lim.max_size = part_bound(deflated.size(), false, pl);
            if (e.has_size) {
                lim.max_size = std::min<uint64_t>(lim.max_size, e.size);
            }
            auto r = compress::flate::decompress(deflated.as_slice(), lim);
            if (!r) {
                if (r.error().code() == compress::errc::too_large) {
                    if (e.has_size && e.size <= part_bound(deflated.size(), false, pl)) {
                        return unexpected<error>(corrupt(e.path, "an entry longer than its manifest:size"));
                    }
                    return unexpected<error>(make_error(error::reason::limit_exceeded, e.path, {}, "an encrypted entry past sheet_read_options' limits (max_part_bytes, max_ratio)"));
                }
                return unexpected<error>(corrupt(e.path, r.error().message().as_string_view()));
            }
            if (e.has_size && r->size() != e.size) {
                return unexpected<error>(corrupt(e.path, "an entry whose size is not its manifest:size"));
            }
            return std::move(*r);
        }

        const OdfEntry* whole_entry(const std::vector<OdfEntry>& manifest) noexcept {
            for (const auto& e : manifest) {
                if (e.encryption && e.path == WholeEntry) {
                    return &e;
                }
            }
            return nullptr;
        }
    }

    expected<OdfDecrypted, error> odf_open_encrypted(const compress::zip::archive& z, uint64_t archive_bytes, const std::vector<OdfEntry>& manifest, const PartLimits& pl,
                                                     const crypto::secret_bytes* password, const password_limits& l, bool every_part) {
        OdfDecrypted out;
        const OdfEntry* whole = whole_entry(manifest);
        auto zip_entry = whole ? z.find(string(WholeEntry)) : nullopt;
        // what is not read is refused before a password is asked for, over
        // the entries this call will decrypt: the whole package's alone when
        // the zip holds it (the path below takes it then), else every entry
        // the manifest encrypts (a manifest naming an "encrypted-package" the
        // zip lacks is read per entry below, so its entries are checked here:
        // review D1, the option was bypassed so)
        for (const auto& e : manifest) {
            if (!e.encryption || (whole && zip_entry && &e != whole)) {
                continue;
            }
            if (is_blowfish(e.encryption->algorithm)) {
                return unexpected<error>(unsupported(e.path, "Blowfish CFB (legacy ODF encryption), which is not read"));
            }
            if (e.encryption->derivation == "PGP") {
                return unexpected<error>(unsupported(e.path, "an entry encrypted for a PGP key (4.8-4.15), which is not read"));
            }
            // a cipher without a tag (AES-CBC), refused on request before any
            // key work, whatever the other entries are (DESIGN 1062); a cipher
            // the module does not read keeps its own refusal (params)
            Cipher c;
            if (l.refuse_unauthenticated && cipher_of(e.encryption->algorithm, c) && !c.gcm) {
                return unexpected<error>(unsupported(e.path, "an entry under AES-CBC: nothing authenticates the decrypted bytes (refuse_unauthenticated)"));
            }
        }
        if (!password) {
            return unexpected<error>(make_error(error::reason::password_required, Manifest, {}, "an encrypted package: a password is required"));
        }
        OdfKeys keys(*password, l);
        // the entries this call decrypts, their derivations planned against
        // the call's one budget before any is done
        auto wanted = [&](const OdfEntry& e) {
            return e.encryption && (every_part || e.path == "content.xml" || e.path == "styles.xml" || e.path == "meta.xml") && z.find(string(e.path));
        };
        std::vector<const OdfEntry*> planned;
        if (whole && zip_entry) {
            planned.push_back(whole);
        } else {
            for (const auto& e : manifest) {
                if (wanted(e)) {
                    planned.push_back(&e);
                }
            }
        }
        // a path named twice in the manifest refused before any work (it
        // would be counted, and decrypted, twice: re-review N1)
        {
            std::vector<std::string_view> paths;
            paths.reserve(planned.size());
            for (const OdfEntry* e : planned) {
                paths.push_back(e->path);
            }
            std::sort(paths.begin(), paths.end());
            if (std::adjacent_find(paths.begin(), paths.end()) != paths.end()) {
                return unexpected<error>(corrupt(Manifest, "an entry named twice in the manifest"));
            }
        }
        // the bytes the file holds of the entries decrypted: each entry once
        // (distinct paths: distinct entries), its compressed size believed only
        // as far as the archive holds bytes from its offset on, the sum at most
        // the archive's bytes (a declared size never counts: re-review N1)
        uint64_t encrypted_bytes = 0;
        for (const OdfEntry* e : planned) {
            if (auto ze = z.find(string(e->path))) {
                uint64_t left = ze->offset < archive_bytes ? archive_bytes - ze->offset : 0;
                encrypted_bytes += std::min(ze->compressed_size, left);
            }
        }
        encrypted_bytes = std::min(encrypted_bytes, archive_bytes);
        if (auto p = keys.plan(planned, encrypted_bytes); !p) {
            return unexpected<error>(p.error());
        }
        if (whole && zip_entry) {
            auto stored = stored_bytes(z, *zip_entry, pl);
            if (!stored) {
                return unexpected<error>(stored.error());
            }
            // a whole package under CBC (which LibreOffice does not write): inflated exactly into
            // inner by the decryption itself, every failure the one answer (pitfall 32)
            out.authenticated = odf_authenticated(*whole);
            auto deflated = odf_decrypt_entry(keys, *whole, stored->as_slice(), pl, out.authenticated ? nullptr : &out.inner);
            if (!deflated) {
                return unexpected<error>(deflated.error());
            }
            if (!out.authenticated) {
                out.whole = true;
                return out;
            }
            auto inner = inflated(*deflated, *whole, pl);
            if (!inner) {
                return unexpected<error>(inner.error());
            }
            out.inner = std::move(*inner);
            out.whole = true;
            return out;
        }
        for (const OdfEntry* ep : planned) {
            const OdfEntry& e = *ep;
            auto ze = z.find(string(e.path));
            auto stored = stored_bytes(z, *ze, pl);
            if (!stored) {
                return unexpected<error>(stored.error());
            }
            // an entry no tag authenticates is inflated exactly by its decryption, before the next
            // entry's key is derived: its failure, whatever the cause, ends the call at this entry
            // (review R1: decrypt_package inflated every entry only after all were decrypted, so a
            // padding that read went on to the next entry's key and named it). decrypt_package keeps
            // the bytes made for its rebuild; a workbook's open counts them and keeps the deflated
            // bytes its readers inflate as they read
            OdfDecrypted::Part p;
            p.name = e.path;
            p.size = e.has_size ? e.size : 0;
            p.has_size = e.has_size;
            p.authenticated = odf_authenticated(e);
            p.inflated = !p.authenticated && every_part;
            auto deflated = odf_decrypt_entry(keys, e, stored->as_slice(), pl, p.inflated ? &p.plain : nullptr);
            if (!deflated) {
                return unexpected<error>(deflated.error());
            }
            if (!p.inflated) {
                p.deflated = std::move(*deflated);
            }
            out.parts.push_back(std::move(p));
        }
        std::sort(out.parts.begin(), out.parts.end(), [](const auto& a, const auto& b) {
            return a.name < b.name;
        });
        for (size_t i = 1; i < out.parts.size(); ++i) {
            if (out.parts[i].name == out.parts[i - 1].name) {
                return unexpected<error>(corrupt(Manifest, "an entry named twice"));
            }
        }
        return out;
    }

    // ---- writing

    struct OdfWriteKeys {
        odf_encryption form = odf_encryption::per_entry;
        uint32_t iterations = 0;
        struct Key {
            crypto::secret_bytes key;
            std::vector<uint8_t> salt;
        };
        std::vector<Key> keys;   // the whole package's one, or one a part
        size_t used = 0;
    };

    void OdfWriteKeysDeleter::operator()(OdfWriteKeys* k) const noexcept {
        delete k;
    }

    // Argon2id's costs for the whole package: RFC 9106 4's second option,
    // what LibreOffice writes (t 3, 64 MiB, 4 lanes)
    static constexpr uint32_t WriteArgonPasses = 3, WriteArgonMemory = 65536, WriteArgonLanes = 4;

    OdfWriteKeysPtr odf_write_keys(const crypto::secret_bytes& password, odf_encryption form, uint32_t iterations, size_t parts) {
        OdfWriteKeysPtr k(new OdfWriteKeys);
        k->form = form;
        k->iterations = iterations;
        auto start = start_key(2, password, 32);   // 4.16.6: producers should use SHA-256
        size_t n = form == odf_encryption::whole_package ? 1 : parts;
        for (size_t i = 0; i < n; ++i) {
            OdfWriteKeys::Key key;
            key.salt.resize(16);
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(key.salt.data()), 16));
            key.key = crypto::secret_bytes(32);
            if (form == odf_encryption::whole_package) {
                crypto::argon2::options o;
                o.variant = crypto::argon2::variant::id;
                o.iterations = WriteArgonPasses;
                o.memory = WriteArgonMemory;
                o.parallelism = WriteArgonLanes;
                crypto::argon2::derive_to(key.key.as_span(), start.as_span(), bytes_of(key.salt.data(), 16), o);
            } else {
                crypto::pbkdf2<crypto::sha1>::derive_to(key.key.as_span(), start.as_span(), bytes_of(key.salt.data(), 16), iterations);
            }
            count_key_derivation();
            k->keys.push_back(std::move(key));
        }
        return k;
    }

    namespace {
        error write_failure(std::string_view part, const compress::error& e) {
            return make_error(error::reason::io, part, {}, e.message().as_string_view());
        }

        // A whole entry written with the source entry's time, mode and
        // comment (as_in_file), under its own name, of method m: never the
        // clock's time, as decrypt_package writes them (DESIGN 1111, 1148)
        expected<void, error> add_as_in(const compress::zip::writer& w, const compress::zip::entry& e, compress::zip::method m, span<const byte> data) {
            if (auto r = compress::zip::detail::WriterAccess::add(w, as_in_file(e, m), data); !r) {
                return unexpected<error>(write_failure(e.name.as_string_view(), r.error()));
            }
            return {};
        }

        std::string manifest_head(std::string_view version, bool loext) {
            std::string m = XmlHead;
            m += "<manifest:manifest xmlns:manifest=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0\" manifest:version=\"";
            m += version;
            m += "\"";
            if (loext) {
                m += " xmlns:loext=\"urn:org:documentfoundation:names:experimental:office:xmlns:loext:1.0\"";
            }
            m += ">";
            return m;
        }

        void put_attr(std::string& m, std::string_view name, std::string_view value) {
            m += ' ';
            m += name;
            m += "=\"";
            put_xml(m, value, true, false);
            m += '"';
        }
    }

    expected<void, error> odf_encrypt(OdfWriteKeys& k, const slice<const byte>& package, const io::writer& out) {
        auto z = compress::zip::archive::from(package);
        if (!z) {
            return unexpected<error>(make_error(error::reason::invalid_argument, {}, {}, "not a zip package"));
        }
        PartLimits pl;
        auto mime = odf_mimetype(*z, pl);
        if (!mime) {
            return unexpected<error>(mime.error());
        }
        if (mime->empty()) {
            return unexpected<error>(make_error(error::reason::invalid_argument, "mimetype", {}, "an OpenDocument package without its mimetype entry"));
        }
        auto manifest = odf_manifest(*z, pl);
        if (!manifest) {
            return unexpected<error>(manifest.error());
        }
        if (odf_any_encrypted(*manifest)) {
            return unexpected<error>(make_error(error::reason::invalid_argument, Manifest, {}, "a package encrypted already"));
        }
        // the entries the package keeps or writes anew carry the source's
        // entries' times, modes and comments (the mimetype's, the
        // manifest's), as decrypt_package's plain package does: encrypt then
        // decrypt keeps them. An entry the zip writer cannot take as it is
        // (odf_rewritable: the source's damage, corrupt; a name or comment
        // past 65535 bytes as read, unsupported) is refused before anything
        // is written: every entry the per-entry form writes, the two the
        // whole package form copies (the others it keeps inside, as given)
        const bool whole = k.form == odf_encryption::whole_package;
        compress::zip::entry mime_in, manifest_in;
        mime_in.name = string("mimetype");
        manifest_in.name = string(Manifest);
        for (const auto& e : z->entries()) {
            std::string_view name = e.name.as_string_view();
            if (!e.is_directory() && (!whole || name == "mimetype" || name == Manifest)) {
                if (auto r = odf_rewritable(e); !r) {
                    return r;
                }
            }
            if (name == "mimetype") {
                mime_in = e;
            } else if (name == Manifest) {
                manifest_in = e;
            }
        }
        const auto store = compress::zip::method::store;
        const auto deflate = compress::zip::method::deflate;
        compress::zip::options zo;
        zo.method = deflate;
        compress::zip::writer w(out, zo);
        // first, stored, its local header without an extra field (ODF 1.3 Part 2, 3.3; add_stored)
        auto mime_bytes = span<const byte>(reinterpret_cast<const byte*>(mime->data()), mime->size());
        if (auto r = compress::zip::detail::WriterAccess::add_stored(w, as_in_file(mime_in, store), mime_bytes); !r) {
            return unexpected<error>(write_failure("mimetype", r.error()));
        }
        if (whole) {
            // the package deflated (3.4: an encrypted entry is), then AES-256-GCM:
            // IV || ciphertext || tag (XML Encryption 1.1 5.2.4)
            compress::flate::options fo;
            fo.level = compress::level(1);
            auto deflated = compress::flate::compress(package, fo);
            vector<byte> sealed(12 + deflated.size() + 16);
            crypto::random::fill(sealed.as_slice().subslice(0, 12));
            sgcl::detail::copy_bytes(sealed.data() + 12, deflated.data(), deflated.size());
            deflated = vector<byte>();
            crypto::aes_gcm g(k.keys[0].key.as_span());
            g.seal_to(sealed.as_slice().subslice(12, sealed.size() - 12), sealed.as_slice().subslice(0, 12), sealed.as_slice().subslice(12, sealed.size() - 28));
            // the entry the source has none of: the manifest entry's time,
            // the mode 0644 (zip::entry's default), no comment
            compress::zip::entry sealed_in;
            sealed_in.name = string(WholeEntry);
            sealed_in.modified = manifest_in.modified;
            if (auto r = add_as_in(w, sealed_in, store, sealed.as_slice()); !r) {
                return r;
            }
            std::string m = manifest_head("1.4", true);
            m += "<manifest:file-entry manifest:full-path=\"encrypted-package\"";
            put_attr(m, "manifest:media-type", *mime);
            put_attr(m, "manifest:size", std::to_string(package.size()));
            m += "><manifest:encryption-data><manifest:algorithm manifest:algorithm-name=\"http://www.w3.org/2009/xmlenc11#aes256-gcm\"";
            // rules-lint: ok K6: an IV, public in the manifest
            put_attr(m, "manifest:initialisation-vector", base64_of(sealed.data(), 12));
            m += "/><manifest:start-key-generation manifest:start-key-generation-name=\"http://www.w3.org/2001/04/xmlenc#sha256\" manifest:key-size=\"32\"/>";
            m += "<manifest:key-derivation manifest:key-derivation-name=\"";
            m += Argon2Urn;
            m += "\" loext:argon2-iterations=\"" + std::to_string(WriteArgonPasses) + "\" loext:argon2-memory=\"" + std::to_string(WriteArgonMemory) +
                 "\" loext:argon2-lanes=\"" + std::to_string(WriteArgonLanes) + "\"";
            put_attr(m, "manifest:salt", base64_of(k.keys[0].salt.data(), 16));
            m += " manifest:key-size=\"32\"/></manifest:encryption-data></manifest:file-entry></manifest:manifest>";
            if (auto r = add_as_in(w, manifest_in, deflate, span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size())); !r) {
                return r;
            }
        } else {
            // each entry but the mimetype and META-INF's deflated and encrypted (3.4)
            std::string m = manifest_head("1.3", false);
            m += "<manifest:file-entry manifest:full-path=\"/\" manifest:version=\"1.3\"";
            put_attr(m, "manifest:media-type", *mime);
            m += "/>";
            // the manifest's media types by path: sorted, searched (a package of many entries costs n log n)
            std::vector<std::pair<std::string_view, std::string_view>> media;
            for (const auto& e : *manifest) {
                media.emplace_back(e.path, e.media_type);
            }
            std::sort(media.begin(), media.end());
            auto media_of = [&](std::string_view path) -> std::string {
                auto it = std::lower_bound(media.begin(), media.end(), std::pair<std::string_view, std::string_view>(path, {}));
                return it != media.end() && it->first == path ? std::string(it->second) : std::string();
            };
            for (const auto& e : z->entries()) {
                std::string_view name = e.name.as_string_view();
                if (name == "mimetype" || name == Manifest) {
                    continue;
                }
                auto data = z->read(e, compress::limits{});
                if (!data) {
                    return unexpected<error>(corrupt(name, data.error().message().as_string_view()));
                }
                if (e.is_directory() || name.rfind("META-INF/", 0) == 0) {
                    if (!e.is_directory()) {
                        if (auto r = add_as_in(w, e, deflate, data->as_slice()); !r) {
                            return r;
                        }
                    }
                    continue;
                }
                if (k.used >= k.keys.size()) {
                    return unexpected<error>(make_error(error::reason::invalid_argument, name, {}, "more entries than the writer's keys"));
                }
                const auto& key = k.keys[k.used++];
                auto deflated = compress::flate::compress(data->as_slice());
                uint8_t iv[16];
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(iv), 16));
                crypto::sha256 ch;
                ch.update(deflated.as_slice().subslice(0, std::min<size_t>(deflated.size(), 1024)));
                auto checksum = ch.value();
                crypto::aes_cbc c(key.key.as_span(), bytes_of(iv, 16));
                auto sealed = c.encrypt(deflated.as_slice());   // PKCS #7: a padding XML Encryption 5.2 takes
                if (auto r = add_as_in(w, e, store, sealed.as_slice()); !r) {   // stored (3.4), its CRC and sizes in a descriptor as before
                    return r;
                }
                m += "<manifest:file-entry";
                put_attr(m, "manifest:full-path", name);
                put_attr(m, "manifest:media-type", media_of(name));
                put_attr(m, "manifest:size", std::to_string(data->size()));
                m += "><manifest:encryption-data manifest:checksum-type=\"urn:oasis:names:tc:opendocument:xmlns:manifest:1.0#sha256-1k\"";
                // rules-lint: ok K6: no secret: the manifest takes the public fields of the encryption (checksum of the compressed part, IV,
                // salt, sizes); the entry's key stays in key.key (secret_bytes of OdfWriteKeys), read in place by aes_cbc
                put_attr(m, "manifest:checksum", base64_of(checksum.data(), checksum.size()));
                m += "><manifest:algorithm manifest:algorithm-name=\"http://www.w3.org/2001/04/xmlenc#aes256-cbc\"";
                // rules-lint: ok K6: an IV, public in the manifest
                put_attr(m, "manifest:initialisation-vector", base64_of(iv, 16));
                m += "/><manifest:start-key-generation manifest:start-key-generation-name=\"http://www.w3.org/2000/09/xmldsig#sha256\" manifest:key-size=\"32\"/>";
                m += "<manifest:key-derivation manifest:key-derivation-name=\"PBKDF2\"";
                put_attr(m, "manifest:iteration-count", std::to_string(k.iterations));
                put_attr(m, "manifest:salt", base64_of(key.salt.data(), key.salt.size()));
                m += " manifest:key-size=\"32\"/></manifest:encryption-data></manifest:file-entry>";
            }
            m += "</manifest:manifest>";
            if (auto r = add_as_in(w, manifest_in, deflate, span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size())); !r) {
                return r;
            }
        }
        if (auto c = w.close(); !c) {
            return unexpected<error>(write_failure({}, c.error()));
        }
        return {};
    }
}
