[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::verify_message

```cpp
[[nodiscard]] expected<verified, error> verify_message(span<const byte> message,
                                                       const vector<certificate>& keys);
```

Reads a signed message, inline-signed (armored or binary) or cleartext-signed (`-----BEGIN PGP SIGNED MESSAGE-----`),
and returns exactly the bytes its signatures cover with one [verification](openpgp-verification.md) per signature,
each checked against `keys` as [verify](openpgp-verify.md) checks one. Of a cleartext message the data is its text as
signed: the dash-escapes undone, spaces and tabs at line ends dropped, lines joined by CRLF, no final line end. A
cleartext message with any armor header but a well-formed `Hash:` list has every signature reported not valid (RFC
9580 §7.1), and a one-pass signature that does not match its signature is reported so (§5.4).

## How it works

An inline message is read as [decrypt](openpgp-decrypt.md) reads the plaintext of one: its packets followed with an
explicit list, compressed data decompressed within 64 times the message and 16 MiB. The signatures are checked within
[verify](openpgp-verify.md)'s budgets. The message is held whole; the result's data is a copy of the signed bytes.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the signed message |
| `keys` | the certificates the signatures are checked against |

## Return value

The [verified](openpgp-verified.md) data and signatures, or an [error](error/README.md) [errc::malformed](errc.md) for
a message that does not read (no signature in a cleartext message, a header line that is not one, packets that cannot
be read) and the errors of the reading of an inline message.

## Complexity

Linear in the size of `message`. A signature that names its issuer costs at most one public-key operation, one that
names none one per signing key given; byte-identical copies are checked once. A call runs at most 1024 public-key
operations and one more per signing key given.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// RFC 9580 A.3: the signer's certificate
const char a3[] = R"(-----BEGIN PGP PUBLIC KEY BLOCK-----

xioGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laPCsQYf
GwoAAABCBYJjh3/jAwsJBwUVCg4IDAIWAAKbAwIeCSIhBssYbE8GCaaX5NUt+mxy
KwwfHifBilZwj2Ul7Ce62azJBScJAgcCAAAAAK0oIBA+LX0ifsDm185Ecds2v8lw
gyU2kCcUmKfvBXbAf6rhRYWzuQOwEn7E/aLwIwRaLsdry0+VcallHhSu4RN6HWaE
QsiPlR4zxP/TP7mhfVEe7XWPxtnMUMtf15OyA51YBM4qBmOHf+MZAAAAIIaTJINn
+eUBXbki+PSAld2nhJh/LVmFsS+60WyvXkQ1wpsGGBsKAAAALAWCY4d/4wKbDCIh
BssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce62azJAAAAAAQBIKbpGG2dWTX8
j+VjFM21J0hqWlEg+bdiojWnKfA5AQpWUWtnNwDEM0g12vYxoWM8Y81W+bHBw805
I8kWVkXU6vFOi+HWvv/ira7ofJu16NnoUkhclkUrk0mXubZvyl4GBg==
-----END PGP PUBLIC KEY BLOCK-----
)";

// RFC 9580 A.6: a cleartext-signed message
const char a6[] = R"(-----BEGIN PGP SIGNED MESSAGE-----

What we need from the grocery store:

- - tofu
- - vegetables
- - noodles

-----BEGIN PGP SIGNATURE-----

wpgGARsKAAAAKQWCY5ijYyIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJAAAAAGk2IHZJX1AhiJD39eLuPBgiUU9wUA9VHYblySHkBONKU/usJ9BvuAqo
/FvLFuGWMbKAdA+epq7V4HOtAPlBWmU8QOd6aud+aSunHQaaEJ+iTFjP2OMW0KBr
NK2ay45cX1IVAQ==
-----END PGP SIGNATURE-----
)";

int main() {
    vector<crypto::openpgp::certificate> keys = {
        crypto::openpgp::certificate::parse(string(a3).as_span()).value()};
    auto v = crypto::openpgp::verify_message(string(a6).as_span(), keys);
    println("{} bytes signed", v->data.size());
    println("{} {}", v->signatures[0].valid, v->signatures[0].created);
}
```

Output:

```text
73 bytes signed
true 2022-12-13T16:08:03Z
```

## See also

- [sign](openpgp-sign.md): the inline and cleartext forms made
- [verify](openpgp-verify.md): a detached signature
- [verified](openpgp-verified.md): what it gives
- [sgcl::crypto::openpgp](openpgp.md)
