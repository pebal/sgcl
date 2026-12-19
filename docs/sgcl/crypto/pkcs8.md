[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::pkcs8

```cpp
#include <sgcl/crypto/pkcs8.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs8 {
    enum class kdf : uint8_t;
    struct options;

    vector<byte> encrypt(span<const byte> private_key_info, span<const byte> password,
                         const options& o = {});
    expected<secret_bytes, error> decrypt(span<const byte> encrypted_private_key_info,
                                          span<const byte> password,
                                          const options& o = {}) noexcept;
    expected<secret_bytes, error> decrypt(const req::declares<family::bytes> auto& encrypted_private_key_info,
                                          span<const byte> password,
                                          const options& o = {}) noexcept;
}
```

`sgcl::crypto::pkcs8` is a private key sealed under a password: PKCS #8's EncryptedPrivateKeyInfo (RFC 5958 §3), the
`ENCRYPTED PRIVATE KEY` of a PEM file, what `openssl genpkey -aes256`, `openssl pkcs8 -topk8`, Java's keytool, .NET's
`ExportEncryptedPkcs8PrivateKey` and Python's `cryptography` write. The key types read and write it themselves, with a
password beside their PEM and DER (`p256::private_key::from_pem(text, password)`, `to_pem(password)`); these two
functions take any PrivateKeyInfo, ML-DSA's and ML-KEM's among them. Go's standard library has no encrypted PKCS #8.
**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Written**: PBES2 (RFC 8018 §6.2) with PBKDF2-HMAC-SHA-256 (600 000 iterations by default) or scrypt (RFC 7914 §7),
  and AES-256-CBC: what OpenSSL, Java and .NET read (scrypt: OpenSSL and Python).
- **Read**: PBES2 with PBKDF2 (HMAC-SHA-1 to SHA-512) or scrypt, and AES-128/192/256-CBC, DES-EDE3-CBC, DES-CBC or
  RC2-CBC; PBES1 (PBKDF1 with MD5 or SHA-1, and DES-CBC or RC2-CBC); the PBEs of PKCS #12 (two- and three-key 3DES,
  RC2-128, RC2-40), the password then a BMPString (RFC 7292 Appendix B.1); and, through the key types' `from_pem`,
  OpenSSL's traditional encryption of an `RSA PRIVATE KEY` or `EC PRIVATE KEY` (the `DEK-Info` header). RC4 is refused,
  named. DES, 3DES and RC2 are for reading old files only: nothing is written with them. The decrypted key is read as
  BER, as OpenSSL reads it (an indefinite length, a string in pieces, a length in more bytes than it needs), and given
  as DER: a key in BER in its definite form, one in DER as it decrypted. `decrypt` checks only that the bytes are one
  SEQUENCE (in DER or BER); a SEQUENCE that is not a key is the reader's to refuse, and one that is a SEQUENCE by a
  DER header (a definite length in its shortest form over the rest) but reads as neither DER nor BER is given as it
  decrypted.
- **Limits**: a count past `max_iterations` (1 000 000 by default), or scrypt's memory past `max_memory` (256 MiB), is
  `errc::unsupported` before any derivation runs, the message naming the field: a file cannot make its reader spend
  more than the program allows. A program raises them for key files it trusts sealed with more; what
  [encrypt](pkcs8-encrypt.md) writes by default (600 000 iterations, or scrypt of 32 MiB) reads under them.
- **Secrets**: the decrypted key goes from the cipher into a [secret_bytes](secret_bytes/README.md), never into managed
  memory, and so does the definite form of a key in BER; the CBC padding is checked in constant time; DES's S-boxes and
  RC2's tables are looked up in constant time (every entry read).
- **A wrong password** is `errc::authentication`, "the key does not decrypt (a wrong password?)", one code and one
  message for every failure after the derivation: a padding that does not read, a padding that reads before bytes
  that are not one SEQUENCE and, in the key types' password forms (`from_pem(text, password)`,
  `from_pkcs8_der(der, password)`), every refusal of the key's reader (a key of another algorithm, a bad scalar). No
  MAC checks the password of an encrypted key, about one wrong password in 256 passes the padding by chance, and two
  answers would tell whoever alters the ciphertext whether its padding read. So a key of another kind under the right
  password also reads as a wrong password in those forms; `decrypt` and then the key type's `from_pkcs8_der(der)`
  give the reader's own error. What stays open: `decrypt` succeeds for a padding that reads before one SEQUENCE,
  bounded by a key derivation per query and by the answer having to reach whoever altered the ciphertext. Nor is the
  time of the answer the same: a padding that does not read returns before the plaintext is checked, one that reads
  goes on to the check of the SEQUENCE and, in the key types' password forms, to the key's reader; this is accepted
  while each query costs the file's derivation and the work after the padding stays small beside it, and it stops
  holding for a program that lets an outsider submit altered files and time many answers, or for a cheap derivation
  (a low count, or the traditional form's one round of MD5): evening the time out would cost every successful
  decryption constant work after it, and such a program limits the rate of its attempts or pads the time of the
  answer itself.

## Member types

| Type | Definition |
|---|---|
| [kdf](pkcs8-kdf.md) | the derivation a key is sealed with: PBKDF2 or scrypt (an enumeration) |
| [options](pkcs8-options.md) | how a key is sealed, and what a sealed key may ask of its reader |

## Non-member functions

| Function | Description |
|---|---|
| [encrypt](pkcs8-encrypt.md) | the EncryptedPrivateKeyInfo of a PrivateKeyInfo under a password |
| [decrypt](pkcs8-decrypt.md) | the PrivateKeyInfo of an EncryptedPrivateKeyInfo, in plain memory |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    // sealed with scrypt instead of PBKDF2, the costs left at their defaults
    const crypto::secret_text password = "correct horse";
    string pem = key.to_pem(password.as_span(), {.kdf = crypto::pkcs8::kdf::scrypt});
    println("{}", pem.starts_with("-----BEGIN ENCRYPTED PRIVATE KEY-----"));

    auto back = crypto::p256::private_key::from_pem(pem.as_span(), password.as_span());
    println("{}", back->public_key() == key.public_key());
    auto wrong =
        crypto::p256::private_key::from_pem(pem.as_span(),
                                            crypto::secret_text("Correct horse").as_span());
    println("{}", wrong.error().message());
}
```

Output:

```text
true
true
sgcl::crypto::p256: the key does not decrypt (a wrong password?)
```

## See also

- [pkcs12](pkcs12/README.md): a key and its chain in one file under a password
- [mixin::private_key::from_pem](mixin/private_key/from_pem.md), [to_pem](mixin/private_key/to_pem.md): the key types'
  own readers and writers
- [scrypt](scrypt/README.md), [pbkdf2](pbkdf2/README.md): the derivations
