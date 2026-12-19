//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/crypto/x509.h, which the programs see declared only (DESIGN 571
// point 2; hidden by hand, the module's other states by tools/move_bodies.py),
// and the parts of the verification and of the system's roots that only
// the library's sources and the white-box tests call
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/error.h>
#include <src/crypto/detail/apple_security.h>
#include <src/crypto/detail/x509_verify.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/io/file.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sgcl::inline v1::crypto::x509::detail {
    // The certificates of a pool and their indexes by subject (the issuer
    // a child names) and by digest (a certificate added once), all in
    // managed memory, so that a pool let go of is counted by the
    // collector's trigger until its sweep (RULES 3.2, pitfall 34; DESIGN
    // 920): the digests a vector beside certs; the index by digest an
    // open-addressed table of positions in certs (i + 1, 0 an empty slot),
    // the index by subject one of subjects, a slot the first and the last
    // certificate of its subject and a chain through next_of_subject, in
    // the order they were added, the order the chain builder tries them
    // in. Both tables at most half full, probed linearly from the keyed
    // hash of the key (hash_bytes, KeyedHash's: the subjects and the
    // certificates of the intermediates come from the peer); a probe meets
    // each subject once, however many certificates it has, so an add
    // costs the same with one certificate of a subject or 10 000. No entry
    // is ever taken out; a growth puts every position back in the order
    // added
    //
    // A certificate costs the pool its SHA-256 held as its 32 bytes, two to
    // four slots of the digests' table (4 B each; four just after a growth,
    // the tables at most half full), its link (4 B) and two to four slots of
    // the subjects' table (8 B each), and its subject as the
    // range of the certificate's own DER, which the pool holds (certs) and
    // never lets go of: no copy of either (the memory survey of
    // 2026-10-11, K5: a std::string of each)
    struct CertSum {
        std::array<unsigned char, 32> bytes;

        CertSum() noexcept = default;   // trivial: a vector of them holds no pointer word, never traced

        explicit CertSum(span<const byte> sha256) noexcept {
            std::memcpy(bytes.data(), sha256.data(), 32);
        }

        // Its bytes, as the keyed hash and the sorting of a TLS session's
        // key read them
        operator std::string_view() const noexcept {
            return std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }

        friend bool operator==(const CertSum&, const CertSum&) noexcept = default;
    };

    // A subject's slot: its first and last certificate's position + 1
    // (0 0: an empty slot); trivial, so a vector of them is never traced
    struct SubjectSlot {
        uint32_t first;
        uint32_t last;
    };

    struct PoolData {
        vector<certificate> certs;
        vector<CertSum> sums;               // certs[i]'s SHA-256
        vector<uint32_t> next_of_subject;   // the next certificate of certs[i]'s subject, + 1 (0: the last)
        vector<SubjectSlot> by_subject;     // by the subject's hash
        vector<uint32_t> by_sum;            // i + 1 by the digest's hash

        // Whether a certificate of this digest is in the pool
        SGCL_API bool has(const CertSum& sum) const noexcept;

        // The positions of the certificates whose subject is these bytes,
        // in the order they were added, appended to out
        SGCL_API void of_subject(const unsigned char* subject, size_t size, std::vector<uint32_t>& out) const noexcept;

        // c added under its digest; false (nothing changed) when one of
        // the digest is in already
        SGCL_API bool add(const certificate& c, const CertSum& sum);

    private:
        void _rebuild(size_t cap);
        void _put(uint32_t i) noexcept;
    };

        // The first line at or after from that starts with prefix: its
        // start, or npos
        SGCL_API size_t pem_line_at(std::string_view v, size_t from, std::string_view prefix) noexcept;

        // The PEM blocks of a text one by one, as Go's pem.Decode walks
        // them: each BEGIN line with the first END line after it read as a
        // block, f given the block or the error of its reading. A block
        // that reads goes on after its END line; one that does not goes on
        // from the line after its BEGIN, so that a BEGIN without an END of
        // its own does not take the next block with it. f returns true to
        // stop
        template<class F>
        void walk_pem(std::string_view v, F&& f) noexcept(std::is_nothrow_invocable_v<F&, expected<encoding::pem, encoding::error>&>) {
            size_t from = 0;
            while (from < v.size()) {
                size_t begin = pem_line_at(v, from, "-----BEGIN ");
                if (begin == std::string_view::npos) {
                    return;
                }
                size_t after_begin = v.find('\n', begin);
                after_begin = after_begin == std::string_view::npos ? v.size() : after_begin + 1;
                size_t end = pem_line_at(v, after_begin, "-----END ");
                if (end == std::string_view::npos) {
                    return;   // no block from here on has an END
                }
                size_t stop = v.find('\n', end);
                stop = stop == std::string_view::npos ? v.size() : stop + 1;
                auto block = encoding::pem::parse(string(v.data() + begin, stop - begin));   // the block's text, not the whole one
                from = block ? stop : after_begin;
                if (f(block)) {
                    return;
                }
            }
        }

        template<class F>
        void walk_pem(const string& text, F&& f) noexcept(std::is_nothrow_invocable_v<F&, expected<encoding::pem, encoding::error>&>) {
            walk_pem(text.as_string_view(), std::forward<F>(f));
        }

        // Every CERTIFICATE block of the text that parses added to the pool
        // (certificate_pool::append_pem over the text where it lies: a
        // file's bytes as read)
        SGCL_API size_t append_pem(certificate_pool& pool, std::string_view text) noexcept;

        // The system's roots, loaded once and kept for the process: the
        // pool through a root_ptr made on purpose never to be destroyed,
        // so that nothing of it runs at exit
        struct SystemRoots {
            root_ptr<PoolData> pool;
            std::string error;
        };

        SGCL_INLINE_HOT void load_pem_file(certificate_pool& pool, const string& path, bool& found) {
            auto bytes = io::read_file(path);
            if (!bytes) {
                return;
            }
            found = true;
            append_pem(pool, std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
        }

#if defined(__APPLE__)
        // The decisions of the administrator and the user, by the DER
        using KeychainDecisions = std::unordered_map<std::string, int, sgcl::detail::KeyedHash, std::equal_to<>>;

        // The roots of macOS's trust settings (Security.framework): the
        // system's anchors (SecTrustCopyAnchorCertificates), less those an
        // administrator or the user distrusted, with those they trusted for
        // TLS added (SecTrustSettingsCopyCertificates and their settings,
        // the user's over the administrator's over the system's). False
        // when the system's anchors cannot be read: the bundle of files is
        // the fallback then
        SGCL_API bool load_keychain_roots(certificate_pool& pool, const apple::KeychainCalls& calls = apple::KeychainCalls());
#endif

        // The bundle files of Go's list, then the directories: the roots
        // where the system keeps them as PEM
        SGCL_API void load_root_files(certificate_pool& pool, bool from_env);

        // The system's roots: SSL_CERT_FILE or SSL_CERT_DIR when set (the
        // program's choice, on every system); else on macOS the trust
        // settings of the Keychain, and the files when they cannot be read;
        // else the files. The process's: never called on a run's thread of
        // sgcl::sim, whose roots are its machine's, read at each use
        // (x509.cpp's machine_roots; DESIGN 1585)
        SGCL_API SystemRoots* load_system_roots();

        inline const SystemRoots& system_roots() {
            static const SystemRoots* roots = load_system_roots();   // never destroyed
            return *roots;
        }

        // The depth-first search of Go's buildChains: from the leaf, the
        // parents a pool has for the issuer's name (the one whose key id
        // matches first), roots before intermediates; for each, its
        // signature over the child, its own validity and CA constraints;
        // a root ends a chain, which the name constraints and the key
        // usages of the whole chain then check. The first chain that passes
        // is the answer; when none does, the reason is the one of a chain
        // that was complete (name constraints, then key usage), or else of
        // the first parent whose signature verified, as deep as it went,
        // or else of the first signature that did not
        class ChainBuilder {
        public:
            static constexpr size_t max_intermediates = 10;
            static constexpr size_t max_signature_checks = 100;

            SGCL_INLINE_HOT ChainBuilder(const verify_options& o, const PoolData& roots, const PoolData& inter, int64_t now) noexcept
            : _o(o), _roots(roots), _inter(inter), _now(now) {
            }

            SGCL_API expected<x509::chain, error> run(const certificate& leaf);

        private:
            const verify_options& _o;
            const PoolData& _roots;
            const PoolData& _inter;
            int64_t _now;
            vector<certificate> _chain;   // managed: it holds tracked pointers
            std::vector<const CertData*> _data;
            size_t _checks = 0;
            bool _found = false;
            x509::chain _result;
            optional<error> _final;          // why a complete chain failed
            optional<error> _eku;            // the key usage failure, reported after a constraint one

            // The checks of a whole chain
            SGCL_INLINE_HOT expected<void, error> _complete() noexcept {
                ConstraintChecker nc;
                if (auto r = nc.check(_data); !r) {
                    return r;
                }
                return check_key_usages(_data, _o.key_usages);
            }

            // The parents of the last certificate in a pool, by the key ids
            // (the AKID matching the SKID first, then one of them missing,
            // then the rest)
            SGCL_API static void _parents(const PoolData& pool, const CertData& child, std::vector<uint32_t>& out) noexcept;

            // One level of the search: true when a chain was found (in
            // _result); else the error of this level, as Go's buildChains
            // gives it: the first failure of a parent whose signature over
            // the child verified (its own validity, its constraints, or the
            // levels above it), else the first signature that did not
            // verify, else an unknown authority
            SGCL_API expected<void, error> _build() noexcept;

            // A parent whose signature over the last certificate verified
            SGCL_API expected<void, error> _consider(const certificate& cand, const CertData& p, bool root) noexcept;
        };
}
