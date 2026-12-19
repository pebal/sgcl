[sgcl](../../../README.md) › [crypto](../../README.md) › [mixin](../README.md) › [private_key](README.md)

# sgcl::crypto::mixin::private_key\<D\>::from_pem

```cpp
template<class K = D>
static expected<K, error> from_pem(span<const byte> text) noexcept;                               // (1)
template<class K = D>
static expected<K, error> from_pem(span<const byte> text, span<const byte> password) noexcept;    // (2)
template<class K = D>
static expected<K, error> from_pem(span<const byte> text, span<const byte> password,              // (3)
                                   const pkcs8::options& o) noexcept;
```

Makes the key of PEM text (RFC 7468): the first private key block of the text, `PRIVATE KEY` over a PKCS #8 read as
the class's `from_pkcs8_der` reads it, or the class's second label read by its own reader: `EC PRIVATE KEY` (SEC 1)
for an ECDSA key, [from_sec1_der](../../p256-private_key/from_sec1_der.md), and `RSA PRIVATE KEY` (PKCS #1) for an RSA
key, [from_pkcs1_der](../../rsa-private_key/from_pkcs1_der.md). Its base64 is decoded straight into a
[secret_bytes](../../secret_bytes/README.md): [encoding::pem](../../../encoding/pem/README.md) would put the DER in
managed memory. Text before, between and after the blocks is passed over, as RFC 7468 §5.2 lets it be, and so are
blocks of other labels, whole or cut short (OpenSSL writes `EC PARAMETERS` before `EC PRIVATE KEY`). The text is a
file's bytes, [read_secret](../../read_secret.md)'s, or the program's: `from_pem(crypto::read_secret(path))`.

- (2–3) read an encrypted key with its password: an `ENCRYPTED PRIVATE KEY` (PKCS #8's EncryptedPrivateKeyInfo,
  decrypted as [pkcs8::decrypt](../../pkcs8-decrypt.md) decrypts it), or the class's second label under OpenSSL's
  traditional encryption (RFC 1421's `Proc-Type: 4,ENCRYPTED` and `DEK-Info` headers: AES-128/192/256-CBC,
  DES-EDE3-CBC or DES-CBC, the key by `EVP_BytesToKey` with MD5). A block that is not encrypted is read as (1) reads
  it, the password unused: a program that takes a key file and an optional password has one path. A key that
  decrypts in BER (an indefinite length, a string in pieces, a length in more bytes than it needs) is read as OpenSSL
  reads it, through its definite form. The decrypted key, and the definite form of one in BER, go from the cipher into
  a `secret_bytes`, never into managed memory.
- (2) reads under [pkcs8::options](../../pkcs8-options.md)' default limits, (3) under those of `o`.

The forms are there for every key with a PKCS #8 form ([the mixin](README.md#rules)), not for ML-DSA, SLH-DSA and
HPKE. Each is a template whose one parameter, `K`, is the class itself, its default, and must be it: a
form of the class's own, never of another key.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the PEM text: a file's bytes, [read_secret](../../read_secret.md)'s or the program's |
| `password` | (2–3) the password, its bytes as given (UTF-8 as OpenSSL takes it; a text through `as_span()`) |
| `o` | (3) the reader's limits, [pkcs8::options](../../pkcs8-options.md)' `max_iterations` and `max_memory` |

## Return value

The key, or a [crypto::error](../../error/README.md), its message after the prefix of the type where it has one
(`sgcl::crypto::p256: `):

- `errc::malformed` for text with no private key block, a block without its end, base64 that does not decode, or a
  block of another key's type that is not encrypted ("PEM: a block of another key's type");
- `errc::authentication` for an encrypted key read by (1) ("the key is encrypted: from_pem(text, password)") and, in
  (2–3), "the key does not decrypt (a wrong password?)" for every failure after the decryption: a padding that does
  not read, a padding that reads before bytes that are not one SEQUENCE (in DER or BER), and every refusal of the
  class's reader of the decrypted key (a key of another algorithm, a block of another key's type, a bad scalar). No
  MAC checks the password of an encrypted key, about one wrong password in 256 passes the padding by chance, and a
  second answer would tell whoever alters the ciphertext whether its padding read; so a key of another kind
  encrypted under the right password reads as a wrong password too;
