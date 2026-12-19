[sgcl](../README.md) › [crypto](README.md) › [pkcs8](pkcs8.md)

# sgcl::crypto::pkcs8::decrypt

```cpp
expected<secret_bytes, error> decrypt(span<const byte> encrypted_private_key_info,                   // (1)
                                      span<const byte> password, const options& o = {}) noexcept;
expected<secret_bytes, error> decrypt(                                                               // (2)
    const req::declares<family::bytes> auto& encrypted_private_key_info,
    span<const byte> password, const options& o = {}) noexcept;
template<class B, class E> requires req::declares<B, family::bytes>
expected<secret_bytes, error> decrypt(const expected<B, E>& encrypted_private_key_info,              // (3)
                                      span<const byte> password, const options& o = {});
```

The PrivateKeyInfo of an EncryptedPrivateKeyInfo (DER or BER) under its password, in plain memory. Read: PBES2 with
PBKDF2 (HMAC-SHA-1 to SHA-512) or scrypt and AES-128/192/256-CBC, DES-EDE3-CBC, DES-CBC or RC2-CBC; PBES1 (MD5 or
SHA-1 with DES or RC2); the PBEs of PKCS #12 (two- and three-key 3DES, RC2-128, RC2-40), the password then the
BMPString of RFC 7292 (an empty one tried as its two zero bytes and as no bytes, as OpenSSL writes it). The
PrivateKeyInfo it decrypts to is read as BER, as OpenSSL reads it (an indefinite length, a string in pieces, a length
in more bytes than it needs), and returned as DER: one in BER in its definite form, one in DER as it decrypted. What is
checked is that the bytes are one SEQUENCE (in DER or BER), not that they are a PrivateKeyInfo: a SEQUENCE that is not
a key is returned, for the reader of the caller to judge, and one that is a SEQUENCE by a DER header (a definite
length in its shortest form over the rest) but reads as neither DER nor BER is returned as it decrypted. The key types call it from their `from_pem(text, password)` and
`from_pkcs8_der(der, password)`, whose readers then judge the key.

1. The EncryptedPrivateKeyInfo as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once,
   at the call, into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The EncryptedPrivateKeyInfo as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes
   with their owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../core/expected/README.md) of such an object, passed whole
   (`decrypt(io::read_file(p), password)`), taken as its value: read as the object of (2) is, with no `*` at the
   call; without a value, `bad_expected_access<E>` with the error's message.

## How it works

The structure is read where it lies, after (1)'s one copy; the count or scrypt's memory it names is held to
`o.max_iterations` and `o.max_memory` (1 000 000 and 256 MiB by default; a program raises them for key files it
trusts) before the derivation runs. The key derived into plain memory decrypts the ciphertext into one block of
plain memory of its size, the padding checked there in constant time. Bytes whose header is not that of one SEQUENCE
over all of them are refused by the header alone, a check of a few bytes with no walk and no allocation. The
PrivateKeyInfo is then read where it decrypted: one in DER is one walk over it and goes to the caller as it is, with no copy, so the plaintext is the one
allocation that grows with the input. One in BER is walked twice and its definite form, no larger than about the
plaintext, written into a second block of plain memory that goes to the caller, the plaintext zeroed when it is let
go of; its lengths are kept in a table of plain memory, one entry per constructed element, while the form is
written, freed before the call returns. The walks are iterative, their depth held to the limit of
[encoding::asn1](../encoding/asn1/README.md). DES and RC2 read every entry of their tables for each lookup (constant
time, several times slower than a table lookup: these ciphers serve old files only).

## Parameters

| Parameter | Description |
|---|---|
| `encrypted_private_key_info` | the EncryptedPrivateKeyInfo |
| `password` | the password's bytes as given: a `secret_bytes`, or a `secret_text` through `as_span()` |
| `o` | the reader's limits: `max_iterations`, `max_memory` ([options](pkcs8-options.md)) |

## Return value

The PrivateKeyInfo, in a [secret_bytes](secret_bytes/README.md), or an error:

- `errc::authentication`, "the key does not decrypt (a wrong password?)", for a wrong password: a padding that does
  not read, and, with the same code and message, a padding that reads before bytes that are not one SEQUENCE. About
  one wrong password in 256 passes the padding by chance, and no MAC in an EncryptedPrivateKeyInfo checks the
  password, so a damaged key and a wrong password cannot be told apart, and one answer for both keeps the answer
  from telling whoever alters the ciphertext whether its padding read;
- `errc::unsupported` for RC4 and every encryption not listed above, named, and for a count past `o.max_iterations`
  (1 000 000 by default) or memory past `o.max_memory` (256 MiB), the message naming the field;
- `errc::malformed` for DER that does not read, a ciphertext of no whole blocks.

## Complexity

The derivation the input names (at most `o.max_iterations` iterations, or `o.max_memory` bytes of scrypt), and linear
in the size of the ciphertext.

## Exceptions

- (1–2) None.
- (3) `bad_expected_access<E>` with the error's message when `encrypted_private_key_info` holds no value.

## Notes

The one answer does not close everything: a padding that reads before one SEQUENCE is a success, so whether the call
succeeds still says whether the padding read for such a plaintext. Two things bound what that tells: every query costs
the key derivation the input names, and the answer has to reach whoever altered the ciphertext. A file that must be
authenticated is sealed with a MAC or a signature over it (PKCS #12's MAC is checked before any decryption).

Nor is the time of a refusal the same for every padding: one that does not read returns before the plaintext is
checked, one that reads goes on to the check of the SEQUENCE and, in the key types' password forms, to the key's
reader; this is accepted while each query costs the file's derivation and the work after the padding stays small
beside it, and it stops holding for a program that lets an outsider submit altered files and time many answers, or for
a cheap derivation (a low count, or OpenSSL's traditional form, which the key types' `from_pem` read with one round of
MD5): a time that did not tell them apart would cost every successful decryption constant work after it, and such a
program limits the rate of its attempts or pads the time of the answer itself.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed25519::private_key::generate();
    const crypto::secret_text password = "pw";
    auto der = crypto::pkcs8::encrypt(key.to_pkcs8_der(), password.as_span(), {.iterations = 1000});
    auto info = crypto::pkcs8::decrypt(der, password.as_span());
    auto back = crypto::ed25519::private_key::from_pkcs8_der(*info);
    println("{}", back->public_key() == key.public_key());
    println("{}",
            crypto::pkcs8::decrypt(der, crypto::secret_text("Pw").as_span()).error().message());
}
```

Output:

```text
true
sgcl::crypto::pkcs8: the key does not decrypt (a wrong password?)
```

## See also

- [encrypt](pkcs8-encrypt.md)
- [mixin::private_key::from_pem](mixin/private_key/from_pem.md): a key type's sealed PEM read
- [sgcl::crypto::pkcs8](pkcs8.md)
