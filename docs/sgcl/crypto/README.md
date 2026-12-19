[sgcl](../README.md) › crypto

# sgcl::crypto

```cpp
#include <sgcl/crypto.h>   // namespace sgcl::crypto
```

Cryptography: what Go has in `crypto/md5`, `crypto/sha1`, `crypto/sha256`, `crypto/sha512`, `crypto/sha3`, `crypto/hmac`,
`crypto/hkdf`, `crypto/pbkdf2`, `crypto/rand`, `crypto/subtle`, `crypto/aes`, `crypto/cipher`,
`golang.org/x/crypto/chacha20poly1305`, `golang.org/x/crypto/blake2b`, `blake2s`, `argon2`, `scrypt`, `bcrypt` and `xts`,
`crypto/ecdh`, `crypto/ecdsa`, `crypto/ed25519`, `crypto/mlkem`, `crypto/mldsa`, `crypto/rsa`, `crypto/hpke` and
`crypto/x509`, with age (filippo.io/age), OpenPGP (RFC 9580) and a sealer of a program's own data (Google Tink's
keysets) beside them: the digests and the hash ids, HMAC, HKDF and PBKDF2, random bytes for keys and nonces, BLAKE2 and
BLAKE3, the password hashes Argon2, scrypt and bcrypt, one-time passwords (HOTP, TOTP), comparison in constant time, the
AEADs (AES-GCM, AES-GCM-SIV, AES-SIV, AES-CCM, AES-OCB, ChaCha20-Poly1305) and the bare ciphers and modes under them (CBC, CTR, XTS, CMAC, key wrap), key agreement (X25519, X448, ECDH on P-256, P-384 and P-521, ML-KEM), signatures
(Ed25519, Ed448, ECDSA, RSA, ML-DSA, SLH-DSA), X.509 certificates with the verification of their chains, HPKE, and JOSE (JWS,
JWE, JWK, JWT), which Go has only outside its standard library. The module depends on [core](../core/README.md), on
[hash](../hash/README.md), whose shape of a hasher its digests take (`update`, `value`, `of`, `copy_from`), and, for
X.509, on [io](../io/README.md) (the system's roots from their files), [time](../time/README.md) (a certificate's
validity), [encoding](../encoding/README.md) (PEM) and [async](../async/README.md) (the pool's forms for a task,
Argon2's lanes). [net::tls](../net/tls/README.md) takes its TLS 1.3 from here. The index of the whole interface is [the
modules](../README.md).

The idea the module rests on is that what comes with data is a value and what is secret never lies where the
collector leaves it. A tag that does not match, a key that cannot be one, DER that cannot be read are an
`expected<T, crypto::error>`; a broken contract of the program is an exception. A key holds its bytes in itself,
moves rather than copies, and overwrites them when it goes; a secret of a length known only when the program runs
is a `secret_bytes`, in a block zeroed before it is freed and when it grows: neither the collector nor `free` zeroes
what it takes back, so a secret lives only in a form that zeroes its own bytes. Nothing that depends on a secret
chooses a branch or an address.