- the errors of the class's readers for the DER of a block that is not encrypted: `errc::unsupported` for a key of
  another algorithm, `errc::malformed`, `errc::invalid_key`.

(2–3) also give the errors of [pkcs8::decrypt](../../pkcs8-decrypt.md): `errc::unsupported` for an encryption it does
not read (RC4, named) and for a derivation past the limits (1 000 000 iterations, 256 MiB of scrypt by default),
the message naming the field.

## Complexity

- (1) Linear in the size of `text`, then that of the class's reader (a multiplication of the base point for the
  elliptic curves' keys).
- (2–3) The same, and the key derivation the encryption names: PBKDF2's or PKCS #12's iterations (at most
  `max_iterations`) or scrypt's work (at most `max_memory` bytes).

## Exceptions

None.

## Notes

`pkcs8::options` is only declared by the keys' own headers: a program that calls (3) includes `sgcl/crypto/pkcs8.h`,
which `sgcl/crypto.h` does.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // the key of RFC 6979, A.2.5, as OpenSSL's `ec` writes it
    const crypto::secret_text text =
        "-----BEGIN EC PRIVATE KEY-----\n"
        "MHcCAQEEIMmvqdhFunUWa1whV2ex1pNOUMPbNuibEnuKYisSD2choAoGCCqGSM49\n"
        "AwEHoUQDQgAEYP7UuiVanTHJYet0xjVtaMBJuJI7Yfps5mliLmDyn7Z5A/4QCLi8\n"
        "maQa6elWKLxk8vGyDC1+n1F3o8KU1EYimQ==\n"
        "-----END EC PRIVATE KEY-----\n";
    auto key = crypto::p256::private_key::from_pem(text.as_span());
    println("{}", encoding::hex::encode(key->public_key().bytes_compressed()));
    println("{}", crypto::p256::ecdh_key::from_pem(text.as_span()).error().message());
    println("{}", crypto::ed25519::private_key::from_pem(text.as_span()).error().message());

    string encrypted = "-----BEGIN ENCRYPTED PRIVATE KEY-----\n"
                       "MC4CAQAw\n"
                       "-----END ENCRYPTED PRIVATE KEY-----\n";
    println("{}", crypto::ed448::private_key::from_pem(encrypted.as_span()).error().message());
    println("{}",
            crypto::rsa::private_key::from_pem(string("no key here").as_span()).error().message());
}
```

Output:

```text
0360fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6
sgcl::crypto::p256: PEM: a block of another key's type
PEM: a block of another key's type
the key is encrypted: from_pem(text, password)
sgcl::crypto::rsa: PEM: no private key block
```

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::x448::private_key::generate();
    // sealed with a low count for the example; the default is 600 000
    const crypto::secret_text password = "correct horse";
    string pem = key.to_pem(password.as_span(), {.iterations = 1000});
    auto back = crypto::x448::private_key::from_pem(pem.as_span(), password.as_span());
    println("{}", back->to_pkcs8_der() == key.to_pkcs8_der());
    auto wrong =
        crypto::x448::private_key::from_pem(pem.as_span(),
                                            crypto::secret_text("Correct horse").as_span());
    println("{}", wrong.error().message());

    // the key's PEM not encrypted, read with the password too
    auto plain = crypto::x448::private_key::from_pem(key.to_pem().as_span(), password.as_span());
    println("{}", plain->to_pkcs8_der() == key.to_pkcs8_der());
}
```

Output:

```text
true
the key does not decrypt (a wrong password?)
true
```

## See also

- [to_pem](to_pem.md): the reverse
- [from_pkcs8_der](from_pkcs8_der.md): the key of an EncryptedPrivateKeyInfo
- [read_secret](../../read_secret.md): a key file read into a `secret_bytes`
- [pkcs8::decrypt](../../pkcs8-decrypt.md): the PrivateKeyInfo of an encrypted key
- [sgcl::crypto::mixin::private_key\<D\>](README.md)
