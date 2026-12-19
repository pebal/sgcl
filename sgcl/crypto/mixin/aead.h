//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/words.h>
#include <sgcl/crypto/error.h>

#include <cstddef>
#include <cstdint>
#include <string>

// The provider of the AEADs (DESIGN 647, 788): what every member of
// family::aead of the module shares (aes_gcm, aes_gcm_siv, aes_ccm, aes_ocb,
// aes_siv, chacha20_poly1305, xchacha20_poly1305), as Go's cipher.AEAD:
// seal and open, each into a new vector or into the caller's buffer, with
// or without additional data. The class supplies the two operations on raw
// bytes and the sizes; the provider checks the contract (the nonce's
// length, the room in the output, the overlap, the largest message) and
// gives the forms. A parameter that takes any of them is
// `const req::declares<family::aead> auto&` (family.h); the class lists the
// family in its own line, the provider declares nothing. The provider in
// the form of MIXINS.md §6: D is the final class, reached by self(); a
// public default constructor, a protected copy (a provider is never taken
// by value; a member's own copy, deleted or defaulted, is unchanged by it).
//
// The contract, a broken one being an exception:
// - the nonce is exactly nonce_size bytes, or one of the lengths the
//   class takes (aes_ccm: 7 to 13) (std::invalid_argument);
// - the output of seal_to holds the plaintext and the tag, the output of
//   open_to the sealed data less the tag (std::length_error);
// - the output is the input itself or does not overlap it at all: the
//   work is done in place when out begins where the input begins
//   (std::invalid_argument for any other overlap);
// - a plaintext is at most max_plaintext_size bytes, or what the class
//   allows under a nonce of its length (std::length_error);
// - the additional data is at most max_aad_size bytes where the class has
//   a limit (aes_gcm_siv: 2^36, RFC 8452 §6) (std::length_error at seal,
//   errc::authentication at open).
//
// A failed open is an error, errc::authentication, and nothing of the
// plaintext is ever left: the tag is computed and compared (in constant
// time) before the first byte is decrypted, and the output's bytes that an
// open would have written are zeroed, so that code which ignores the error
// reads zeros rather than the ciphertext or a part of a forgery's text.
// Where the tag is over the plaintext (aes_gcm_siv, aes_ccm, aes_ocb,
// aes_siv), the bytes are decrypted first and zeroed when the tag does not
// match.
//
// Sealed data is the ciphertext and then the tag, except where the class
// says _tag_first (aes_siv: the SIV in front, RFC 5297 §6); the mixin hands
// the class the ciphertext and the tag apart either way. A class that
// reads the nonce or the additional data after it has written into the
// output (aes_siv's open: the cipher first, then S2V over the plaintext,
// the nonce and the additional data) says _inputs_apart, and an output
// that overlaps either is std::invalid_argument there.
namespace sgcl::inline v1::crypto::mixin {
    template<class D>
    class aead {
    public:
        aead() noexcept = default;

        // Go's Seal with a nil dst: the ciphertext followed by the tag,
        // plaintext.size() + tag_size bytes
        SGCL_INLINE_HOT vector<byte> seal(span<const byte> nonce, span<const byte> plaintext) const {
            return seal(nonce, plaintext, span<const byte>());
        }

        SGCL_INLINE_HOT vector<byte> seal(span<const byte> nonce, span<const byte> plaintext, span<const byte> aad) const {
            _check_seal(nonce, plaintext.size(), aad.size());
            vector<byte> out(plaintext.size() + _tag_length());
            _do_seal(nonce, detail::bytes(plaintext.data()), plaintext.size(), detail::bytes(aad.data()), aad.size(), detail::bytes(out.data()));
            return out;
        }

        // The plaintext, or errc::authentication when the tag does not
        // match (the data, the nonce, the additional data or the key is
        // not the one sealed). The plaintext is the user's data, not key
        // material: a vector<byte>, as seal gives the ciphertext; open_to
        // writes into the caller's own buffer (for a key unwrapped, which
        // the caller then clears).
        [[nodiscard]] SGCL_INLINE_HOT expected<vector<byte>, error> open(span<const byte> nonce, span<const byte> sealed) const {
            return open(nonce, sealed, span<const byte>());
        }

