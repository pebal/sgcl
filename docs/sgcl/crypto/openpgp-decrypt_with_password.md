[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::decrypt_with_password

```cpp
expected<decrypted, error> decrypt_with_password(span<const byte> message,
                                                 span<const byte> password,
                                                 const vector<certificate>& verify_with = {},
                                                 const limits& l = {});
```

Returns the plaintext of a message encrypted under `password`: a SKESK v6 (Argon2 or iterated S2K, the session key
sealed with the AEAD) before SEIPD v2, or, read only, a SKESK v4 before SEIPD v1 with its MDC — what `sq` and GnuPG
write for a password. The signatures inside are checked against `verify_with`. Every S2K is held to `l` before it is
derived: a message that asks for more Argon2 memory or passes, or more iterated hashing, than the limits allow is
refused before the work.

## How it works

Each SKESK aligned with the data's version is tried in turn, its S2K derived once per distinct specifier and all of the
call's derivations within the [limits](openpgp-limits.md) together. A SKESK v6 seals the session key with an AEAD, so
the right password is known at once; a SKESK v4 has no check of its own, so each distinct session key it gives is a
candidate the data decides, one pass over the data each, at most 16. The rest is [decrypt](openpgp-decrypt.md)'s.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message, armored or binary |
| `password` | the password |
| `verify_with` | the certificates the signatures inside are checked against; none by default |
| `l` | the [limits](openpgp-limits.md) of the S2Ks; by default 256 MiB and 10 passes of Argon2 an S2K, 1 GiB of bytes × passes a call |

## Return value

The [decrypted](openpgp-decrypted.md) data, or an [error](error/README.md): [errc::authentication](errc.md) for a
wrong password, [errc::unsupported](errc.md) for an S2K beyond `l`, the message naming the limit, and the errors of
[decrypt](openpgp-decrypt.md).

## Complexity

Linear in the size of `message`, and the S2K derivations of its distinct specifiers.

## Exceptions

None.

## Notes

RFC 9580's own password messages of A.12 ask 2 GiB of Argon2, its first recommended set, above the default limits: a
program that accepts such messages raises `l.max_argon2_memory` and `l.max_argon2_total` to 2 GiB. What
[encrypt_with_password](openpgp-encrypt_with_password.md) writes (64 MiB, three passes) reads under the defaults.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// RFC 9580 A.10.5: "Hello, world!" under the password "password", AES-128 in OCB
const char a10[] = R"(-----BEGIN PGP MESSAGE-----

wz8GHQcCCwMIVqKY0vXjZFP/z8xcEWZO2520JZDX3EawckG2EsOBLP/76gDyNHsl
ZBEj+IeuYNT9YU4IN9gZ02zSaQIHAgYgpmH3MfyaMDK1YjMmAn46XY21dI6+/wsM
WRDQns3WQf+f04VidYA1vEl1TOG/P/+n2tCjuBBPUTPPQqQQCoPu9MobSAGohGv0
K82nyM6dZeIS8wHLzZj9yt5pSod61CRzI/boVw==
-----END PGP MESSAGE-----
)";

int main() {
    auto d = crypto::openpgp::decrypt_with_password(string(a10).as_span(),
                                                    crypto::secret_text("password").as_span());
    println("{}", string(d->data.as_span()));
    println("{}", crypto::openpgp::decrypt_with_password(string(a10).as_span(),
                                                         crypto::secret_text("passw0rd").as_span())
                      .error()
                      .message());
}
```

Output:

```text
Hello, world!
OpenPGP: the message does not open with this password
```

## See also

- [encrypt_with_password](openpgp-encrypt_with_password.md): the reverse
- [limits](openpgp-limits.md): what a message may ask
- [sgcl::crypto::openpgp](openpgp.md)
