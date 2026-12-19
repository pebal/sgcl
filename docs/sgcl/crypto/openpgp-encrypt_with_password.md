[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::encrypt_with_password

```cpp
expected<vector<byte>, error> encrypt_with_password(span<const byte> data,
                                                    span<const byte> password,
                                                    const encrypt_options& o = {});
```

Returns `data` encrypted under `password`: a random session key wrapped in a SKESK v6, its key derived by Argon2id (3
passes, 4 lanes, 64 MiB, a fresh salt) and HKDF and sealed with the AEAD, and the data in SEIPD v2 with AES-256 in OCB
(or GCM) in chunks of 64 KiB. What `sq encrypt --with-password` makes in the RFC 9580 profile; read by
[decrypt_with_password](openpgp-decrypt_with_password.md).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the plaintext, bytes (a text through `as_span()`) |
| `password` | the password |
| `o` | the armor, the AEAD and the file name; [encrypt_options](openpgp-encrypt_options.md) |

## Return value

The message; the call does not fail.

## Complexity

Linear in the size of `data`, and one Argon2 derivation of 64 MiB.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto message =
        crypto::openpgp::encrypt_with_password(string("the safe's code").as_span(),
                                               crypto::secret_text("correct horse").as_span());
    auto opened =
        crypto::openpgp::decrypt_with_password(*message,
                                               crypto::secret_text("correct horse").as_span());
    println("{}", string(opened->data.as_span()));
    println("{}",
            crypto::openpgp::decrypt_with_password(*message, crypto::secret_text("wrong").as_span())
                .error()
                .message());
}
```

Output:

```text
the safe's code
OpenPGP: the message does not open with this password
```

## See also

- [decrypt_with_password](openpgp-decrypt_with_password.md): the reverse
- [argon2](argon2/README.md): the derivation
- [sgcl::crypto::openpgp](openpgp.md)
