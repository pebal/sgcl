[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [secret_key](README.md)

# sgcl::crypto::openpgp::secret_key::to_armor

```cpp
secret_text to_armor() const;                          // (1)
string to_armor(span<const byte> passphrase) const;    // (2)
```

Returns the key as ASCII armor, `-----BEGIN PGP PRIVATE KEY BLOCK-----`, without a CRC, what every RFC 9580
implementation reads.

1. The secrets in the clear, text that is a secret, in a [secret_text](../secret_text/README.md): plain memory,
   zeroed when it goes, never in managed memory.
2. Every secret protected as RFC 9580 §5.5.3 writes it with S2K usage 253: Argon2id (3 passes, 4 lanes, 64 MiB, one
   fresh salt for the call) gives a key, and AES-256-OCB seals the secret with the public key packet as its additional
   data, as `sq key password` writes it. Ciphertext, no secret: text that may lie anywhere, so a `string`.

## How it works

The binary key is made in plain memory, each key packet in a block of its exact size and the whole in one block of its
exact size, so no growth leaves a copy of a secret behind; each block is zeroed when it goes. (1) writes the armor
straight into storage of its exact size, the base64 and its line breaks in place, with no text between, and that
storage becomes the `secret_text` without a copy. (2) seals every secret first and only then writes the armor into a
managed `string`: what reaches managed memory is the protected form. Every key packet of the call is protected under
the one Argon2 specifier, so the passphrase is derived once whatever the key's count of subkeys; each packet has its
own random 15-byte OCB nonce, and its packet type enters the HKDF that makes its key from the derivation (§5.5.3).
Reading the key back costs one derivation too: [parse](parse.md) derives once per distinct specifier, and this one
asks 192 MiB of memory × passes (64 MiB, three passes) of the 1 GiB a call that its default
[limits](../openpgp-limits.md) allow.

## Parameters

| Parameter | Description |
|---|---|
| `passphrase` | the passphrase that protects the secrets, not empty |

## Return value

- (1) The armored text in a `secret_text`.
- (2) The armored text.

## Complexity

Linear in the size of the key; (2) also one Argon2 derivation of 64 MiB, three passes, a call.

## Exceptions

- `invalid_argument` for a v4 key: nothing v4 is written.
- (2) `invalid_argument` for an empty passphrase: the key unprotected is (1).
- `logic_error` after [close](close.md).

## Notes

The `secret_text` of (1) belongs on the stack: it is read where it is used, `as_span()` to write it to a file and to
give it to [parse](parse.md), which reads bytes, `as_string_view()` where text is read, so the key in the clear never
passes through a managed `string`.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    const crypto::secret_text passphrase = "correct horse battery staple";
    string protected_key = key.to_armor(passphrase.as_span());
    println("{}", protected_key.starts_with("-----BEGIN PGP PRIVATE KEY BLOCK-----"));

    println("{}", crypto::openpgp::secret_key::parse(protected_key.as_span()).error().message());
    auto back = crypto::openpgp::secret_key::parse(protected_key.as_span(), passphrase.as_span());
    println("{}", back.has_value());

    crypto::secret_text clear = key.to_armor();
    println("{}", crypto::openpgp::secret_key::parse(clear.as_span()).has_value());
}
```

Output:

```text
true
OpenPGP: the secret key does not open with this passphrase
true
true
```

## See also

- [parse](parse.md): the reverse
- [secret_text](../secret_text/README.md): where the key in the clear is kept
- [argon2](../argon2/README.md), [aes_ocb](../aes_ocb/README.md): what protects it
- [sgcl::crypto::openpgp::secret_key](README.md)
