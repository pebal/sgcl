[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::openpgp

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct limits;
    class certificate;
    struct key_options;
    class secret_key;
    struct encrypt_options;
    struct verification;
    struct decrypted;
    struct sign_options;
    struct verified;

    expected<vector<byte>, error> encrypt(span<const byte> data,
                                          const vector<certificate>& to,
                                          const encrypt_options& o = {});
    expected<vector<byte>, error> encrypt(span<const byte> data,
                                          const vector<certificate>& to, const secret_key& signer,
                                          const encrypt_options& o = {});
    expected<vector<byte>, error> encrypt_with_password(span<const byte> data,
                                                        span<const byte> password,
                                                        const encrypt_options& o = {});
    expected<decrypted, error> decrypt(span<const byte> message,
                                       const vector<secret_key>& keys,
                                       const vector<certificate>& verify_with = {});
    expected<decrypted, error> decrypt_with_password(span<const byte> message,
                                                     span<const byte> password,
                                                     const vector<certificate>& verify_with = {},
                                                     const limits& l = {});
    vector<byte> sign(span<const byte> data, const secret_key& key,
                      const sign_options& o = {});
    vector<verification> verify(span<const byte> data, span<const byte> signature,
                                const vector<certificate>& keys);
    expected<verified, error> verify_message(span<const byte> message,
                                             const vector<certificate>& keys);
    expected<void, io::error> encrypt_stream(const io::reader& in, const io::writer& out,
                                             const vector<certificate>& to,
                                             const encrypt_options& o = {});
    expected<void, io::error> decrypt_stream(const io::reader& in, const io::writer& out,
                                             const vector<secret_key>& keys);
}
```

`sgcl::crypto::openpgp` is OpenPGP in the profile of [RFC 9580](https://www.rfc-editor.org/rfc/rfc9580): what Proton,
Sequoia, OpenPGP.js 6 and Thunderbird read and write today, and nothing older written. A
[secret_key](openpgp-secret_key/README.md) is made with [generate](openpgp-secret_key/generate.md) — a v6 key of Ed25519
for certifying and signing and an X25519 subkey for encryption, or Ed448 and X448 on request — and its
[certificate](openpgp-certificate/README.md), the transferable public key, is what others encrypt to and verify with.
Messages are [encrypted](openpgp-encrypt.md) to certificates or [under a password](openpgp-encrypt_with_password.md)
and [decrypted](openpgp-decrypt.md), in memory or as [streams](openpgp-encrypt_stream.md) of any size; data is
[signed](openpgp-sign.md) detached, inline or in the cleartext signature framework, and detached signatures are
[verified](openpgp-verify.md) against data, signed messages [read with their signatures](openpgp-verify_message.md).
Go has OpenPGP only outside its standard library (ProtonMail's go-crypto); here it is in the module.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **What is written**: v6 keys, v6 salted signatures over SHA-512, messages as PKESK v6 and SEIPD v2 (AES-256 in
  [OCB](aes_ocb/README.md) by default, GCM on request; chunks of 64 KiB), password messages as SKESK v6 with Argon2,
  secret keys protected by Argon2 and AES-256-OCB, ASCII armor without a CRC and the cleartext signature framework.
  Nothing is written compressed, and nothing of v4.
- **What is read besides**: v4 certificates and secret keys — Ed25519 and EdDSALegacy, ECDSA on P-256, P-384 and P-521,
  RSA of 2048 to 8192 bits to verify; RSA, X25519 and ECDH to decrypt; GnuPG's stubs as keys without their secrets —
  v4 signatures, EAX messages (RFC 9580 lets readers have it), compressed data (ZIP, ZLIB, BZip2), and, read only,
  messages of SEIPD v1 with its MDC: to v4 keys of RSA (PKCS #1 v1.5 read in constant time with implicit rejection),
  X25519 and ECDH on Curve25519Legacy and the NIST curves, and to passwords (SKESK v4).
- **What is refused**, with [errc::unsupported](errc.md): SED (data without integrity), LibrePGP's OCB packet (type
  20, named in the error), v3 signatures and keys, ElGamal, DSA, SHA-1 and MD5 signatures. GnuPG 2.5 reads no v6
  data, and this module writes no v4: messages and signatures of GnuPG are read here, certificates go both ways.
- **Compressed messages need sgcl compress.** The decoders are in [compress](../compress/README.md), a module above
  crypto: a program that includes `sgcl/compress.h` links them into the reader; with the shared library they are
  always there. Without them a compressed message is `errc::unsupported`, "OpenPGP: compressed data: the program
  links no sgcl compress decoder (include sgcl/compress.h)".
- **Secrets are zeroed when they go**: a secret key's secret parts and a decrypted message's plaintext are
  [secret_bytes](secret_bytes/README.md), up to 64 bytes inline in the key's state or the plaintext's value, longer in
  plain memory of their own, and every block that held the plaintext on the way is plain memory zeroed when it goes: the
  packets an encryption seals, written once into one block of their whole size, a packet's partial bodies joined, a
  decompressor's window or block, and the copy of the data with its lines ending CRLF that a text signature is checked
  over, a `secret_bytes` of its exact size written once and zeroed when the check ends. A hash's state lies in the object that runs it, never in a block of its own, and is
  zeroed when the hash ends: what it held last is a password and its salt (an S2K), a shared secret (ECDH's key
  derivation), a key's secret material (its check) or a plaintext (a signature over it). A secret key's secret parts are
  zeroed by its [close](openpgp-secret_key/close.md) when its work ends, and a key armored without a passphrase comes as
  a [secret_text](secret_text/README.md). Certificates and secret keys are handles of one word.
- **Errors**: data that cannot be read is [errc::malformed](errc.md) with the offset where it was found; a passphrase
  or a password that does not open, [errc::authentication](errc.md); a message for none of the keys given, a
  certificate that cannot take a message, [errc::invalid_key](errc.md); what is outside the profile or beyond a
  [limit](openpgp-limits.md), [errc::unsupported](errc.md). A signature that does not verify is not an error: it is a
  [verification](openpgp-verification.md) whose `valid` is `false`, with its reason. A broken contract of the program
  (signing with a revoked key, a v4 key written) throws `invalid_argument`.

## How it works

A packet reader over the RFC's framing — OpenPGP and legacy headers, partial lengths joined (the first at least 512
bytes, §4.2.1.4) into one block of their summed size, the parts checked against the data before any is copied, legacy
indeterminate lengths — trusts every declared length only as far as the data holds it; the nesting of packets
(encrypted, compressed, signed) is followed with an explicit list, at most 8 deep, never by recursion. Armor is read
with the white space inside its base64 ignored, as §6 asks, and its CRC, when there is one, not checked. Signatures hash
the RFC's exact preimages (§5.2.4: the v6 salt first, the data, the hashed subpackets and the trailer). SEIPD v2 is
opened chunk by chunk, the key and the nonces of §5.13.2 by HKDF-SHA256, the final tag over the count of bytes, so that
a cut message is refused.

[encrypt_stream](openpgp-encrypt_stream.md), which does not know the data's length ahead, writes its SEIPD packet, and
the literal packet inside it, in partial-length parts of 64 KiB (§4.2.1.4), the last under a definite length. Every
other packet is written with the RFC's definite lengths, except a data packet — literal, compressed, encrypted — whose
body passes 2^32 − 1 bytes, the most a five-octet length says: such a packet is written in partial body lengths, parts
of 2^30 bytes and the rest under a five-octet length, which costs one byte a GiB of body. A literal packet's headers go
in place between its body's pieces, with no second copy of the body; an encrypted packet's body is sealed into one block
and copied into the message. Any other packet that long cannot be written: no OpenPGP length says it.

What a call costs: a certificate is read in one pass over its packets, with one signature check per binding (and the
back-signature of a signing subkey); [decrypt](openpgp-decrypt.md) holds the whole message and its plaintext, about two
or three times the message, the plaintext in plain memory; [decrypt_stream](openpgp-decrypt_stream.md) holds one chunk
(64 KiB as written here, at most 4 MiB by the RFC's cap) and, for compressed data, which it decodes as it arrives, each
layer's decoder (a window of at most 64 KiB for ZIP and ZLIB, a block of up to 3.6 MB for BZip2), at most 7 layers,
whatever the size of the message; a SEIPD v1 message, whose one check is at its end, it holds whole. An RSA session key
costs one private operation per PKESK naming the key, and an anonymous one at most 16 operations a call; a SKESK v4 has
no check of its own, so each distinct session key it gives costs one pass over the data, at most 16. The S2K derivations
of one call are made once per distinct specifier and key size, kept for the call in a tree and found again in O(log n):
keys whose components share one pay for it once, as a key [to_armor](openpgp-secret_key/to_armor.md) protects under a
passphrase does: all its packets under one Argon2 specifier, one derivation to write it and one to read it.

### The limits

Each is an error of the data, found before the work it would cause:

- packets no longer than the data; subpacket areas of 64 KiB; RSA keys of 8192 bits; 4096 session key packets before
  the data; a packet of a legacy indeterminate length (§4.2.2) past 2^32 − 1 bytes, of a kind that may not be partial
  (a key, a certificate's packets), `errc::malformed`;
- Argon2 of one S2K at most 256 MiB and 10 passes, and of all of a call's S2Ks together 1 GiB of bytes × passes,
  iterated S2Ks of a call 1 GiB hashed ([limits](openpgp-limits.md), which a program raises for what it trusts):
  `errc::unsupported`, the message naming the limit;
- a keyring of 10 000 certificates and 64 MiB; SEIPD v2 chunks up to 4 MiB (the RFC's own cap);
- decompressed data of all layers together at most 64 times the message and 16 MiB more (`errc::malformed`: a zip
  bomb), counted by [decrypt_stream](openpgp-decrypt_stream.md) on the data received so far; a SEIPD v1 message in a
  stream 64 MiB (`errc::unsupported`: [decrypt](openpgp-decrypt.md) reads it);
- signature checks hashing at most 16 times the input and 1 MiB (a certificate) or 16 times the data and 16 MiB (a
  message), 1024 signatures a call, and over one document 1024 public-key checks and one per signing key given: a
  signature naming no issuer is tried against every signing key given, and its byte-identical copies are checked once,
  each getting the first's result. A signature beyond these is reported "not checked: …" (`valid` false) in its
  [verification](openpgp-verification.md) or, for a certificate's bindings, in
  [problems](openpgp-certificate/problems.md). A call costs at most 1024 public-key operations and one per signing key
  given, whatever the message.

## Member types

| Type | Definition |
|---|---|
| [certificate](openpgp-certificate/README.md) | a transferable public key: the primary key, subkeys, user IDs and their bindings, checked when read |
| [decrypted](openpgp-decrypted.md) | what a decryption gives: the plaintext, the signatures inside, the file name |
| [encrypt_options](openpgp-encrypt_options.md) | the armor, the AEAD and the file name of a message made |
| [key_options](openpgp-key_options.md) | the user IDs, the algorithms and the expiry of a key made |
| [limits](openpgp-limits.md) | the costs a message or a key from outside may ask: Argon2's memory and passes, iterated hashing |
| [secret_key](openpgp-secret_key/README.md) | a transferable secret key: made, read with its passphrase, written |
| [sign_options](openpgp-sign_options.md) | the form of a signature made, detached, inline or cleartext, and its armor |
| [verification](openpgp-verification.md) | one signature checked: valid, the signer, when, and why not |
| [verified](openpgp-verified.md) | what a signed message holds: the signed data, its signatures, the file name |

## Non-member functions

| Function | Description |
|---|---|
| [decrypt](openpgp-decrypt.md) | the plaintext of a message for one of the secret keys, its signatures checked |
| [decrypt_stream](openpgp-decrypt_stream.md) | a message of any size decrypted as it is read, one chunk of memory |
| [decrypt_with_password](openpgp-decrypt_with_password.md) | the plaintext of a message encrypted under a password |
| [encrypt](openpgp-encrypt.md) | data encrypted to certificates, signed or not |
| [encrypt_stream](openpgp-encrypt_stream.md) | data of any size encrypted as it is read, one chunk of memory |
| [encrypt_with_password](openpgp-encrypt_with_password.md) | data encrypted under a password (Argon2) |
| [sign](openpgp-sign.md) | data signed: a detached signature, an inline-signed or a cleartext-signed message |
| [verify](openpgp-verify.md) | detached signatures over data checked against certificates |
| [verify_message](openpgp-verify_message.md) | an inline-signed or cleartext-signed message read and its signatures checked |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto alice = crypto::openpgp::secret_key::generate({.user_ids = {"Alice <alice@example.org>"}});
    vector<crypto::openpgp::certificate> to = {alice.public_certificate()};

    auto message = crypto::openpgp::encrypt(string("meet at noon").as_span(), to);
    println("{}", string(message->as_slice().subslice(0, 27)));

    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(alice.clone());
    auto plain = crypto::openpgp::decrypt(*message, keys);
    println("{}", string(plain->data.as_span()));

    auto signature = crypto::openpgp::sign(string("release 1.4.2").as_span(), alice);
    auto checked = crypto::openpgp::verify(string("release 1.4.2").as_span(), signature, to);
    println("{} {}", checked[0].valid, checked[0].signer == to[0].fingerprint());
}
```

Output:

```text
-----BEGIN PGP MESSAGE-----
meet at noon
true true
```

## See also

- [ed25519](ed25519.md), [x25519](x25519.md), [ed448](ed448.md), [x448](x448.md): the keys made
- [aes_ocb](aes_ocb/README.md), [argon2](argon2/README.md): what messages and keys are protected with
- [age](age.md), [cms](cms.md): the other formats of encrypted files and messages
- [The module](README.md)
