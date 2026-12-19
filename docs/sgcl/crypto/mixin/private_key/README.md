[sgcl](../../../README.md) › [crypto](../../README.md) › [mixin](../README.md)

# sgcl::crypto::mixin::private_key\<D\>

```cpp
#include <sgcl/crypto/mixin/private_key.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::mixin {
    template<class D>
    class private_key;
}
```

`mixin::private_key<D>` is the provider of [family::private_key](../../family/private_key.md), the base every
private key of the module carries:
[ed25519](../../ed25519-private_key/README.md), [ed448](../../ed448-private_key/README.md),
[p256](../../p256-private_key/README.md), [p384 and p521](../../p384.md)'s `private_key` and
[ecdh_key](../../p256-ecdh_key/README.md), [rsa](../../rsa-private_key/README.md),
[x25519](../../x25519-private_key/README.md), [x448](../../x448-private_key/README.md), the
[ML-DSA](../../mldsa65-private_key/README.md) and [SLH-DSA](../../slhdsa_sha2_128s-private_key/README.md) parameter sets
and [hpke](../../hpke-private_key/README.md). Each declares the family in its own `families` line, a key held in
the object itself, move-only, with its `public_key()`; the provider declares nothing.

For the keys with a PKCS #8 form the mixin also carries, once for all of them, the forms that read and write the key
as PEM and under a password: [from_pem](from_pem.md), [from_pkcs8_der](from_pkcs8_der.md) of an
EncryptedPrivateKeyInfo, [to_pem](to_pem.md) and [to_pkcs8_der](to_pkcs8_der.md) under a password. Each is built on
what the class itself declares, its PKCS #8 PrivateKeyInfo both ways (`from_pkcs8_der(der)`, `to_pkcs8_der()`), so a
key file of any kind is read and written by the same calls, as Go's `x509.ParsePKCS8PrivateKey` and
`x509.MarshalPKCS8PrivateKey` with `pem.Decode` and `pem.Encode` do it for every kind.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Who has the PEM forms.** The keys of Ed25519, Ed448, X25519, X448, ECDSA and ECDH on the NIST curves, and RSA.
  ML-DSA, SLH-DSA and HPKE have no PKCS #8 form here, so none of the mixin's forms: `mldsa65::private_key::from_pem`
  does not compile. They are private keys all the same, members of
  [family::private_key](../../family/private_key.md).
- **The forms are the class's own.** Each is a template whose one parameter defaults to `D` and must be `D`, and
  exists only for a class with `to_pkcs8_der()` and `from_pkcs8_der(der)` of its own: `p256::private_key::from_pem`
  gives a `p256::private_key`. A class whose own `to_pkcs8_der()` and `from_pkcs8_der(der)` hide the provider's forms
  names them beside its own with `using`, as every key of the module with a PKCS #8 form does.
- **An empty base.** The key keeps its size, its layout and its manners: it stays move-only. The provider's default
  constructor is public and its copy constructor and assignment protected: it is copied only with its class, never
  taken by value apart from it.