        [[nodiscard]] expected<vector<byte>, error> open(span<const byte> nonce, span<const byte> sealed, span<const byte> aad) const {
            _check_open(nonce);
            const size_t tag = _tag_length();
            if (sealed.size() < tag || uint64_t(sealed.size() - tag) > _max_plaintext(nonce.size()) || _aad_too_long(aad.size())) {
                return unexpected(error(errc::authentication));
            }
            const size_t n = sealed.size() - tag;
            vector<byte> out(n);
            if (!_do_open(nonce, _text(sealed, tag), n, _tag(sealed, n), detail::bytes(aad.data()), aad.size(), detail::bytes(out.data()))) {
                return unexpected(error(errc::authentication));
            }
            return out;
        }

        // Into the caller's buffer, nothing allocated: out holds at least
        // plaintext.size() + tag_size bytes and may be the plaintext itself
        // (sealed in place). The bytes written.
        SGCL_INLINE_HOT size_t seal_to(span<byte> out, span<const byte> nonce, span<const byte> plaintext) const {
            return seal_to(out, nonce, plaintext, span<const byte>());
        }

        size_t seal_to(span<byte> out, span<const byte> nonce, span<const byte> plaintext, span<const byte> aad) const {
            _check_seal(nonce, plaintext.size(), aad.size());
            const size_t n = plaintext.size() + _tag_length();
            if (out.size() < n) {
                throw length_error(std::string(D::_name) + "::seal_to: the output holds fewer bytes than the plaintext and the tag");
            }
            if (detail::inexact_overlap(out.data(), n, plaintext.data(), plaintext.size())) {
                throw invalid_argument(std::string(D::_name) + "::seal_to: the output overlaps the plaintext other than exactly");
            }
            _check_apart(out.data(), n, nonce, aad, "::seal_to");
            _do_seal(nonce, detail::bytes(plaintext.data()), plaintext.size(), detail::bytes(aad.data()), aad.size(), detail::bytes(out.data()));
            return n;
        }

        // Into the caller's buffer: out holds at least sealed.size() -
        // tag_size bytes and may be the sealed data itself (opened in
        // place). The plaintext's length, or errc::authentication with
        // those bytes of out zeroed.
        [[nodiscard]] SGCL_INLINE_HOT expected<size_t, error> open_to(span<byte> out, span<const byte> nonce, span<const byte> sealed) const {
            return open_to(out, nonce, sealed, span<const byte>());
        }

        [[nodiscard]] expected<size_t, error> open_to(span<byte> out, span<const byte> nonce, span<const byte> sealed, span<const byte> aad) const {
            _check_open(nonce);
            const size_t tag = _tag_length();
            if (sealed.size() < tag || uint64_t(sealed.size() - tag) > _max_plaintext(nonce.size()) || _aad_too_long(aad.size())) {
                return unexpected(error(errc::authentication));
            }
            const size_t n = sealed.size() - tag;
            if (out.size() < n) {
                throw length_error(std::string(D::_name) + "::open_to: the output holds fewer bytes than the sealed data less the tag");
            }
            if (detail::inexact_overlap(out.data(), n, sealed.data(), sealed.size())) {
                throw invalid_argument(std::string(D::_name) + "::open_to: the output overlaps the sealed data other than exactly");
            }
            _check_apart(out.data(), n, nonce, aad, "::open_to");
            if (!_do_open(nonce, _text(sealed, tag), n, _tag(sealed, n), detail::bytes(aad.data()), aad.size(), detail::bytes(out.data()))) {
                return unexpected(error(errc::authentication));
            }
            return n;
        }

    protected:
        aead(const aead&) noexcept = default;
        aead& operator=(const aead&) noexcept = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }

        // A class whose tag length is the object's (aes_ccm) says so with
        // _tag_bytes(); one whose nonce may have several lengths with
        // _nonce_fits(n) and the text _nonce_sizes; one whose longest
        // plaintext depends on the nonce's length with _max_plaintext_for(n).
        // The others have the constants tag_size, nonce_size and
        // max_plaintext_size
        SGCL_INLINE_HOT size_t _tag_length() const noexcept {
            if constexpr (requires(const D& d) { d._tag_bytes(); }) {
                return self()._tag_bytes();
            } else {
                return D::tag_size;
            }
        }