**The implementation has not been through an independent cryptographic audit.** Every algorithm is written from
its specification (FIPS 180-4, 197, 198-1, 202, 203, 186-5, SP 800-38A to 38E, IEEE 1619, RFC 1321, 3610, 4493, 5869, 6979, 7253, 7748, 8017,
8018, 8032, 8410, 8439, 8452, 5280, 6125, 7515 to 7519, 7638, 8037, 9180, 9580, SEC 1, X.690) and held in the tests to the specifications' vectors and, on random
data, to OpenSSL 3 and Go (OpenPGP to Sequoia's `sq` and GnuPG); OpenSSL, Go, Python, `sq` and GnuPG are the tests'
oracles and nothing more.

## The rules

**Errors.** What comes with data and may be wrong is an [expected](../core/expected/README.md) whose error is a
[crypto::error](error/README.md): a tag that does not match (`errc::authentication`, and nothing more said), a key read
from bytes that cannot be one (`invalid_key`), a signature that is not one in form (`invalid_signature`), DER that
cannot be read (`malformed`, with the offset), another algorithm's key (`unsupported`), a chain that does not
verify (`verification`, with its [x509::reason](x509-reason.md)); it declares [family::error](../core/family/error.md), the family of
the library's errors. A broken contract of the program — a key of the
wrong length written into it, a nonce of the wrong size, an output buffer too small, a key used after it was moved
from — is an exception, `std::invalid_argument`, `std::length_error` or `std::logic_error`, as everywhere in the
library; each type's `from_key` or `from_bytes` is the form for a key that comes with data.

**Checked before `[[nodiscard]]` is ignored.** Every verification and every open is `[[nodiscard]]` — each function
named `verify…` or `open…` (`verify_detached`, `verify_message`, `verify_token`, webauthn's `verify_registration` and
`verify_authentication`, `open_to`, `open_stream`, a PKCS #11 module's `open`) — and so is `constant_time::equal`: a
verification whose result is dropped is a hole. A tool holds the rule: code E12 of
[lint_rules_grep](../../tools/lint_rules_grep.md) finds a public function of those names without the attribute.
`open` of AES-GCM, ChaCha20-Poly1305 and XChaCha20-Poly1305 checks the tag before a byte is decrypted; AES-CCM,
AES-GCM-SIV, AES-SIV and AES-OCB, whose tag is over the plaintext, decrypt first. Each zeroes what it would have written
when the tag does not match, before it returns: nothing of a forgery's text is handed out.

**A secret lives only in a form that zeroes its bytes when it lets go of them.** Neither the collector nor `free`
zeroes the memory it takes back: a block keeps its bytes until it is given out again, wherever it lies. So nothing
the module holds or gives that is a secret goes into a `string`, a `vector<byte>` or an array nobody zeroes, and a
holder that outlives the use zeroes the secret when its work ends, not in a destructor the collector runs later.
Four forms carry secrets:

- [secret\<N\>](secret/README.md), a length known when the program is compiled: a shared secret, a private scalar, a key.
- [secret_bytes](secret_bytes/README.md), a length known only when it runs, in 64 bytes of its own and past them in a
  block that is zeroed before it is freed (and when it grows): what `hkdf` and `pbkdf2` derive, SHAKE's output,
  `random::secret(n)`, every private key's `to_pkcs8_der`, `to_sec1_der` and `to_pkcs1_der`, and a key file read by
  [read_secret](read_secret.md). It is move-only; `clone()` is the copy by name.
- [secret_text](secret_text/README.md), a secret that is text — a password, a passphrase, a token, an API secret — in
  the storage of `secret_bytes`: made from a literal or a view, read where it is used through `as_string_view()`,
  never a `string` (it declares no family: nothing of the library that keeps text takes it); what
  [read_password](read_password.md) gives, and the module's text that holds a key: every private key's `to_pem`, a
  JWK's `to_pem` and `to_private_json`, an OpenPGP key's `to_armor` and an age identity's `to_secret_text`. What is
  sealed under a password or a passphrase (`to_pem(password)`, `to_armor(passphrase)`) is ciphertext, no secret, a
  `string`. An options struct that holds one copies it when the struct is copied, each copy zeroed when it goes; the
  secret alone is copied only by `clone()`.
- The `_to` forms, which write into the program's own buffer: `derive_to`, `open_to`, `read_to`,
  `decrypt_oaep_to`.

A plaintext is not a secret: what an AEAD's `open` and `open_random` give and what `rsa::private_key::decrypt_oaep`
decrypts is the user's data, a `vector<byte>`; a key unwrapped goes through `open_to` or `decrypt_oaep_to` into a
buffer the program clears (a `secret_bytes`).

A key object holds its bytes in itself (no allocation): the round keys, the seed, the scalar. It is move-only, and
its destructor and a move out of it overwrite those bytes with stores the compiler cannot remove. So a key and a
`secret_bytes` belong on the stack or in a `unique_ptr`; in a managed object they would stay in memory until the
collector's cycle found the object dead. Private keys read from PEM go the same way: `from_pem` takes bytes and
decodes their base64 straight into a `secret_bytes`, and a key file is read by `read_secret` and handed to
`from_pem` without passing through managed memory. So do [net::tls](../net/tls/README.md)'s identity (its key's PEM) and
the password of [compress::sevenzip](../compress/sevenzip-options.md).

A handle that keeps keys for as long as it is held — [sealer](sealer/README.md),
[jose::jwk](jose-jwk/README.md) and [jose::jwk_set](jose-jwk_set/README.md),
[openpgp::secret_key](openpgp-secret_key/README.md), [pkcs12](pkcs12/README.md) — has `close()`, the end of its work:
the keys are zeroed then, for every copy of the handle, not when the collector takes its state. After it an operation
with an `expected` answers `errc::closed`, and one without throws `std::logic_error`; a file's key taken by
[pkcs12::signing_key](pkcs12/signing_key.md) holds the file, and every signing function answers `errc::closed` for it.

The tests hold the rule. After a TLS exchange and a 7z archive read with a password, the managed pages are
searched: none holds the key, a traffic secret or the password. The exports and imports of every key take no
managed page over thousands of calls, and every block a `secret_bytes` frees is zero.

**Nonces.** An AEAD's nonce must never repeat under one key: a repeated nonce under AES-GCM gives away the
authentication key, and under both AEADs the XOR of the two plaintexts. Where the two sides count their messages,
a [nonce_counter](nonce_counter/README.md) makes the nonces and refuses to wrap. Random nonces are safe only with 24 bytes:
[xchacha20_poly1305](xchacha20_poly1305/README.md)'s `seal_random` draws one and writes it in front. Twelve random bytes
(AES-GCM, ChaCha20-Poly1305) are safe for about 2^32 messages under one key, as SP 800-38D says, and not beyond.

**Passwords.** [pbkdf2](pbkdf2/README.md) derives a key from a password (a file's encryption key, a protocol that names
it). It is not the way to store passwords: it costs an attacker's graphics card as little as it costs the server,
and a password hash for storage wants one that costs memory: [argon2](argon2/README.md), whose `generate` and `verify`
keep a password as a PHC string, Argon2id by default. [scrypt](scrypt/README.md) is the other memory-hard key
derivation, for the formats that name it, and [bcrypt](bcrypt/README.md) reads and writes OpenBSD's hashes, which
many systems have.

**Families.** Types that do the same thing the same way say so in one line in their body,
`using families = sgcl::families<…>;`, naming tags of `crypto::family` ([the families of crypto](family/README.md)),
and a function that takes any of them asks for the family by [req::declares](../core/req/declares.md): the private
keys ([private_key](family/private_key.md), their PEM and sealed forms written once by the provider
[mixin::private_key](mixin/private_key/README.md)), the public keys ([public_key](family/public_key.md)), the keys
that sign and verify ([signer](family/signer.md), [verifier](family/verifier.md): `sign(message)` and
`verify(message, signature)` on every kind, from Ed25519 to ML-DSA and SSH's keys, and a key on a PKCS #11 token,
whose `sign(message)` gives an `expected`), the key agreements ([key_agreement](family/key_agreement.md)), the two
halves of a KEM ([encapsulator](family/encapsulator.md), [decapsulator](family/decapsulator.md)), the AEADs
([aead](family/aead.md), their forms written once by the provider [mixin::aead](mixin/aead/README.md)) and the stream
ciphers ([stream_cipher](family/stream_cipher.md)). Membership is nominal: a type passes because it declared itself
and meets the family's contract, and a type that did not is refused in one line at the call. Every family is static:
a function takes the full class, `const req::declares<crypto::family::signer> auto&`, and the call is the class's
own, with nothing made at it. age's [writer](age-writer/README.md) is a member of io's family of the streams that
close, [io::family::closer](../io/family/closer.md), beside `io::family::writer`. A protocol that knows only some
kinds takes the family with the kinds it signs with, and another kind does not compile there, a key of the program's
own among them: [tls::identity::from_key](../net/tls/identity/from_key.md) takes the six that TLS 1.3 signs with and
a key on a token, an ML-DSA key not.

**Constant time.** Nothing that depends on a secret chooses a branch or an address: the AES S-box is the processor's
or computed bitsliced, never a table; the curves' ladders and table scans go through masks; the inverses are Fermat's
(RSA's one inverse, of its blinding factor, is taken of a product with a second random number); RSA's private
operation runs blinded and CRT over words of a width fixed by the key; tags are compared by
[constant_time::equal](constant_time/equal.md); the base64, base32, bech32 and hex of a secret (a private key's PEM,
an OpenPGP secret key's armor, an OTP secret, an age identity, and in [net](../net/README.md) a TSIG key, SCRAM's
stored keys, the SSE-C key, a webhook's secret, Basic's and the mail protocols' credentials, an NKEY seed, an ACME
account's MAC key, a session id, a CSRF token and the MAC its check makes, a CSP nonce, a PKCE verifier, an OpenID
request's state and nonce, Digest's HA1, the signature sigv4 makes to verify a request) are read and written by sums
of masks, never through a table a character or a value indexes; only the text's structure chooses a branch: line
endings and white space (the armor's spaces and tabs, an OTP secret's spaces), padding, bech32's separator and its
range of printable characters, the length. What is public — a length, a public key, whether a verification passed —
may take its own time. The tests measure the claim with dudect, on this machine only, for the curves, RSA and an age
identity. A series cannot show a table read whose lines stay in the cache, nor a branch whose cost is below the noise
of its timer: the series of a key's PEM and of the refusal of an OpenPGP message for its MDC run too, but they would
not show the leaks they guard against. There, as for the rest, the machine code has been read for branches and loads
that depend on data.

### Two roads: the processor's instructions and plain C++

On arm64 the module runs on the processor's own instructions: SHA-1 and SHA-256 (`FEAT_SHA1`, `FEAT_SHA256`),
SHA-512 and SHA-3 (`FEAT_SHA512`, `FEAT_SHA3`), AES (`AESE`, `AESMC`) and GHASH (`PMULL`), and NEON for ChaCha20
and the base64 of a secret.
Everywhere else, and in a build with `SGCL_CRYPTO_PORTABLE` defined, every algorithm has a body in plain C++ that
gives the same bytes, in constant time too: AES bitsliced, GHASH on integer products — correct and constant-time,
and two orders of magnitude slower than the instructions. The tests run every vector on both roads
(`tests_crypto` and `tests_crypto_portable`). A program is built with one setting of the macro throughout.

No build flag is needed for the fast roads. Their bodies are compiled on every target with a target attribute, and
the processor is asked once, at the first call, which instructions it has (`sysctlbyname` on macOS, `getauxval` on
Linux, `cpuid` on x86-64): so a program built for plain `armv8-a` or plain x86-64 still uses the instructions where
the processor has them, and takes the portable road where it has not. Where the target itself promises the
instructions, as Apple's does, the question folds away at compile time. A cipher's road is chosen with its key,
from the processor alone.

| Algorithm | On arm64 | On x86-64 |
|---|---|---|
| AES (GCM, GCM-SIV, OCB, CTR, XTS, CBC decryption), GHASH, POLYVAL | AESE/AESMC and PMULL, eight blocks at a time | AES-NI and PCLMULQDQ, eight blocks at a time |
| AES (CBC encryption, CMAC, key wrap) | AESE/AESMC, one block after another, the round keys in registers | AES-NI, the same |
| AES-CCM | the counter blocks eight at a time in the loop of the CBC-MAC's chain | AES-NI, the same |
| MD5 | portable: no processor has an instruction for it | portable |
| BLAKE3 | NEON, four chunks, parents or output blocks at a time | SSE2, four at a time; AVX2, eight |
| Argon2 | NEON with XAR (SHA-3 extension), two permutations side by side | SSE2; AVX2, a row of the permutation a register |
| BLAKE2, scrypt, bcrypt | portable: the vector paths were measured slower | portable |
| SHA-1, SHA-256 | the SHA1/SHA256 instructions | SHA-NI; without it, AVX2 and BMI2: the message schedule four words a vector |
| SHA-512 | the SHA512 instructions | AVX2 and BMI2: the message schedule four words a vector |
| SHA-3, SHAKE | the SHA3 instructions; independent states (ML-KEM, ML-DSA, SLH-DSA) two at a time | portable; independent states four at a time on AVX2 |
| ML-KEM, ML-DSA (the transform and its products) | NEON, eight or four coefficients a vector | ML-KEM SSE2, eight coefficients; ML-DSA AVX2, eight |
| ChaCha20 | NEON, four and eight blocks | SSE2, four blocks; AVX2, eight |
| Poly1305 | 64-bit multiplications; NEON, eight blocks a step from 16 blocks on; in a seal of 1 KiB and more, between ChaCha20's rounds | 64-bit multiplications; AVX2, four blocks side by side from 16 blocks on |
| P-256, P-384, P-521 | 64-bit multiplications with their high halves (UMULH) | the same (MUL) |
| Ed448, X448 | 64-bit multiplications of 56-bit limbs, the prime's own Karatsuba | the same |

On x86-64 the SHA-NI road is compiled but not yet run on a processor that has it (the machines this is built on
emulate x86-64 without it); until it is, it is unverified, and the x86 machine closes it. The AVX2 roads run under the
emulation and agree with the portable code there; their speed is measured on the x86 machine. AES-NI, PCLMULQDQ and
the SSE2 roads pass every vector of the suite.

## Functions

| Function | Header | Description |
|---|---|---|
| [block_size](block_size.md) | `hash_id.h` | the block of the digest a `hash_id` names, in bytes: what HMAC pads its key to |
| [cades::async_extend](cades-async_extend.md) | `cades.h` | extend as a task |
| [cades::extend](cades-extend.md) | `cades.h` | a CAdES signature raised to a level: time-stamp, validation data, archive time-stamp |
| [cades::extend_detached](cades-extend_detached.md) | `cades.h` | a detached CAdES signature raised to a level, its content given |
| [cades::sign, async_sign](cades-sign.md) | `cades.h` | a CAdES signature (ETSI EN 319 122-1) of the content at a level, attached; as a task |
| [cades::sign_detached, async_sign_detached](cades-sign_detached.md) | `cades.h` | a CAdES signature of the content at a level, detached; as a task |
| [cades::verify](cades-verify.md) | `cades.h` | every SignerInfo of a CAdES signature verified, the level each reaches |
| [cades::verify_detached](cades-verify_detached.md) | `cades.h` | a detached CAdES signature verified over its content |
| [constant_time::equal](constant_time/equal.md) | `constant_time.h` | whether two runs of bytes are the same, every byte read whatever they hold: Go's `subtle.ConstantTimeCompare` |
| [crypto_category](crypto_category.md) | `error.h` | the `std::error_category` of the module's codes |
| [digest](digest.md) | `hash_id.h` | the digest of bytes by the algorithm a `hash_id` names |
| [digest_file, async_digest_file](digest_file.md) | `hash_id.h` | the digest of a whole file by the algorithm a `hash_id` names, read a block at a time |
| [digest_size](digest_size.md) | `hash_id.h` | the length of the digest a `hash_id` names, in bytes |
| [hpke::open](hpke-open.md) | `hpke.h` | the message of a single-shot HPKE seal: Go's `hpke.Open` |
| [hpke::seal](hpke-seal.md) | `hpke.h` | one message sealed to an HPKE public key, enc in front: Go's `hpke.Seal` |
| [jades::async_extend](jades-async_extend.md) | `jades.h` | extend as a task |
| [jades::extend](jades-extend.md) | `jades.h` | a JAdES signature raised to a level: sigTst, anyValData, arcTst |
| [jades::extend_detached](jades-extend_detached.md) | `jades.h` | a detached JAdES signature raised to a level, its payload given |
| [jades::sign, async_sign](jades-sign.md) | `jades.h` | a JAdES signature (ETSI TS 119 182-1) of the payload at a level: a JWS; as a task |
| [jades::sign_detached, async_sign_detached](jades-sign_detached.md) | `jades.h` | a JAdES signature of the payload at a level, detached; as a task |
| [jades::verify](jades-verify.md) | `jades.h` | every signature of a JAdES serialization verified, the level each reaches |
| [jades::verify_detached](jades-verify_detached.md) | `jades.h` | a detached JAdES signature verified over its payload |
| [keyring::get](keyring-get.md) | `keyring.h` | the secret of a service and an account in the system's keyring |
| [keyring::remove](keyring-remove.md) | `keyring.h` | the item of a service and an account removed from the system's keyring |
| [keyring::set](keyring-set.md) | `keyring.h` | a secret stored in the system's keyring under a service and an account |
| [make_error_code](make_error_code.md) | `error.h` | an `errc` as a `std::error_code` of the module's category |
| [openpgp::decrypt](openpgp-decrypt.md) | `openpgp.h` | the plaintext of an OpenPGP message for one of the secret keys, its signatures checked |
| [openpgp::decrypt_stream](openpgp-decrypt_stream.md) | `openpgp.h` | an OpenPGP message of any size decrypted as it is read, one chunk of memory |
| [openpgp::decrypt_with_password](openpgp-decrypt_with_password.md) | `openpgp.h` | the plaintext of an OpenPGP message encrypted under a password |
| [openpgp::encrypt](openpgp-encrypt.md) | `openpgp.h` | data encrypted to OpenPGP certificates (PKESK v6, SEIPD v2), signed or not |
| [openpgp::encrypt_stream](openpgp-encrypt_stream.md) | `openpgp.h` | data of any size encrypted to certificates as it is read |
| [openpgp::encrypt_with_password](openpgp-encrypt_with_password.md) | `openpgp.h` | data encrypted under a password (SKESK v6, Argon2) |
| [openpgp::sign](openpgp-sign.md) | `openpgp.h` | data signed: a detached signature, an inline-signed or a cleartext-signed message |
| [openpgp::verify](openpgp-verify.md) | `openpgp.h` | detached OpenPGP signatures over data checked against certificates |
| [openpgp::verify_message](openpgp-verify_message.md) | `openpgp.h` | an inline-signed or cleartext-signed message read and its signatures checked |
| [pkcs8::decrypt](pkcs8-decrypt.md) | `pkcs8.h` | the PrivateKeyInfo of an EncryptedPrivateKeyInfo under its password, in plain memory |
| [pkcs8::encrypt](pkcs8-encrypt.md) | `pkcs8.h` | a PrivateKeyInfo sealed under a password: PBES2, PBKDF2 or scrypt, AES-256-CBC |
| [random::bytes](random/bytes.md) | `random.h` | random bytes that are not a secret: a salt, a nonce, an id; Go's `crypto/rand` |
| [random::fill](random/fill.md) | `random.h` | the program's buffer filled with random bytes |
| [random::secret](random/secret.md) | `random.h` | random bytes that are a secret, in a `secret_bytes`: a key, a seed |
| [read_password](read_password.md) | `read_secret.h` | a password typed on the terminal, its echo off, into a `secret_text` |
| [read_secret](read_secret.md) | `read_secret.h` | a file's bytes as a secret, never through managed memory: a key's PEM, a password |
| [secure_zero](secure_zero.md) | `secure_zero.h` | zeros over a buffer that held a secret, which the compiler cannot drop |
| [tsp::local_stamper](tsp-local_stamper.md) | `tsp.h` | a stamper answering from respond(): a TSA in the program |
| [tsp::respond](tsp-respond.md) | `tsp.h` | a time-stamp response for a request: the TSA's side |
| [x509::create_certificate](x509-create_certificate.md) | `x509.h` | a certificate of a template, issued by a CA or self-signed: Go's `x509.CreateCertificate` |
| [x509::create_certificate_request](x509-create_certificate_request.md) | `x509.h` | a certificate request (PKCS #10) of a template: Go's `x509.CreateCertificateRequest` |
| [xades::async_extend](xades-async_extend.md) | `xades.h` | extend as a task |
| [xades::extend](xades-extend.md) | `xades.h` | a XAdES-signed document raised to a level: SignatureTimeStamp, validation data, ArchiveTimeStamp |
| [xades::extend_detached](xades-extend_detached.md) | `xades.h` | a detached XAdES signature raised to a level, its data given |
| [xades::sign_detached, async_sign_detached](xades-sign_detached.md) | `xades.h` | a XAdES signature over data kept elsewhere; as a task |
| [xades::sign_enveloped, async_sign_enveloped](xades-sign_enveloped.md) | `xades.h` | a document with an enveloped XAdES signature (ETSI EN 319 132-1) at a level: KSeF's, ePUAP's; as a task |
| [xades::sign_enveloping, async_sign_enveloping](xades-sign_enveloping.md) | `xades.h` | a XAdES signature that holds the data; as a task |
| [xades::verify](xades-verify.md) | `xades.h` | a XAdES signature verified, its level, the nodes it covers |
| [xades::verify_detached](xades-verify_detached.md) | `xades.h` | a detached XAdES signature verified over its data |

## Classes

The namespaces of the public-key algorithms, each a page with its types and what they share, and the page on
ECDSA, which the private keys of the three NIST curves sign by:

| Namespace | Header | Description |
|---|---|---|
| [age](age.md) | `age.h` | age-encryption.org/v1: files encrypted to X25519 and SSH keys or a passphrase, as streams; filippo.io/age |
| [cades](cades.md) | `cades.h` | CAdES (ETSI EN 319 122-1): advanced electronic signatures on CMS at levels B-B to B-LTA; qualified `.p7s` |
| [cms](cms.md) | `cms.h` | CMS (RFC 5652): data signed and encrypted to certificates, what S/MIME, firmware and PDF signatures carry |
| [constant_time](constant_time/README.md) | `constant_time.h` | comparison that does not tell how much of a tag was right |
| [cose](cose.md) | `cose.h` | COSE (RFC 9052): COSE_Key and COSE_Sign1, ES256/384/512, EdDSA, RS256, PS256; WebAuthn's, CWT's |
| [ecdsa](ecdsa.md) | `ecdsa.h` | how the NIST curves sign and verify: hedged RFC 6979 nonces, DER and raw signatures |
| [ed25519](ed25519.md) | `ed25519.h` | signatures (RFC 8032): SSH keys, certificates, packages, JWTs (EdDSA); Go's `crypto/ed25519` |
| [ed448](ed448.md) | `ed448.h` | signatures of RFC 8032 §5.2 on Curve448: OpenPGP's, TLS 1.3's and X.509's Ed448, with a context and Ed448ph |
| [esig](esig.md) | `esig.h` | the shared model of CAdES, XAdES and JAdES: the levels, the options, the report |
| [hpke](hpke.md) | `hpke.h` | Hybrid Public Key Encryption (RFC 9180): messages sealed to a public key, ECH's and MLS's; Go's `crypto/hpke` |
| [jades](jades.md) | `jades.h` | JAdES (ETSI TS 119 182-1): advanced electronic signatures on JWS at levels B-B to B-LTA |
| [jose](jose.md) | `jose.h` | JWS, JWE, JWK and JWT (RFC 7515 to 7519): OAuth 2.0, OpenID Connect, ACME; what go-jose and golang-jwt give Go |
| [keyring](keyring.md) | `keyring.h` | the system's keyring: the Keychain, Credential Manager, the Secret Service; Python's `keyring` |
| [mldsa44, mldsa65, mldsa87](mldsa.md) | `mldsa.h` | ML-DSA (FIPS 204), post-quantum signatures: X.509 (RFC 9881), TLS; Go's `crypto/mldsa` |
| [mlkem512, mlkem768, mlkem1024](mlkem.md) | `mlkem.h` | ML-KEM (FIPS 203), post-quantum key encapsulation: TLS 1.3's X25519MLKEM768; Go's `crypto/mlkem` |
| [openpgp](openpgp.md) | `openpgp.h` | OpenPGP of RFC 9580: v6 keys, certificates, messages to keys and passwords, signatures, streams, the cleartext framework; v4 read |
| [p256](p256.md) | `p256.h` | NIST P-256: ECDH and ECDSA of TLS, X.509, WebAuthn, JWTs (ES256); Go's `crypto/ecdh` and `crypto/ecdsa` |
| [p384](p384.md) | `p384.h` | NIST P-384: the same on the curve of CNSA (ES384) |
| [p521](p521.md) | `p521.h` | NIST P-521: the same on the largest NIST curve (ES512) |
| [pkcs11](pkcs11.md) | `pkcs11.h` | PKCS #11: keys on smart cards, tokens and HSMs, which sign, decrypt and derive there |
| [pkcs8](pkcs8.md) | `pkcs8.h` | private keys sealed under a password (EncryptedPrivateKeyInfo): read and written, the legacy PBEs read |
| [random](random/README.md) | `random.h` | random bytes from a generator in the process, seeded from the system |
| [rsa](rsa.md) | `rsa.h` | signatures of certificates and JWTs (PKCS #1 v1.5, PSS: RS256, PS256), OAEP key transport; Go's `crypto/rsa` |
| [sealer](sealer/README.md) | `sealer.h` | a rotating set of keys for a program's own data: sealed data, signed and sealed tokens, envelope-encrypted streams; Tink's keysets |
| [slhdsa_sha2_128s ... slhdsa_shake_256f](slhdsa.md) | `slhdsa.h` | SLH-DSA (FIPS 205), hash-based post-quantum signatures in twelve sets: firmware, releases, roots of trust |
| [smime](smime.md) | `smime.h` | S/MIME 4.0 (RFC 8551): a MIME entity signed into multipart/signed or sealed into application/pkcs7-mime |
| [tsp](tsp.md) | `tsp.h` | time-stamps (RFC 3161): requests, tokens verified, the TSA's responder; the advanced signatures' level T |
| [webauthn](webauthn.md) | `webauthn.h` | passkeys for the relying party (WebAuthn L3): options, registration and login verified, attestation |
| [x25519](x25519.md) | `x25519.h` | key agreement (RFC 7748): TLS 1.3, SSH, WireGuard, Signal; Go's `crypto/ecdh.X25519()` |
| [x448](x448.md) | `x448.h` | key agreement on Curve448 (RFC 7748): OpenPGP's X448, HPKE's DHKEM(X448), TLS 1.3's `x448` |
| [x509](x509.md) | `x509.h`, `x509_revocation.h` | certificates (RFC 5280): read, pooled and verified as a chain with the host name, the system's roots, made from templates, and certificate requests (PKCS #10); CRLs and OCSP; Go's `crypto/x509` and `x/crypto/ocsp` |
| [xades](xades.md) | `xades.h` | XAdES (ETSI EN 319 132-1): advanced electronic signatures on XML, enveloped, detached, enveloping; KSeF's, ePUAP's |
| [xmldsig](xmldsig.md) | `xmldsig.h` | XML Signature: enveloped and detached, RSA-SHA256 and ECDSA-SHA256, the signed nodes returned; SAML's, invoices' |

### Digests and key derivation

| Class | Header | Description |
|---|---|---|
| [argon2](argon2/README.md) | `argon2.h` | Argon2 (RFC 9106): passwords stored as PHC strings, `generate` and `verify`; a key from a password; Go's `x/crypto/argon2` |
| [bcrypt](bcrypt/README.md) | `bcrypt.h` | bcrypt: OpenBSD's password hashes ($2a$, $2b$, $2y$), `generate`, `verify`, `cost`; Go's `x/crypto/bcrypt` |
| [blake2_options](blake2_options.md) | `blake2.h` | the key, the salt and the personalization a BLAKE2 hasher is made with |
| [blake2b_512, blake2b_384, blake2b_256, blake2s_256, blake2s_128](blake2b_512/README.md) | `blake2.h` | BLAKE2 (RFC 7693): fast digests, their own MAC with a key; WireGuard's and Noise's hash; Go's `x/crypto/blake2b` and `blake2s` |
| [blake3](blake3/README.md) | `blake3.h` | BLAKE3: a hash, a MAC and a key derivation in one, output of any length, chunks hashed four at a time |
| [cshake128, cshake256](cshake128/README.md) | `sha3.h` | cSHAKE (SP 800-185): SHAKE under a customization string; Go's `sha3.NewCSHAKE128` |
| [hkdf\<H\>](hkdf/README.md) | `hkdf.h` | keys from a secret (RFC 5869): TLS 1.3's key schedule, after ECDH; `hkdf_sha256`; Go's `crypto/hkdf` |
| [hmac\<H\>](hmac/README.md) | `hmac.h` | a tag under a key (RFC 2104): API signatures, cookies, JWTs (HS256); `hmac_sha256`, `hmac_sha512`; Go's `crypto/hmac` |
| [hotp](hotp/README.md) | `otp.h` | one-time passwords of a counter (RFC 4226): hardware tokens |
| [kmac128, kmac256](kmac128/README.md) | `sha3.h` | KMAC (SP 800-185): the MAC of SHA-3, a tag of any length under a key of any length |
| [kt128, kt256](kt128/README.md) | `sha3.h` | KangarooTwelve (RFC 9861): a tree hash on TurboSHAKE, its chunks two at a time |
| [md5](md5/README.md) | `md5.h` | MD5 (RFC 1321): S3's Content-MD5, checksums, old protocols; not for security; Go's `crypto/md5` |
| [otp_key](otp_key/README.md) | `otp.h` | a one-time-password key as an authenticator app takes it: the otpauth:// URI of its QR code |
| [otp_options](otp_options.md) | `otp.h` | the algorithm, the digits, the period and the window of a one-time password |
| [pbkdf2\<H\>](pbkdf2/README.md) | `pbkdf2.h` | a key from a password (RFC 8018), not for storing passwords; Go's `crypto/pbkdf2` |
| [scrypt](scrypt/README.md) | `scrypt.h` | scrypt (RFC 7914): a key from a password, memory-hard; Go's `x/crypto/scrypt` |
| [sha1](sha1/README.md) | `sha1.h` | SHA-1: Git's object names, old protocols; broken for signatures |
| [sha256, sha224](sha256/README.md) | `sha256.h` | SHA-256: the digest of TLS, certificates, JWTs, Bitcoin; Go's `crypto/sha256` |
| [sha3_256, sha3_224, sha3_384, sha3_512](sha3_256/README.md) | `sha3.h` | SHA-3 (FIPS 202): Keccak, the other family; Go's `crypto/sha3` |
| [sha512, sha384, sha512_256](sha512/README.md) | `sha512.h` | the larger digests of SHA-2; Ed25519's; Go's `crypto/sha512` |
| [shake256, shake128](shake256/README.md) | `sha3.h` | SHAKE (FIPS 202): output of any length, read as a secret |
| [totp](totp/README.md) | `otp.h` | one-time passwords of the time (RFC 6238): authenticator apps, two-factor logins |
| [turboshake128, turboshake256](turboshake128/README.md) | `sha3.h` | TurboSHAKE (RFC 9861): SHAKE on 12 rounds, twice as fast, with a domain byte |

### Ciphers

| Class | Header | Description |
|---|---|---|
| [aes](aes/README.md) | `aes.h` | the AES block cipher alone, a block at a time: for modes that authenticate otherwise; Go's `crypto/aes` |
| [aes_cbc](aes_cbc/README.md) | `cbc.h` | AES in CBC mode, with PKCS #7 padding or over whole blocks, unauthenticated; Go's `cipher.NewCBCEncrypter` |
| [aes_ccm](aes_ccm/README.md) | `ccm.h` | AES-CCM (RFC 3610), the AEAD of Bluetooth LE, Matter, Zigbee and TLS's CCM suites; nonces of 7 to 13 bytes, tags of 4 to 16 |
| [aes_cmac](aes_cmac/README.md) | `cmac.h` | AES-CMAC (RFC 4493): the MAC of AES alone, LoRaWAN's, IKEv2's, SP 800-108's |
| [aes_ctr](aes_ctr/README.md) | `ctr.h` | AES in counter mode, unauthenticated; Go's `cipher.NewCTR` |
| [aes_gcm](aes_gcm/README.md) | `gcm.h` | the AEAD of TLS, on the processor's AES instructions; Go's `cipher.NewGCM` |
| [aes_gcm_siv](aes_gcm_siv/README.md) | `gcm_siv.h` | AES-GCM-SIV (RFC 8452): the AEAD that survives a repeated nonce |
| [aes_kw](aes_kw/README.md) | `kw.h` | AES key wrap (RFC 3394) and with padding (RFC 5649): JOSE's A128KW, CMS, PKCS #11 |
| [aes_ocb](aes_ocb/README.md) | `ocb.h` | AES-OCB (RFC 7253): one AES call a block for secrecy and integrity, the AEAD OpenPGP requires; nonces of 1 to 15 bytes |
| [aes_siv](aes_siv/README.md) | `siv.h` | AES-SIV (RFC 5297): an AEAD that survives a repeated nonce, deterministic without one; NTS's |
| [aes_xts](aes_xts/README.md) | `xts.h` | AES-XTS (IEEE 1619): disks and files encrypted sector by sector in place; Go's `x/crypto/xts` |
| [chacha20](chacha20/README.md) | `chacha20.h` | the ChaCha20 stream cipher, unauthenticated |
| [chacha20_poly1305](chacha20_poly1305/README.md) | `chacha20_poly1305.h` | the other AEAD of TLS (RFC 8439); Go's `chacha20poly1305` |
| [nonce_counter](nonce_counter/README.md) | `nonce_counter.h` | nonces that never repeat under one key |
| [xchacha20_poly1305](xchacha20_poly1305/README.md) | `chacha20_poly1305.h` | the AEAD whose 24-byte nonce may be random, `seal_random` |

### Keys

| Class | Header | Description |
|---|---|---|
| [ed25519::private_key](ed25519-private_key/README.md) | `ed25519.h` | signs; a seed of 32 bytes, zeroed when it goes |
| [ed25519::public_key](ed25519-public_key/README.md) | `ed25519.h` | verifies a signature |
| [ed448::private_key](ed448-private_key/README.md) | `ed448.h` | signs, Ed448 and Ed448ph; a seed of 57 bytes, zeroed when it goes |
| [ed448::public_key](ed448-public_key/README.md) | `ed448.h` | verifies a signature; a value of 57 bytes |
| [mldsa65::options](mldsa65-options.md) | `mldsa.h` | the context string and the determinism of a signature |
| [mldsa65::private_key](mldsa65-private_key/README.md) | `mldsa.h` | signs; a seed of 32 bytes and its expanded key, zeroed when it goes |
| [mldsa65::public_key](mldsa65-public_key/README.md) | `mldsa.h` | verifies a signature; a handle of one word |
| [mlkem768::decapsulation_key](mlkem768-decapsulation_key/README.md) | `mlkem.h` | the owner's key, its seed of 64 bytes; decapsulates a ciphertext to the shared key |
| [mlkem768::encapsulation](mlkem768-encapsulation.md) | `mlkem.h` | a struct of each set: the shared key and the ciphertext an encapsulation gives |
| [mlkem768::encapsulation_key](mlkem768-encapsulation_key/README.md) | `mlkem.h` | the published key; encapsulates to it |
| [p256::ecdh_key](p256-ecdh_key/README.md) | `p256.h` | the private key of ECDH on P-256 (and P-384, P-521) |
| [p256::private_key](p256-private_key/README.md) | `p256.h` | the private key of ECDSA on P-256 (and P-384, P-521) |
| [p256::public_key](p256-public_key/README.md) | `p256.h` | a point: verifies a signature, the peer of an ECDH key |
| [pkcs11::generate_options](pkcs11-generate_options.md) | `pkcs11.h` | the label, id, size and lifetime of a key pair made on a token |
| [pkcs11::module](pkcs11-module/README.md) | `pkcs11.h` | a PKCS #11 provider library, loaded and initialized: its slots and tokens |
| [pkcs11::object](pkcs11-object.md) | `pkcs11.h` | an object of a token: class, label, id, a key's kind |
| [pkcs11::private_key](pkcs11-private_key/README.md) | `pkcs11.h` | a private key on a token: signs, decrypts, derives there; a signer |
| [pkcs11::session](pkcs11-session/README.md) | `pkcs11.h` | a session with a token: login, objects, key pairs, certificates |
| [pkcs11::slot](pkcs11-slot.md) | `pkcs11.h` | a slot of a module |
| [pkcs11::token_info](pkcs11-token_info.md) | `pkcs11.h` | a token's description |
| [pkcs11::uri_options](pkcs11-uri_options.md) | `pkcs11.h` | whether a PKCS #11 URI's module-path is loaded by `private_key::from_uri` |
| [pkcs12](pkcs12/README.md) | `pkcs12.h` | a PKCS #12 file (`.p12`, `.pfx`): a private key and its chain, or secret keys, under a password, read and written |
| [pkcs12::options](pkcs12-options.md) | `pkcs12.h` | the name and iterations of a file written; the most iterations of one read, and whether one without a MAC is read |
| [pkcs12::secret_entry](pkcs12-secret_entry.md) | `pkcs12.h` | a secret key of a store written: its alias, its algorithm's OID, its bytes |
| [pkcs8::options](pkcs8-options.md) | `pkcs8.h` | how a key is sealed under a password, and what a sealed key may ask of its reader |
| [rsa::private_key](rsa-private_key/README.md) | `rsa.h` | signs (PKCS #1 v1.5, PSS) and decrypts (OAEP); blinded, CRT |
| [rsa::public_key](rsa-public_key/README.md) | `rsa.h` | verifies and encrypts |
| [sealer::key_info](sealer-key_info.md) | `sealer.h` | a key of a sealer's set as it is listed: its id, its time, whether it is the primary |
| [slhdsa_sha2_128s::options](slhdsa_sha2_128s-options.md) | `slhdsa.h` | the context string and the determinism of a signature |
| [slhdsa_sha2_128s::private_key](slhdsa_sha2_128s-private_key/README.md) | `slhdsa.h` | signs; its 4n bytes, zeroed when it goes |
| [slhdsa_sha2_128s::public_key](slhdsa_sha2_128s-public_key/README.md) | `slhdsa.h` | verifies a signature; a value of 2n bytes |
| [x25519::private_key](x25519-private_key/README.md) | `x25519.h` | a scalar of 32 bytes; the shared secret with a peer |
| [x25519::public_key](x25519-public_key/README.md) | `x25519.h` | a point of 32 bytes, the peer of a private key |
| [x448::private_key](x448-private_key/README.md) | `x448.h` | 56 secret bytes; the shared secret with a peer |
| [x448::public_key](x448-public_key/README.md) | `x448.h` | a point of 56 bytes, the peer of a private key |

### Certificates

| Class | Header | Description |
|---|---|---|
| [cades::verified](cades-verified.md) | `cades.h` | what a CAdES verification gives: the reports, the content |
| [esig::place](esig-place.md) | `esig.h` | where a signature was made, as the signer claims |
| [esig::policy](esig-policy.md) | `esig.h` | a signature policy: its OID and the hash of its document |
| [esig::report](esig-report.md) | `esig.h` | what the verification of one advanced signature established: its level, chain, times |
| [esig::revocation_source](esig-revocation_source.md) | `esig.h` | what fetches the validation data of a chain for level B-LT |
| [esig::sign_options](esig-sign_options.md) | `esig.h` | how an advanced signature is made: the level, the stamper, the properties |
| [esig::timestamp](esig-timestamp.md) | `esig.h` | a time-stamp of a signature, verified |
| [esig::validation_data](esig-validation_data.md) | `esig.h` | the certificates, OCSP responses and CRLs of level B-LT |
| [esig::verify_options](esig-verify_options.md) | `esig.h` | the anchors, the time and the level an advanced signature is verified with |
| [jades::verified](jades-verified.md) | `jades.h` | what a JAdES verification gives: the reports, the payload, the header |
| [tsp::request](tsp-request/README.md) | `tsp.h` | a time-stamp request (RFC 3161): made of data or a digest, read, written |
| [tsp::request_options](tsp-request_options.md) | `tsp.h` | the hash, the policy, the nonce and the certificate a request asks |
| [tsp::respond_options](tsp-respond_options.md) | `tsp.h` | what the TSA's responder answers with |
| [tsp::response](tsp-response/README.md) | `tsp.h` | a TSA's response: its status, its token verified for the request |
| [tsp::stamper](tsp-stamper.md) | `tsp.h` | what gets a token for a request: a TSA over HTTP or in the program |
| [tsp::token](tsp-token/README.md) | `tsp.h` | a time-stamp token: the time, the imprint, the TSA's signature verified |
| [tsp::verified](tsp-verified.md) | `tsp.h` | what a verified token establishes: the time, the TSA's chain |
| [tsp::verify_options](tsp-verify_options.md) | `tsp.h` | the TSA's chain's options |
| [x509::certificate](x509-certificate/README.md) | `x509.h` | a certificate from DER or PEM, its names, key and extensions; `verify` of its chain |
| [x509::certificate_pool](x509-certificate_pool/README.md) | `x509.h` | a set of certificates: the roots of a verification, the system's own |
| [x509::certificate_request](x509-certificate_request/README.md) | `x509.h` | a certificate request (PKCS #10) from DER or PEM, its names and key; the check of its signature |
| [x509::certificate_request_template](x509-certificate_request_template.md) | `x509.h` | the fields of a certificate request to make |
| [x509::certificate_template](x509-certificate_template.md) | `x509.h` | the fields of a certificate to make, with their defaults |
| [x509::extension](x509-extension.md) | `x509.h` | an extension as the certificate has it: its OID, whether it is critical, its value |
| [x509::ip_address](x509-ip_address/README.md) | `x509.h` | an IP address of a certificate's subject alternative names |
| [x509::ip_range](x509-ip_range/README.md) | `x509.h` | an IP range of a CA's name constraints: an address and a mask |
| [x509::name](x509-name/README.md) | `x509.h` | a distinguished name, the issuer or the subject, and its text |
| [x509::name::attribute](x509-name-attribute.md) | `x509.h` | one attribute of a name: its type and its value |
| [x509::ocsp_request](x509-ocsp_request/README.md) | `x509_revocation.h` | an OCSP request of a certificate's status (RFC 6960): made, read, its GET |
| [x509::ocsp_request_options](x509-ocsp_request_options.md) | `x509_revocation.h` | the hash and the nonce of an OCSP request made |
| [x509::ocsp_response](x509-ocsp_response/README.md) | `x509_revocation.h` | an OCSP response: read, and verified for a certificate and its issuer |
| [x509::ocsp_single_response](x509-ocsp_single_response.md) | `x509_revocation.h` | the status of one certificate in an OCSP response |
| [x509::ocsp_verify_options](x509-ocsp_verify_options.md) | `x509_revocation.h` | the time, the skew, the age and the nonce an OCSP response is verified against |
| [x509::public_key](x509-public_key/README.md) | `x509.h` | a certificate's public key as one of the module's keys |
| [x509::revocation_list](x509-revocation_list/README.md) | `x509_revocation.h` | a CRL (RFC 5280 §5): read, and the status of a certificate by it and a delta |
| [x509::revoked_certificate](x509-revoked_certificate.md) | `x509_revocation.h` | an entry of a CRL: the serial number, the time, the reason |
| [x509::signing_key](x509-signing_key/README.md) | `x509_signing_key.h` | the private key a certificate, a request or a signature is signed with: a key of the six kinds viewed, a token's key or a pkcs12 file's key held |
| [x509::verify_options](x509-verify_options.md) | `x509.h` | what a verification asks: the roots, the intermediates, the name, the time, the key usages |
| [xades::verified](xades-verified.md) | `xades.h` | what a XAdES verification gives: the report, the document, the nodes covered |

### HPKE

| Class | Header | Description |
|---|---|---|
| [hpke::options](hpke-options.md) | `hpke.h` | the PSK and the sender's key of the PSK, auth and auth-PSK modes |
| [hpke::private_key](hpke-private_key/README.md) | `hpke.h` | a KEM private key: generated, derived from a seed, read; move-only, zeroed when it goes |
| [hpke::public_key](hpke-public_key/README.md) | `hpke.h` | a KEM public key: the recipient's, or a sender's of the auth modes |
| [hpke::recipient](hpke-recipient/README.md) | `hpke.h` | a receiving context: the sender's messages opened in order, exports |
| [hpke::sender](hpke-sender/README.md) | `hpke.h` | a sending context: enc, messages sealed in order, exports |
| [hpke::suite](hpke-suite.md) | `hpke.h` | a KEM, a KDF and an AEAD |

### JOSE

| Class | Header | Description |
|---|---|---|
| [jose::encrypt_options](jose-encrypt_options.md) | `jose.h` | the algorithm, the content encryption and the header of a JWE made |
| [jose::jwe](jose-jwe/README.md) | `jose.h` | a JSON Web Encryption: made, read, decrypted |
| [jose::jwk](jose-jwk/README.md) | `jose.h` | a JSON Web Key of any kind the module has: read and written, its thumbprint |
| [jose::jwk::options](jose-jwk-options.md) | `jose.h` | `kid`, `alg` and `use` of a key made by the program |
| [jose::jwk_set](jose-jwk_set/README.md) | `jose.h` | a JWK Set: an issuer's keys, what tokens verify against |
| [jose::jws](jose-jws/README.md) | `jose.h` | a JSON Web Signature: compact or JSON, made, read, verified |
| [jose::jwt](jose-jwt/README.md) | `jose.h` | a JSON Web Token: claims signed, verified and checked (exp, nbf, iat, iss, aud) |
| [jose::jwt::verify_options](jose-jwt-verify_options.md) | `jose.h` | the issuer, the audience, the time and the leeway a JWT's claims are checked against |
| [jose::sign_options](jose-sign_options.md) | `jose.h` | the algorithm and the protected header of a JWS or a JWT made |

### OpenPGP

| Class | Header | Description |
|---|---|---|
| [openpgp::certificate](openpgp-certificate/README.md) | `openpgp.h` | a transferable public key, its bindings checked when read: what is encrypted to and verified with |
| [openpgp::decrypted](openpgp-decrypted.md) | `openpgp.h` | what a decryption gives: the plaintext in plain memory, the signatures inside, the file name |
| [openpgp::encrypt_options](openpgp-encrypt_options.md) | `openpgp.h` | the armor, the AEAD and the file name of a message made |
| [openpgp::key_options](openpgp-key_options.md) | `openpgp.h` | the user IDs, the algorithms and the expiry of a key made |
| [openpgp::limits](openpgp-limits.md) | `openpgp.h` | the Argon2 memory and passes and the iterated hashing a message or a key may ask |
| [openpgp::secret_key](openpgp-secret_key/README.md) | `openpgp.h` | a transferable secret key: made, read with its passphrase, written; signs and decrypts |
| [openpgp::sign_options](openpgp-sign_options.md) | `openpgp.h` | the form and the armor of a signature made |
| [openpgp::verification](openpgp-verification.md) | `openpgp.h` | one signature checked: valid, the signer, when, and why not |
| [openpgp::verified](openpgp-verified.md) | `openpgp.h` | a signed message read: the signed bytes and their signatures |

### Secrets and errors

| Class | Header | Description |
|---|---|---|
| [error](error/README.md) | `error.h` | the one error of the module: `code()`, `offset()`, `reason()`, `message()` |
| [secret\<N\>](secret/README.md) | `secret.h` | N secret bytes held in the object: a shared secret, a scalar; move-only, zeroed when it goes |
| [secret_bytes](secret_bytes/README.md) | `secret.h` | secret bytes of a length known when the program runs, never in managed memory |
| [secret_text](secret_text/README.md) | `secret.h` | text that is a secret — a password, a token — in the storage of `secret_bytes`; read in place, copied by name or with the struct that holds it, `[REDACTED]` in every text form |

### Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [errc](errc.md) | `error.h` | the codes of the module's errors |
| [esig::commitment](esig-commitment.md) | `esig.h` | a commitment type of ETSI TS 119 172-1: proof of origin, approval ... |
| [esig::level](esig-level.md) | `esig.h` | the level of an advanced signature: B-B, B-T, B-LT, B-LTA |
| [esig::timestamp_kind](esig-timestamp_kind.md) | `esig.h` | what a time-stamp of a signature stamped |
| [hash_id](hash_id.md) | `hash_id.h` | a digest named by data: a certificate's algorithm, a parameter of RSA and ECDSA; Go's `crypto.Hash` |
| [hpke::aead](hpke-aead.md) | `hpke.h` | the AEAD of an HPKE suite |
| [hpke::kdf](hpke-kdf.md) | `hpke.h` | the KDF of an HPKE suite |
| [hpke::kem](hpke-kem.md) | `hpke.h` | the KEM of an HPKE suite |
| [jose::algorithm](jose-algorithm.md) | `jose.h` | `alg`: the algorithm of a JWS's signature or a JWE's key management |
| [jose::encryption](jose-encryption.md) | `jose.h` | `enc`: the content encryption of a JWE |
| [jose::key_type](jose-key_type.md) | `jose.h` | `kty`: the kind of a JWK |
| [openpgp::encrypt_options::aead](openpgp-encrypt_options-aead.md) | `openpgp.h` | the AEAD of an OpenPGP message: OCB or GCM |
| [openpgp::key_options::suite](openpgp-key_options-suite.md) | `openpgp.h` | the algorithms of an OpenPGP key made: Curve25519 or Curve448 |
| [openpgp::sign_options::form](openpgp-sign_options-form.md) | `openpgp.h` | detached, inline or cleartext |
| [otp_type](otp_type.md) | `otp.h` | a key of HOTP or of TOTP |
| [pkcs11::object_class](pkcs11-object_class.md) | `pkcs11.h` | the class of an object on a token |
| [pkcs8::kdf](pkcs8-kdf.md) | `pkcs8.h` | the derivation a key is sealed with: PBKDF2 or scrypt |
| [tsp::failure](tsp-failure.md) | `tsp.h` | the failure a rejected time-stamp response names |
| [tsp::status](tsp-status.md) | `tsp.h` | a time-stamp response's PKIStatus |
| [x509::ext_key_usage](x509-ext_key_usage.md) | `x509.h` | a purpose of extKeyUsage the module knows by name: what a leaf may be used for |
| [x509::key_kind](x509-key_kind.md) | `x509.h` | the algorithm of a certificate's public key |
| [x509::key_usage](x509-key_usage.md) | `x509.h` | the bits of a certificate's keyUsage, as flags |
| [x509::ocsp_response_status](x509-ocsp_response_status.md) | `x509_revocation.h` | whether an OCSP responder answered with a status, or why not |
| [x509::reason](x509-reason.md) | `error.h` | why a certificate chain does not verify |
| [x509::revocation_reason](x509-revocation_reason.md) | `x509_revocation.h` | why a certificate was revoked: CRLReason |
| [x509::revocation_status](x509-revocation_status.md) | `x509_revocation.h` | what is known of a certificate's revocation: good, revoked, unknown |
| [x509::signature_algorithm](x509-signature_algorithm.md) | `x509.h` | the algorithm a certificate is signed with |

## Mixins

The providers ([the mixins of crypto](mixin/README.md), `namespace sgcl::crypto::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [aead](mixin/aead/README.md) | `mixin/aead.h` | the forms every AEAD shares, Go's `cipher.AEAD`: `seal`, `open`, `seal_to`, `open_to`, over the class's two operations |
| [private_key](mixin/private_key/README.md) | `mixin/private_key.h` | the PEM and sealed forms of a private key with a PKCS #8 form: `from_pem`, `to_pem`, once |

## Families

What a class of the library declares in its `families` line and what a function asks of it
([the families of crypto](family/README.md), `namespace sgcl::crypto::family`); a test checks a member with
`req::declares<T, crypto::family::x>`.

| Family | Header | Description |
|---|---|---|
| [aead](family/aead.md) | `family.h` | the AEADs: `seal`, `open`, `seal_to`, `open_to` |
| [decapsulator](family/decapsulator.md) | `family.h` | the decapsulation keys of a KEM, Go's `crypto.Decapsulator`: `generate`, `from_seed`, `decapsulate` |
| [encapsulator](family/encapsulator.md) | `family.h` | the encapsulation keys of a KEM, Go's `crypto.Encapsulator`: `from_bytes`, `bytes`, `encapsulate` |
| [key_agreement](family/key_agreement.md) | `family.h` | the keys that agree on a secret with a peer: `shared_secret(peer)` |
| [private_key](family/private_key.md) | `family.h` | the private keys: movable, `public_key()` |
| [public_key](family/public_key.md) | `family.h` | the public keys, the private keys' public halves: copied, compared |
| [signer](family/signer.md) | `family.h` | the keys that sign, Go's `crypto.Signer`: `sign(message)`; a key on a token too |
| [stream_cipher](family/stream_cipher.md) | `family.h` | the ciphers without a tag, Go's `cipher.Stream`: `xor_key_stream`, `seek` |
| [verifier](family/verifier.md) | `family.h` | the keys that check signatures: `verify(message, signature)` |

## See also

- [Benchmarks](benchmarks.md): the module against OpenSSL and Go
- [hash](../hash/README.md): the hashers that are not cryptographic, and the shape the digests take
- [net::tls](../net/tls/README.md): TLS 1.3 on this module
- [math::big_integer](../math/big_integer/README.md): numbers that are public
- [The modules](../README.md)