- **The labels.** Every key reads `PRIVATE KEY` (PKCS #8) and, with a password, `ENCRYPTED PRIVATE KEY`; an ECDSA key
  also `EC PRIVATE KEY` (SEC 1) and an RSA key `RSA PRIVATE KEY` (PKCS #1), those two also under OpenSSL's
  traditional encryption (`Proc-Type` and `DEK-Info`). An ECDH key reads only `PRIVATE KEY`. A block of any other
  key's label is `errc::malformed`. Every key writes `PRIVATE KEY` and `ENCRYPTED PRIVATE KEY`, the forms OpenSSL,
  Go, Java and .NET read.
- **The messages** carry the prefix of their type where it has one, `sgcl::crypto::p256: `, `sgcl::crypto::rsa: `;
  the keys of the 25519 and 448 curves have none.
- **Secrets stay out of managed memory.** The base64 of a block is decoded straight into a
  [secret_bytes](../../secret_bytes/README.md), and so is a decrypted PKCS #8; [to_pem](to_pem.md) without a password
  gives a [secret_text](../../secret_text/README.md), text that is a secret, read where it is used through
  `as_string_view()` or `as_span()`. What is sealed under a password is ciphertext, no secret, a `string` or a
  `vector<byte>`.
- **The options are an overload.** Each form with a password comes without options, with
  [pkcs8::options](../../pkcs8-options.md)' defaults (PBES2, PBKDF2-HMAC-SHA-256 of 600 000 iterations, AES-256-CBC,
  and the reader's limits), and with them. A key's own header only declares `pkcs8::options`: a program that names
  them includes `sgcl/crypto/pkcs8.h`, which `sgcl/crypto.h` does.
- **A key moved from is no key:** the forms that write it throw `logic_error`, as every operation on such a key does.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

The forms are written once, over the class's own PKCS #8, and exist only for a class that has one: they are not
generated for ML-DSA, SLH-DSA and HPKE, which pay nothing for them. A read finds the first private key block of the
text, decodes its base64 into one `secret_bytes` and gives it to the class's reader; with a password the
EncryptedPrivateKeyInfo is decrypted into a second `secret_bytes` first, at the cost of the key derivation it names.
A write takes the class's PKCS #8 and writes the PEM into storage of its exact size, which becomes the
`secret_text` without a copy, or seals it as
[pkcs8::encrypt](../../pkcs8-encrypt.md) does. Nothing is allocated in managed memory but the ciphertext of a sealed
key.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The key that carries the provider and names itself as the argument (`class private_key : public mixin::private_key<private_key>`). Its PEM forms ask it for `to_pkcs8_der()`, a `secret_bytes`, and `from_pkcs8_der(der)`, an `expected` of the key. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public; the copy constructor and the copy assignment protected: the provider is copied only with its class |

#### PEM and sealed forms

| Function | Description |
|---|---|
| [from_pem](from_pem.md) | the key of PEM text, encrypted or not (static) |
| [from_pkcs8_der](from_pkcs8_der.md) | the key of an EncryptedPrivateKeyInfo under its password (static) |
| [to_pem](to_pem.md) | the key as PEM, or sealed under a password |
| [to_pkcs8_der](to_pkcs8_der.md) | the EncryptedPrivateKeyInfo of the key under a password |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <utility>

using namespace sgcl;

// A key of the program: a device's key, an ed25519 key under a type of the program's own. The class
// gives its PKCS #8 both ways; the provider gives the PEM forms and the forms under a password.
class device_key
    : public crypto::mixin::private_key<device_key> {
public:
    using crypto::mixin::private_key<device_key>::from_pkcs8_der;

    static device_key generate() {
        return device_key(crypto::ed25519::private_key::generate());
    }

    static expected<device_key, crypto::error> from_pkcs8_der(span<const byte> der) noexcept {
        auto key = crypto::ed25519::private_key::from_pkcs8_der(der);
        if (!key) {
            return unexpected(key.error());
        }
        return device_key(std::move(*key));
    }

    crypto::secret_bytes to_pkcs8_der() const {
        return _key.to_pkcs8_der();
    }

private:
    explicit device_key(crypto::ed25519::private_key key) : _key(std::move(key)) {}

    crypto::ed25519::private_key _key;
};

int main() {
    // the provider's PEM forms: a key sealed under a password and read back
    auto key = device_key::generate();
    // a low count for the example; the default is 600 000
    const crypto::secret_text password = "correct horse";
    string pem = key.to_pem(password.as_span(), {.iterations = 1000});
    auto back = device_key::from_pem(pem.as_span(), password.as_span());
    println("{} {}", pem.starts_with("-----BEGIN ENCRYPTED PRIVATE KEY-----"),
            back && back->to_pkcs8_der() == key.to_pkcs8_der());
    auto wrong = device_key::from_pem(pem.as_span(), crypto::secret_text("wrong horse").as_span());
    println("{}", wrong.has_value());
}
```

Output:

```text
true true
false
```

## See also

- [family::private_key](../../family/private_key.md): the contract, and how a function takes any private key
- [family::public_key](../../family/public_key.md): the family of the public halves
- [the mixins of crypto](../README.md)
- [pkcs8](../../pkcs8.md): the encryption under a password, for any PrivateKeyInfo
- [read_secret](../../read_secret.md): a key file read as a secret
- [sgcl::crypto](../../README.md)
