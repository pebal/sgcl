[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::respond

```cpp
expected<vector<byte>, error> respond(span<const byte> request, const x509::certificate& tsa,
                                      const x509::signing_key& key, const respond_options& o);
```

A TimeStampResp (DER) for a TimeStampReq (DER): the TSA's side. Granted, with a token signed by the TSA's key: a
TSTInfo of the request's imprint, a random serial of 159 bits, genTime (`o.time`, else now), the request's nonce, its
policy when it is one of the TSA's (`o.policy`, `o.policies`) or the TSA's default, the accuracy and the ordering of
`o`; signed attributes of the content type, the message digest and ESSCertIDv2 (SHA-256) of the TSA's certificate;
the certificate and `o.certificates` in the token when the request asks for them. Or a rejection, a TimeStampResp of
its failure and a text: badDataFormat for a request that does not read or is not of version 1, badAlg for an imprint
of SHA-1 or a hash the module does not have, unacceptedPolicy, unacceptedExtension.

## How it works

The request is read where it lies; the TSTInfo, the signed attributes and the SignedData are written once, with one
signature by the key. A program serving RFC 3161 over HTTP answers a POST of `application/timestamp-query` with
these bytes as `application/timestamp-reply`.

## Parameters

| Parameter | Description |
|---|---|
| `request` | the TimeStampReq's bytes, as received |
| `tsa` | the TSA's certificate: extendedKeyUsage critical, timeStamping alone |
| `key` | its private key, of any kind [x509::signing_key](x509-signing_key/README.md) takes but Ed448 (a token's key too) |
| `o` | the policy, the time, the accuracy, the ordering, the certificates, the other policies |

## Return value

The DER of the TimeStampResp, a token granted or a rejection, or a [crypto::error](error/README.md) when the key does
not sign: a failure of a token's key (a removed device, a closed session) with the token's code and message, as
[pkcs11::private_key::sign](pkcs11-private_key/sign.md) gives them; [errc::closed](errc.md) for the key of a closed
PKCS #12 file ([pkcs12::close](pkcs12/close.md)), answered after the checks of `o.policy` and before those of `tsa` and
`key`: with a `tsa` of another key it is `errc::closed`, not `std::invalid_argument`.

## Complexity

Linear in the request's size, and one signature.

## Exceptions

- `std::invalid_argument` for an empty `o.policy` or one that is not an OID, a `tsa` whose key is not `key`, an Ed448
  `key` (RFC 8419 §3 wants SHAKE256 digests for it, which the module does not write), a `tsa` without a critical
  extendedKeyUsage of timeStamping alone.
- `std::runtime_error` from an RSA signature that does not verify under its own key (a fault of the computation, as
  [rsa::private_key::sign_digest](rsa-private_key/sign_digest.md) checks).

A key that does not sign throws nothing: its failure is the error of the result.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a TSA of its own: a CA and a time-stamping certificate it issued
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    crypto::tsp::request req(string("contract.pdf bytes").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1"}).value();
    auto resp = crypto::tsp::response::parse(der);
    println("{}", resp->verify(req, {.chain = {.roots = roots}})->policy());
}
```

Output:

```text
1.3.6.1.4.1.99999.1
```

## See also

- [response::verify](tsp-response/verify.md)
- [local_stamper](tsp-local_stamper.md)
- [sgcl::crypto::tsp](tsp.md)
