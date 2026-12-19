[sgcl](../../../README.md) › [crypto](../../README.md) › [mixin](../README.md) › [private_key](README.md)

# sgcl::crypto::mixin::private_key\<D\>::from_pkcs8_der

```cpp
template<class K = D>
static expected<K, error> from_pkcs8_der(span<const byte> encrypted_der,                            // (1)
                                         span<const byte> password) noexcept;
template<class K = D>
static expected<K, error> from_pkcs8_der(span<const byte> encrypted_der,                            // (2)
                                         span<const byte> password,
                                         const pkcs8::options& o) noexcept;
template<class K = D>
static expected<K, error> from_pkcs8_der(const req::declares<family::bytes> auto& encrypted_der,    // (3)
                                         span<const byte> password) noexcept;
template<class K = D>
static expected<K, error> from_pkcs8_der(const req::declares<family::bytes> auto& encrypted_der,    // (4)
                                         span<const byte> password,
                                         const pkcs8::options& o) noexcept;
template<class K = D, class B, class E> requires req::declares<B, family::bytes>
static expected<K, error> from_pkcs8_der(const expected<B, E>& encrypted_der,                       // (5)
                                         span<const byte> password);
template<class K = D, class B, class E> requires req::declares<B, family::bytes>
static expected<K, error> from_pkcs8_der(const expected<B, E>& encrypted_der,                       // (6)
                                         span<const byte> password,
                                         const pkcs8::options& o);
```

Makes the key of an EncryptedPrivateKeyInfo (DER) under its password: decrypted as
[pkcs8::decrypt](../../pkcs8-decrypt.md) decrypts it, the PrivateKeyInfo then read by the class's own
`from_pkcs8_der(der)` ([ed25519](../../ed25519-private_key/from_pkcs8_der.md), [p256](../../p256-private_key/from_pkcs8_der.md),
[rsa](../../rsa-private_key/from_pkcs8_der.md), …), which these forms stand beside. A PrivateKeyInfo that decrypts in
BER (an indefinite length, a string in pieces, a length in more bytes than it needs) is read as OpenSSL reads it,
through its definite form. The decrypted key, and the definite form of one in BER, go into a
[secret_bytes](../../secret_bytes/README.md), never into managed memory.

- (1, 3, 5) Under [pkcs8::options](../../pkcs8-options.md)' default limits.
- (2, 4, 6) Under the limits of `o`.
- (1–2) The EncryptedPrivateKeyInfo as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied
  once, at the call, into a managed buffer of its length, since what the parse reads are views of the bytes.
- (3–4) The EncryptedPrivateKeyInfo as an object of the [bytes](../../../core/family/bytes.md) family, which keeps
  its bytes with their owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
- (5–6) An [expected](../../../core/expected/README.md) of such an object, passed whole
  (`from_pkcs8_der(io::read_file(p), password)`), taken as its value: read as the object of (3–4) is, with no `*` at
  the call; without a value, `bad_expected_access<E>` with the error's message.

The forms are there for every key with a PKCS #8 form ([the mixin](README.md#rules)), not for ML-DSA, SLH-DSA and
HPKE. Each is a template whose one parameter, `K`, is the class itself, its default, and must be it: a
form of the class's own, never of another key.

## Parameters

| Parameter | Description |
|---|---|
| `encrypted_der` | the EncryptedPrivateKeyInfo |
| `password` | the password, its bytes as given (UTF-8 as OpenSSL takes it): a `secret_bytes`, or a `secret_text` through `as_span()` |
| `o` | (2, 4, 6) the reader's limits, [pkcs8::options](../../pkcs8-options.md)' `max_iterations` and `max_memory` |

## Return value

The key, or a [crypto::error](../../error/README.md), its message after the prefix of the type where it has one:

- `errc::authentication`, "the key does not decrypt (a wrong password?)", for every failure after the decryption: a
  padding that does not read, a padding that reads before bytes that are not one SEQUENCE (in DER or BER), and every
  refusal of the class's `from_pkcs8_der` of the decrypted key (a key of another algorithm, a bad scalar). No MAC
  checks the password of an EncryptedPrivateKeyInfo, about one wrong password in 256 passes the padding by chance,
  and a second answer would tell whoever alters the ciphertext whether its padding read; so a key of another kind
  sealed under the right password reads as a wrong password too, and [pkcs8::decrypt](../../pkcs8-decrypt.md)
  followed by the class's `from_pkcs8_der(der)` gives the reader's own error;
- the other errors of [pkcs8::decrypt](../../pkcs8-decrypt.md): `errc::malformed` for DER that cannot be read,
  `errc::unsupported` for an encryption it does not read and for a derivation past the limits (1 000 000 iterations,
  256 MiB of scrypt by default), the message naming the field.

## Complexity

Linear in the size of `encrypted_der`, and the key derivation the encryption names (at most `max_iterations`
iterations, or `max_memory` bytes of scrypt), then the class's reader.

## Exceptions

- (1–4) None.
- (5–6) `bad_expected_access<E>` with the error's message when `encrypted_der` holds no value.

## Notes

`pkcs8::options` is only declared by the keys' own headers: a program that calls (2), (4) or (6) includes
`sgcl/crypto/pkcs8.h`, which `sgcl/crypto.h` does.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::ed448::private_key::generate();
    // sealed with a low count for the example; the default is 600 000
    const crypto::secret_text password = "pw";
    vector<byte> der = key.to_pkcs8_der(password.as_span(), {.iterations = 1000});
    auto back = crypto::ed448::private_key::from_pkcs8_der(der, password.as_span());
    println("{}", back->to_pkcs8_der() == key.to_pkcs8_der());
    auto wrong =
        crypto::ed448::private_key::from_pkcs8_der(der, crypto::secret_text("PW").as_span());
    println("{}", wrong.error().message());

    // an Ed448 key is not an X448 one: the same answer as a wrong password; decrypted first,
    // the reader says why
    println("{}",
            crypto::x448::private_key::from_pkcs8_der(der, password.as_span()).error().message());
    auto info = crypto::pkcs8::decrypt(der, password.as_span());
    println("{}", crypto::x448::private_key::from_pkcs8_der(*info).error().message());
}
```

Output:

```text
true
the key does not decrypt (a wrong password?)
the key does not decrypt (a wrong password?)
offset 9: the key is of another algorithm
```

## See also

- [to_pkcs8_der](to_pkcs8_der.md): the reverse
- [from_pem](from_pem.md): the key of PEM text, an `ENCRYPTED PRIVATE KEY` among them
- [pkcs8::decrypt](../../pkcs8-decrypt.md): the PrivateKeyInfo of an EncryptedPrivateKeyInfo
- [sgcl::crypto::mixin::private_key\<D\>](README.md)
