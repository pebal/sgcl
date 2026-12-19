[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::sign

```cpp
vector<byte> sign(span<const byte> data, const secret_key& key,
                  const sign_options& o = {});
```

Returns `data` signed by `key` with a v6 salted signature over SHA-512 (RFC 9580 §5.2.3), made now, in the
[form](openpgp-sign_options-form.md) `o` asks:

- detached, the default: the signature alone, `-----BEGIN PGP SIGNATURE-----`, checked by
  [verify](openpgp-verify.md) against the data;
- inline: a one-pass signature, the data in a literal data packet and the signature, `-----BEGIN PGP MESSAGE-----`;
- cleartext: the text as it is, dash-escaped (a line starting with `-` written `- -`), then the signature over its
  canonical form (§7: spaces and tabs at line ends dropped, lines joined by CRLF), always armored.

The last two are read by [verify_message](openpgp-verify_message.md). The key's primary signs when it may, else its
signing subkey; an Ed25519 key's signature is 64 bytes, an Ed448 key's 114.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the data or text signed |
| `key` | a v6 key that can sign, not revoked, valid now |
| `o` | the form and the armor; [sign_options](openpgp-sign_options.md) |

## Return value

The signature or the signed message.

## Complexity

Linear in the size of `data`: one SHA-512 over it and one signature.

## Exceptions

- `invalid_argument` when `key` is revoked, has no v6 signing key valid now, or is a v4 key (nothing v4 is written).
- `logic_error` when `key` was closed ([secret_key::close](openpgp-secret_key/close.md)).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto signature = crypto::openpgp::sign(string("release 1.4.2").as_span(), key);
    println("{}", string(signature).starts_with("-----BEGIN PGP SIGNATURE-----"));

    auto v = crypto::openpgp::verify(string("release 1.4.2").as_span(), signature,
                                     {key.public_certificate()});
    println("{} {}", v.size(), v[0].valid);
}
```

Output:

```text
true
1 true
```

## See also

- [verify](openpgp-verify.md), [verify_message](openpgp-verify_message.md): the reverse
- [sign_options](openpgp-sign_options.md): the forms
- [sgcl::crypto::openpgp](openpgp.md)
