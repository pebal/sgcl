[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::decrypt

```cpp
expected<decrypted, error> decrypt(span<const byte> message,
                                   const vector<secret_key>& keys,
                                   const vector<certificate>& verify_with = {});
```

Returns the plaintext of `message`, armored or binary, for one of `keys`, and the signatures inside it checked against
`verify_with`. The session key comes from the first PKESK addressed to one of the keys (or anonymous) that the key
opens: X25519 and X448 of v6 keys; RSA, X25519 and ECDH of v4 keys. The data is SEIPD v2 (OCB, GCM, EAX) or, read only,
SEIPD v1 with its MDC; compressed data inside is decompressed when the program links sgcl compress
([openpgp](openpgp.md)). The plaintext is a [secret_bytes](secret_bytes/README.md) of the
[decrypted](openpgp-decrypted.md); a signature that does not verify is a [verification](openpgp-verification.md) with
its reason, not an error.

## How it works

The message is read whole: its packets, a packet's partial bodies joined into one block of plain memory of their summed
size (the parts checked against the data in a first walk, copied in a second: no growth), then the data opened into
plain memory, about two or three times the message at the peak. A program that decrypts an armored message of 8 MiB
whole in a loop peaked at about 100 MB, its own copies of the message included. Compressed data is decoded into plain
memory too, each layer growing by doubling from four times its compressed data up to the decompression limit, and every
block it outgrows zeroed; nothing of the plaintext goes to managed memory. A v6 PKESK is one X25519 or X448 exchange; an
RSA PKESK one private operation, CRT and blinded, its EME-PKCS1-v1_5 decoded in constant time: a decoding that fails
yields a session key of its own (HMAC-SHA256 of the ciphertext under a key from the private exponent), so that it fails
as data that does not open, with the same error after the same work. Anonymous PKESKs cost at most 16 private operations
a call, each candidate tried on the data, one pass over it each. Decompression of all layers together is held to 64
times the message and 16 MiB; the signatures inside to the budgets of [verify](openpgp-verify.md). A message of any size
goes through [decrypt_stream](openpgp-decrypt_stream.md).

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message, armored or binary |
| `keys` | the secret keys to try |
| `verify_with` | the certificates the signatures inside are checked against; none by default |

## Return value

The [decrypted](openpgp-decrypted.md) data, or an [error](error/README.md): [errc::invalid_key](errc.md) when the
message is for none of the keys, [errc::authentication](errc.md) when its data does not open (changed, cut),
[errc::malformed](errc.md) for a message that cannot be read or decompresses past its limit (an armored one also when
its tail line is not its head line with END for BEGIN, RFC 9580 6.2: missing, cut, of another label or without its
dashes; white space before the head line is skipped),
[errc::unsupported](errc.md) for what is outside the profile (SED, LibrePGP's packet 20, ElGamal, a compressed message
without sgcl compress linked), [errc::closed](errc.md) when a key of `keys` was closed
([secret_key::close](openpgp-secret_key/close.md)), before the message is read.

## Complexity

Linear in the size of `message`, the work per session key packet constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

// RFC 9580 A.4: the secret key of A.3's certificate, unprotected
const char a4[] = R"(-----BEGIN PGP PRIVATE KEY BLOCK-----

xUsGY4d/4xsAAAAg+U2nu0jWCmHlZ3BqZYfQMxmZu52JGggkLq2EVD34laMAGXKB
exK+cH6NX1hs5hNhIB00TrJmosgv3mg1ditlsLfCsQYfGwoAAABCBYJjh3/jAwsJ
BwUVCg4IDAIWAAKbAwIeCSIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJBScJAgcCAAAAAK0oIBA+LX0ifsDm185Ecds2v8lwgyU2kCcUmKfvBXbAf6rh
RYWzuQOwEn7E/aLwIwRaLsdry0+VcallHhSu4RN6HWaEQsiPlR4zxP/TP7mhfVEe
7XWPxtnMUMtf15OyA51YBMdLBmOHf+MZAAAAIIaTJINn+eUBXbki+PSAld2nhJh/
LVmFsS+60WyvXkQ1AE1gCk95TUR3XFeibg/u/tVY6a//1q0NWC1X+yui3O24wpsG
GBsKAAAALAWCY4d/4wKbDCIhBssYbE8GCaaX5NUt+mxyKwwfHifBilZwj2Ul7Ce6
2azJAAAAAAQBIKbpGG2dWTX8j+VjFM21J0hqWlEg+bdiojWnKfA5AQpWUWtnNwDE
M0g12vYxoWM8Y81W+bHBw805I8kWVkXU6vFOi+HWvv/ira7ofJu16NnoUkhclkUr
k0mXubZvyl4GBg==
-----END PGP PRIVATE KEY BLOCK-----
)";

// RFC 9580 A.8.5: a message to it, X25519 and AES-128 in OCB
const char a8[] = R"(-----BEGIN PGP MESSAGE-----

wV0GIQYSyD8ecG9jCP4VGkF3Q6HwM3kOk+mXhIjR2zeNqZMIhRmHzxjV8bU/gXzO
WgBM85PMiVi93AZfJfhK9QmxfdNnZBjeo1VDeVZheQHgaVf7yopqR6W1FT6NOrfS
aQIHAgZhZBZTW+CwcW1g4FKlbExAf56zaw76/prQoN+bAzxpohup69LA7JW/Vp0l
yZnuSj3hcFj0DfqLTGgr4/u717J+sPWbtQBfgMfG9AOIwwrUBqsFE9zW+f1zdlYo
bhF30A+IitsxxA==
-----END PGP MESSAGE-----
)";

int main() {
    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(crypto::openpgp::secret_key::parse(string(a4).as_span()).value());
    auto d = crypto::openpgp::decrypt(string(a8).as_span(), keys);
    println("{}", string(d->data.as_span()));

    vector<crypto::openpgp::secret_key> other;
    other.push_back(crypto::openpgp::secret_key::generate({}));
    println("{}", crypto::openpgp::decrypt(string(a8).as_span(), other).error().message());
}
```

Output:

```text
Hello, world!
OpenPGP: the message is not encrypted to any of these keys (or its session key does not open)
```

## See also

- [encrypt](openpgp-encrypt.md): the reverse
- [decrypt_stream](openpgp-decrypt_stream.md): a message of any size
- [decrypted](openpgp-decrypted.md): what it gives
- [sgcl::crypto::openpgp](openpgp.md)
