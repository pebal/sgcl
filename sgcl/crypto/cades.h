//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>

// CAdES baseline signatures (ETSI EN 319 122-1 §6, the levels B-B, B-T, B-LT,
// B-LTA) on CMS: a SignedData of the content (attached, or detached), its
// SignerInfo's signed attributes content-type, message-digest, signing-time,
// signing-certificate-v2 and those the options ask for (mime-type,
// commitment-type-indication, signer-location, signer-attributes-v2,
// signature-policy-identifier); the signature-time-stamp of B-T, the
// certificates and the revocation data (CRLs, OCSP responses of RFC 5940) of
// B-LT in the SignedData, the archive-time-stamp-v3 with its
// ats-hash-index-v3 of B-LTA. esig.h has the options and the report.
namespace sgcl::inline v1::crypto::cades {
    struct verified;

    namespace detail {
        // The bodies of extend and verify over a signature with an owner:
        // the elements read from it are views into its bytes. A null
        // content is extend's (attached) and verify's (no detached content)
        SGCL_API expected<vector<byte>, error> extend_owned(const slice<const byte>& signature, const span<const byte>* content,
                                                            const esig::sign_options& o);
        SGCL_API expected<verified, error> verify_owned(const slice<const byte>& signature, const span<const byte>* content,
                                                        const esig::verify_options& o);
    }

    // What a verification gives
    struct verified {
        vector<esig::report> signatures;         // one per SignerInfo
        vector<byte> content;                    // the attached content (empty for a detached signature)
    };

    // A CAdES signature (a ContentInfo of SignedData, DER) of the content at
    // o.level, the content attached. The key of any kind
    // x509::signing_key takes (a key in a file, a PKCS #12 file's, a
    // token's); the TSA's and the revocation source's errors as they come.
    // std::invalid_argument for a certificate of another key, a level of
    // b_t or above without o.timestamps
    SGCL_API expected<vector<byte>, error> sign(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key,
                                                const esig::sign_options& o = {});

    // The same, the content left out of the SignedData
    SGCL_API expected<vector<byte>, error> sign_detached(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key,
                                                         const esig::sign_options& o = {});

    // The two for a task: the time-stamp and the revocation data awaited,
    // the arguments owned (a key of the module's a view that must outlive
    // the task; a token's key held by its handle)
    SGCL_API async::task<expected<vector<byte>, error>> async_sign(vector<byte> content, x509::certificate signer, x509::signing_key key,
                                                                   esig::sign_options o) noexcept;

    SGCL_API async::task<expected<vector<byte>, error>> async_sign_detached(vector<byte> content, x509::certificate signer, x509::signing_key key,
                                                                            esig::sign_options o) noexcept;

    // The signature raised to o.level, each of its SignerInfos: what is
    // missing added — the signature time-stamp, the validation data, an
    // archive time-stamp (at b_lta again: a renewal). A level below the
    // signature's own changes nothing. A detached signature's content is
    // needed for b_lta (the archive time-stamp's input)
    //
    // A signature in an object with an owner (a vector, a slice, a string)
    // is read where it lies; a span is copied once into a buffer of its own,
    // since the elements read from it are views into the bytes. So for
    // verify and verify_detached
    expected<vector<byte>, error> extend(const req::declares<sgcl::family::bytes> auto& signature, const esig::sign_options& o) {
        return detail::extend_owned(slice<const byte>(signature), nullptr, o);
    }

    // An expected of such an object, passed whole (extend(io::read_file(p),
    // o)), is taken as its value: read as the object is; without a value,
    // bad_expected_access<E> with the error's message, as extend(*e, o) throws
    // (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    expected<vector<byte>, error> extend(const expected<B, E>& signature, const esig::sign_options& o) {
        return cades::extend(signature.value(), o);
    }

    SGCL_API expected<vector<byte>, error> extend(span<const byte> signature, const esig::sign_options& o);

    expected<vector<byte>, error> extend_detached(const req::declares<sgcl::family::bytes> auto& signature, span<const byte> content,
                                                  const esig::sign_options& o) {
        return detail::extend_owned(slice<const byte>(signature), &content, o);
    }

    // An expected of such an object, passed whole
    // (extend_detached(io::read_file(p), c, o)), is taken as its value: read
    // as the object is; without a value, bad_expected_access<E> with the
    // error's message, as extend_detached(*e, c, o) throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    expected<vector<byte>, error> extend_detached(const expected<B, E>& signature, span<const byte> content, const esig::sign_options& o) {
        return cades::extend_detached(signature.value(), content, o);
    }

    SGCL_API expected<vector<byte>, error> extend_detached(span<const byte> signature, span<const byte> content, const esig::sign_options& o);

    SGCL_API async::task<expected<vector<byte>, error>> async_extend(vector<byte> signature, esig::sign_options o) noexcept;

    // Every SignerInfo of the signature (DER or BER) verified, and the level
    // each reaches: errc::verification for a signature, a digest, a binding,
    // a chain or a time-stamp that does not verify, or a level below
    // o.require; errc::malformed for bytes that do not read
    [[nodiscard]] expected<verified, error> verify(const req::declares<sgcl::family::bytes> auto& signature, const esig::verify_options& o = {}) {
        return detail::verify_owned(slice<const byte>(signature), nullptr, o);
    }

    // An expected of such an object, passed whole (verify(io::read_file(p))),
    // is taken as its value: read as the object is; without a value,
    // bad_expected_access<E> with the error's message, as verify(*e) throws
    // (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    [[nodiscard]] expected<verified, error> verify(const expected<B, E>& signature, const esig::verify_options& o = {}) {
        return cades::verify(signature.value(), o);
    }

    [[nodiscard]] SGCL_API expected<verified, error> verify(span<const byte> signature, const esig::verify_options& o = {});

    [[nodiscard]] expected<verified, error> verify_detached(const req::declares<sgcl::family::bytes> auto& signature, span<const byte> content,
                                                            const esig::verify_options& o = {}) {
        return detail::verify_owned(slice<const byte>(signature), &content, o);
    }

    // An expected of such an object, passed whole
    // (verify_detached(io::read_file(p), c)), is taken as its value: read as
    // the object is; without a value, bad_expected_access<E> with the error's
    // message, as verify_detached(*e, c) throws (DESIGN 1079)
    template<class B, class E>
    requires req::declares<B, sgcl::family::bytes>
    [[nodiscard]] expected<verified, error> verify_detached(const expected<B, E>& signature, span<const byte> content, const esig::verify_options& o = {}) {
        return cades::verify_detached(signature.value(), content, o);
    }

    [[nodiscard]] SGCL_API expected<verified, error> verify_detached(span<const byte> signature, span<const byte> content,
                                                                     const esig::verify_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::cades::verified) == 48);
    static_assert(alignof(sgcl::crypto::cades::verified) == 8);
}
#endif
// ABI layout end