        // The class's two operations; a class with nonces of several
        // lengths takes the length after the nonce
        SGCL_INLINE_HOT void _do_seal(span<const byte> nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            if constexpr (requires { D::_nonce_fits(size_t(0)); }) {
                self()._seal(detail::bytes(nonce.data()), nonce.size(), in, n, aad, aad_size, out);
            } else {
                self()._seal(detail::bytes(nonce.data()), in, n, aad, aad_size, out);
            }
        }

        SGCL_INLINE_HOT bool _do_open(span<const byte> nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
            if constexpr (requires { D::_nonce_fits(size_t(0)); }) {
                return self()._open(detail::bytes(nonce.data()), nonce.size(), in, n, tag, aad, aad_size, out);
            } else {
                return self()._open(detail::bytes(nonce.data()), in, n, tag, aad, aad_size, out);
            }
        }

        // Where the ciphertext and the tag lie in sealed data of n bytes of
        // text: the tag after the text, or in front where the class says
        // _tag_first
        SGCL_INLINE_HOT static const unsigned char* _text(span<const byte> sealed, [[maybe_unused]] size_t tag) noexcept {
            if constexpr (requires { D::_tag_first; }) {
                return detail::bytes(sealed.data()) + tag;
            } else {
                return detail::bytes(sealed.data());
            }
        }

        SGCL_INLINE_HOT static const unsigned char* _tag(span<const byte> sealed, [[maybe_unused]] size_t n) noexcept {
            if constexpr (requires { D::_tag_first; }) {
                return detail::bytes(sealed.data());
            } else {
                return detail::bytes(sealed.data()) + n;
            }
        }

        // The output apart from the nonce and the additional data, where
        // the class reads them after writing (_inputs_apart); nothing
        // checked for the others
        SGCL_INLINE_HOT static void _check_apart([[maybe_unused]] const byte* out, [[maybe_unused]] size_t n, [[maybe_unused]] span<const byte> nonce,
                                                 [[maybe_unused]] span<const byte> aad, [[maybe_unused]] const char* op) {
            if constexpr (requires { D::_inputs_apart; }) {
                if (detail::overlap(out, n, nonce.data(), nonce.size()) || detail::overlap(out, n, aad.data(), aad.size())) {
                    throw invalid_argument(std::string(D::_name) + op + ": the output overlaps the nonce or the associated data");
                }
            }
        }

        SGCL_INLINE_HOT static uint64_t _max_plaintext([[maybe_unused]] size_t nonce_size) noexcept {
            if constexpr (requires { D::_max_plaintext_for(size_t(0)); }) {
                return D::_max_plaintext_for(nonce_size);
            } else {
                return D::max_plaintext_size;
            }
        }

        SGCL_INLINE_HOT void _check_nonce(span<const byte> nonce) const {
            self()._check();
            if constexpr (requires { D::_nonce_fits(size_t(0)); }) {
                if (!D::_nonce_fits(nonce.size())) {
                    throw invalid_argument(std::string(D::_name) + ": a nonce of " + std::to_string(nonce.size()) + " bytes, not " + D::_nonce_sizes);
                }
            } else if (nonce.size() != D::nonce_size) {
                throw invalid_argument(std::string(D::_name) + ": a nonce of " + std::to_string(nonce.size()) + " bytes, not " + std::to_string(D::nonce_size));
            }
        }

        // The longest additional data, where the class has a limit
        // (max_aad_size); a class without one costs nothing here
        SGCL_INLINE_HOT static bool _aad_too_long([[maybe_unused]] size_t aad_size) noexcept {
            if constexpr (requires { D::max_aad_size; }) {
                return uint64_t(aad_size) > D::max_aad_size;
            } else {
                return false;
            }
        }

        SGCL_INLINE_HOT void _check_seal(span<const byte> nonce, size_t size, size_t aad_size) const {
            _check_nonce(nonce);
            if (uint64_t(size) > _max_plaintext(nonce.size())) {
                throw length_error(std::string(D::_name) + ": a plaintext longer than the cipher can seal under one nonce");
            }
            if (_aad_too_long(aad_size)) {
                throw length_error(std::string(D::_name) + ": additional data longer than the cipher takes");
            }
        }

        SGCL_INLINE_HOT void _check_open(span<const byte> nonce) const {
            _check_nonce(nonce);
        }
    };
}
