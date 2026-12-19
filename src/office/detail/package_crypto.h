//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the encryption of office
// packages. OOXML's ([MS-OFFCRYPTO] 2.3.4: a compound file holding
// EncryptionInfo and EncryptedPackage; agile read and written, standard
// read) in ooxml_crypto.cpp, OpenDocument's (ODF 1.3/1.4 Part 2, 3.4 and
// 4.4-4.16: each entry encrypted; LibreOffice's whole package in one
// entry) in odf_crypto.cpp. Shared by the spreadsheets here and, later,
// the documents and presentations (the container is the format's)
#include <sgcl/compress/zip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <src/office/detail/package.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/compound_file.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::office::detail {
    // ---- passwords

    // The password as given, checked (UTF-8, at most 255 code points:
    // [MS-OFFCRYPTO] 4.1.3.1, one rule for both formats; 1 at least when
    // writing), copied into memory zeroed when it goes
    expected<crypto::secret_bytes, error> checked_password(span<const byte> utf8, bool writing);

    // The key derivations done (a password's hash chain, a PBKDF2, an
    // Argon2id): the tests' count that no key work was done before a refusal
    uint64_t key_derivations() noexcept;

    void count_key_derivation() noexcept;

    // The PBKDF2 rounds ODF's derivations ran: the tests' and the fuzz
    // harness's measure of the work a call did
    uint64_t pbkdf2_rounds() noexcept;

    void count_pbkdf2_rounds(uint64_t n) noexcept;

    // ---- OOXML ([MS-OFFCRYPTO] 2.3.4)

    // Whether a compound file holds an encrypted OOXML package (an
    // EncryptionInfo stream)
    bool ooxml_encrypted(const encoding::compound_file& f);

    // The plain package of an encrypted one: agile (2.3.4.10-15) or
    // standard (2.3.4.5-9) encryption; password null: password_required
    // once the encryption is known to be one that is read. *authenticated
    // (when given) says whether the package's HMAC was checked (agile
    // with dataIntegrity, 2.3.4.14) before it was returned
    expected<vector<byte>, error> ooxml_decrypt(const encoding::compound_file& f, const crypto::secret_bytes* password, const password_limits& l,
                                                uint64_t max_package, bool* authenticated = nullptr);

    // The answer of a password the key's verifier refuses (2.3.4.9,
    // 2.3.4.13). A package no HMAC authenticated (standard encryption,
    // agile without dataIntegrity) gives the same answer for every failure
    // of what its decrypted bytes hold — the zip, a part's XML, a cell, a
    // limit — so that nothing tells a change of its ciphertext from a wrong
    // password (RULES pitfall 32); its words say so
    error ooxml_wrong_password(bool authenticated);

    // An agile writer's keys, made from the password at once (the hash
    // chain of spin_count rounds), kept in plain memory until the package
    // is encrypted: the intermediate key, the HMAC key, the XML's parts
    struct AgileKeys;

    struct AgileKeysDeleter {
        void operator()(AgileKeys* k) const noexcept;
    };

    using AgileKeysPtr = std::unique_ptr<AgileKeys, AgileKeysDeleter>;

    AgileKeysPtr agile_keys(const crypto::secret_bytes& password, uint32_t spin_count);

    // The compound file of a package: framed holds 8 bytes, then the
    // package (package_size bytes), and is encrypted in place (2.3.4.15:
    // segments of 4096 bytes); the file written to out, or its bytes
    expected<void, error> agile_write(const AgileKeys& k, vector<byte>&& framed, uint64_t package_size, const io::writer& out);

    expected<vector<byte>, error> agile_bytes(const AgileKeys& k, vector<byte>&& framed, uint64_t package_size);

    // ---- OpenDocument

    // One encrypted entry as the manifest describes it (4.4-4.16)
    struct OdfEncryption {
        std::string algorithm;          // 4.16.1
        std::vector<uint8_t> iv;        // 4.16.5
        std::string checksum_type;      // 4.16.3; empty: none
        std::vector<uint8_t> checksum;
        std::string start_key;          // 4.16.6 (default SHA1)
        uint32_t start_key_size = 20;   // 4.16.7
        std::string derivation;         // 4.16.9
        std::vector<uint8_t> salt;      // 4.16.12
        uint64_t iterations = 0;        // 4.16.8
        uint32_t key_size = 16;         // 4.16.7
        uint64_t argon2_passes = 0;     // LibreOffice's loext:argon2-iterations, -memory, -lanes
        uint64_t argon2_memory = 0;
        uint64_t argon2_lanes = 0;
    };

    struct OdfEntry {
        std::string path;
        std::string media_type;
        uint64_t size = 0;              // manifest:size, the plain size of an encrypted entry
        bool has_size = false;
        std::unique_ptr<OdfEncryption> encryption;
    };

    // The manifest's entries (META-INF/manifest.xml), in its order
    expected<std::vector<OdfEntry>, error> odf_manifest(const compress::zip::archive& z, const PartLimits& l);

    // The keys of one package's entries: derived once a parameter set
    // (start key, derivation, salt), the work bounded over the package
    class OdfKeys;

    // An encrypted entry's stored bytes decrypted: its deflated plain bytes
    // (the checksum checked, 4.16.3); wrong_password for a checksum, a
    // padding or a tag that does not match. An entry no tag authenticates
    // (AES-CBC) is also inflated exactly here (inflate_exact over all its
    // decrypted bytes, the stream ending where the padding starts), into
    // *plain when given, else counted; its padding, checksum and inflate
    // all run whatever the others gave, the one answer after them (review
    // R1: a padding that failed returned before the checksum and the
    // inflate, a time apart from one that read)
    expected<vector<byte>, error> odf_decrypt_entry(OdfKeys& keys, const OdfEntry& e, span<const byte> stored, const PartLimits& pl, vector<byte>* plain);

    // The work odf_decrypt_entry did, counted for the tests (white box):
    // AES-CBC blocks decrypted, bytes given to the checksum's digest, bytes
    // given to the exact inflate
    struct OdfWork {
        uint64_t blocks = 0;
        uint64_t hashed = 0;
        uint64_t inflated = 0;
    };
    OdfWork odf_work() noexcept;

    // After a decryption that nothing authenticated (AES-CBC: a checksum of
    // the first 1 KiB at most, 4.16.3; no tag), every failure of what the
    // entry's bytes hold — the padding, the checksum, the inflate of its
    // bytes, the part they make of the wrong structure, a limit they pass —
    // is this one answer: wrong_password at the entry, one message, no
    // place and no byte of the plaintext (RULES pitfall 32; module review
    // C1: the padding told itself apart from an inflate's corrupt, 16 of
    // 256 values of a last byte). An entry under AES-GCM is authenticated
    // by its tag before anything reads it: its failures stay apart
    error odf_wrong_password(std::string_view part);

    // Whether an entry's cipher authenticates its bytes (AES-GCM's tag)
    bool odf_authenticated(const OdfEntry& e) noexcept;

    // An unauthenticated entry's deflated bytes inflated whole and exactly:
    // its last block ending at its last byte (a byte after it refused: the
    // one-shot inflate passes over what follows the stream, which made a
    // valid padding with blocks appended after the stream open the package
    // and an invalid one refuse it), at most `limit` bytes made, as many
    // as `size` when given (the manifest's). keep: the bytes made, in
    // *keep; else only counted through a window of 96 KiB. ends_at: the
    // stream given more bytes than it holds (an entry's padding after it)
    // must end at that offset, not at the span's end. nullopt for any
    // failure, which the caller answers by odf_wrong_password
    optional<uint64_t> inflate_exact(span<const byte> deflated, uint64_t limit, optional<uint64_t> size, vector<byte>* keep,
                                     optional<size_t> ends_at = nullopt);

    // A package whose manifest says it is encrypted, opened: the whole
    // package form decrypted and inflated into `inner` (one level only),
    // or the per-entry form's parts the readers use decrypted into `parts`
    // (their deflated bytes, inflated when read)
    struct OdfDecrypted {
        bool whole = false;             // the whole package form: inner holds it
        bool authenticated = false;     // the whole package form under AES-GCM (LibreOffice's): its tag checked
        vector<byte> inner;             // the whole package's plain zip, when that form
        struct Part {
            std::string name;
            vector<byte> deflated;        // a workbook's part: inflated when read (empty when plain holds it)
            vector<byte> plain;           // decrypt_package's unauthenticated entry, inflated exactly at its decryption
            uint64_t size = 0;
            bool has_size = false;        // manifest:size given (size is it)
            bool authenticated = false;   // under AES-GCM; else its failures are odf_wrong_password's
            bool inflated = false;        // plain holds the entry (every_part, unauthenticated)
        };
        vector<Part> parts;             // sorted by name
    };

    // (archive_bytes: the bytes of the zip as the caller holds them, which
    // bound the entries' bytes the derivation budget counts)
    expected<OdfDecrypted, error> odf_open_encrypted(const compress::zip::archive& z, uint64_t archive_bytes, const std::vector<OdfEntry>& manifest, const PartLimits& pl,
                                                     const crypto::secret_bytes* password, const password_limits& l, bool every_part);

    // Whether a manifest declares an encrypted entry
    bool odf_any_encrypted(const std::vector<OdfEntry>& manifest) noexcept;

    // An ODF writer's keys, derived from the password at once: the whole
    // package form's key (Argon2id), or the per-entry form's key of each
    // part the writer makes (PBKDF2, a salt each)
    struct OdfWriteKeys;

    struct OdfWriteKeysDeleter {
        void operator()(OdfWriteKeys* k) const noexcept;
    };

    using OdfWriteKeysPtr = std::unique_ptr<OdfWriteKeys, OdfWriteKeysDeleter>;

    OdfWriteKeysPtr odf_write_keys(const crypto::secret_bytes& password, odf_encryption form, uint32_t iterations, size_t parts);

    // A plain ODF package's bytes encrypted as the keys say: the new
    // package to out, or its bytes
    expected<void, error> odf_encrypt(OdfWriteKeys& k, const slice<const byte>& package, const io::writer& out);

    // A part of an ODS book opened: a part the per-entry form decrypted at
    // open (inflated as it is read, under the limits), else the zip's
    struct BookData;

    expected<optional<PartStream>, error> open_book_part(const BookData& b, std::string_view name);

    // A reader of bytes in memory, kept alive by it
    class BytesReader {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit BytesReader(const vector<byte>& data) noexcept
        : _data(data) {
        }

        expected<size_t, io::error> read(span<byte> b);

    private:
        vector<byte> _data;
        size_t _at = 0;
    };

    // ---- the writers' sink: the plain package kept until close

    // An io::writer's target appending to a vector, with `front` bytes kept
    // before the first byte written (agile's StreamSize)
    class VectorSink {
    public:
        using families = sgcl::families<io::family::writer>;

        explicit VectorSink(size_t front)
        : data(front) {
        }

        expected<size_t, io::error> write(span<const byte> b);

        vector<byte> data;
    };
}
