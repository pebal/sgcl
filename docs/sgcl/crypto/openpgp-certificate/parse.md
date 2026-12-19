[sgcl](../../README.md) › [crypto](../README.md) › [openpgp](../openpgp.md) › [certificate](README.md)

# sgcl::crypto::openpgp::certificate::parse

```cpp
static expected<certificate, error> parse(span<const byte> data);
```

Reads one certificate, armored (`PUBLIC KEY BLOCK`, or `PRIVATE KEY BLOCK`: a secret key reads as its certificate) or
binary, and checks every self-signature as it reads: the direct key signature, each user ID's certification, each
subkey's binding and the back-signature of a signing subkey. A binding that does not verify drops what it binds —
a user ID, a subkey — and [problems](problems.md) says what and why; a certificate whose primary key is not
bound at all is still read, and [usable_for_encryption](usable_for_encryption.md) and
[usable_for_signing](usable_for_signing.md) say what it can do. A keyring of several is [parse_all](parse_all.md)'s.

## How it works

The packets are read once, every declared length checked against the data; each self-signature is checked once,
hashing the key and what it binds, its cost charged to the call's budget of 16 times the input and 1 MiB: a binding
past it is dropped and named in [problems](problems.md) as not checked. The certificate keeps the keys' bodies, the
signature packets and the user IDs it read, each once and in managed memory ([certificate](README.md#how-it-works)),
so [to_bytes](to_bytes.md) writes them back.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the certificate, armored or binary |

## Return value

The certificate, or an [error](../error/README.md): [errc::malformed](../errc.md) for data that is not one certificate
(none, more than one, packets that cannot be read, with the offset), [errc::unsupported](../errc.md) for a key
outside the profile (v3, ElGamal, DSA).

## Complexity

Linear in the size of `data`, and one signature check per binding; the checks hash at most 16 times the data and
1 MiB.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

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

int main() {
    // RFC 9580 A.3: a v6 certificate of an Ed25519 key and an X25519 subkey
    auto cert = crypto::openpgp::certificate::parse(string(a3).as_span());
    println("v{} {}", cert->version(), cert->fingerprint());
    println("{}", cert->problems().empty());

    println("{}",
            crypto::openpgp::certificate::parse(string("not a key").as_span()).error().message());
}
```

Output:

```text
v6 CB186C4F0609A697E4D52DFA6C722B0C1F1E27C18A56708F6525EC27BAD9ACC9
true
OpenPGP: a packet header without its top bit
```

## See also

- [parse_all](parse_all.md): a keyring
- [to_armor](to_armor.md), [to_bytes](to_bytes.md): the reverse
- [sgcl::crypto::openpgp::certificate](README.md)
