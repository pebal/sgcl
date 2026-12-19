[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::verify

```cpp
[[nodiscard]] expected<verified, error> verify(string_view signature,
                                               const esig::verify_options& o = {});
```

Every signature of the serialization verified (compact, flattened or general), and the level each reaches: the
signer found by `x5t#S256` among `x5c` and `o.chain`'s intermediates, `alg` the signer's key's, the JWS signature
over the signing input, the chain at the proven time; the sigTst over the signature value; the validation data of
anyValData (xVals, rVals) for B-LT; each arcTst over its input, its TSA at the next one's time. The claimed time is
`iat`, or `sigT` of a signature made before 2025-07-15. A `crit` naming a parameter the module does not take, and
`b64` (RFC 7797): `errc::unsupported`.

## How it works

The payload is kept once for every signature of the serialization, a view of the text read, never copied; a detached
payload is encoded once. Each signature (at most 64; a general serialization of more is refused before any of them is
read) is verified on its own: its JWS signature over the signing input (the protected header, a dot, the payload),
hashed in parts and never built (an Ed25519 signature alone gets the input built, as Ed25519 takes the message whole,
and freed after its check); a signature repeated in the serialization (the same protected header and the same
signature value) has that signature checked once, the rest of it per copy. Then its etsiU elements are read, its
certificates (x5c, xVals, the tokens' own) are gathered once into one pool for its time-stamps' chains, and one
revocation check is made for it ([esig](esig.md#how-it-works)). An archive time-stamp's input is the payload, the
protected header and the signature, each followed by a dot, then the etsiU elements before it: the front, the payload
and a dot, is hashed once for each hash in the whole verification, each signature continuing a copy, and its archive
time-stamps (at most 64, checked in order up to the first that fails) carry one hash state for each hash they use
along those elements, so the input is hashed once for each hash, not once for each time-stamp. The arcTst of an etsiU
in clear JSON is not verified (it would need JSON canonicalization), and the signature does not reach B-LTA. A
signature time-stamp repeated in a signature is verified once.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a JAdES signature, its payload attached, read where it lies and not kept |
| `o` | the anchors, the time, the level required ([verify_options](esig-verify_options.md)) |

## Return value

What was established ([verified](jades-verified.md)), or `errc::verification` for what does not verify, `errc::malformed` for text that does not read (a general serialization of no signatures among it), `errc::unsupported` for a general serialization of more than 64 signatures and for what the module does not take.

## Complexity

Linear in the serialization's size, plus the payload hashed once for each distinct signature (a different protected header or signature value; at most 64, each must verify for the next to be checked) and once for each archive time-stamp hash (at most 3). Each signature beyond the first costs its own bytes: its header, its certificates, its chain. The archive time-stamps' input (at most 64 of them, checked in order up to the first that fails, each over the parts before it) hashed once for each hash they use. A signature verification per signature and per time-stamp (a signature time-stamp repeated is verified once), a chain built per time-stamp from one pool of the signature's certificates, and each OCSP response's and CRL's signature checked once for each issuer, its status once for each certificate of the signer's and the time-stamp authorities' chains, once for each signature.

## Exceptions

None: what does not verify is an error value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    // a CA and a signer it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::jades::sign(string("payload").as_span(), signer, key,
                                 {.signing_time =
                                      time::datetime::from_unix(1800000000, time::zone::utc())});
    auto v = crypto::jades::verify(*s, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].signing_time->unix_seconds());
}
```

Output:

```text
1800000000
```

## See also

- [verify_detached](jades-verify_detached.md), [verified](jades-verified.md)
- [sgcl::crypto::jades](jades.md)
