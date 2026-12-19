//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The crypto module (namespace sgcl::crypto): Go's crypto/* written from
// the specifications — digests (MD5, SHA-1, SHA-2, SHA-3, SHAKE, BLAKE2,
// BLAKE3), HMAC, HKDF, PBKDF2, Argon2, scrypt, bcrypt, random bytes from
// the system, constant-time comparison, one-time passwords (HOTP, TOTP);
// the ciphers AES (GCM, GCM-SIV, CCM, CTR, CBC, XTS, KW, CMAC) and ChaCha20 (Poly1305, XChaCha20);
// X25519 and Ed25519; ML-KEM (FIPS 203); ML-DSA (FIPS 204); SLH-DSA
// (FIPS 205); ECDSA and ECDH on P-256, P-384 and P-521; RSA (PKCS #1 v1.5
// and PSS signatures, OAEP); X.509 certificates and the verification of
// their chains; HPKE (RFC 9180); JOSE (JWS, JWE, JWK, JWT); the system's
// keyring (Keychain, Credential Manager, Secret Service); age file
// encryption; XML Signature; COSE and WebAuthn (passkeys). The implementation
// has not been through an independent cryptographic audit.
// README: docs/sgcl/crypto/README.md
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/crypto/aes.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/bcrypt.h>
#include <sgcl/crypto/blake2.h>
#include <sgcl/crypto/blake3.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/ccm.h>
#include <sgcl/crypto/chacha20.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/cmac.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/cose.h>
#include <sgcl/crypto/ctr.h>
#include <sgcl/crypto/ecdsa.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/gcm_siv.h>
#include <sgcl/crypto/siv.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/jades.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/keyring.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/mixin/aead.h>
#include <sgcl/crypto/mixin/private_key.h>
#include <sgcl/crypto/mldsa.h>
#include <sgcl/crypto/mlkem.h>
#include <sgcl/crypto/nonce_counter.h>
#include <sgcl/crypto/ocb.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/otp.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pbkdf2.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/scrypt.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/crypto/slhdsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha3.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/webauthn.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/xades.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/crypto/xts.h>
// IWYU pragma: end_exports
