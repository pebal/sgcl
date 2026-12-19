[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::tsp

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    struct request_options;
    class request;
    enum class status : uint8_t;
    enum class failure : uint8_t;
    struct verify_options;
    struct verified;
    class token;
    class response;
    struct respond_options;
    using stamper = function<async::task<expected<token, error>>(request)>;

    expected<vector<byte>, error> respond(span<const byte> request, const x509::certificate& tsa,
                                          const x509::signing_key& key, const respond_options& o);
    stamper local_stamper(const x509::certificate& tsa, const x509::signing_key& key,
                          const respond_options& o);
}
```

`sgcl::crypto::tsp` is the Time-Stamp Protocol of RFC 3161 (with RFC 5816's ESSCertIDv2): a time-stamping
authority (TSA) signs a TSTInfo — the hash of the data, the time, a serial number, a policy — as a CMS SignedData,
and the token proves that the data existed at that time. Both sides are here: a [request](tsp-request/README.md) made
and read, the [response](tsp-response/README.md) and its [token](tsp-token/README.md) read and verified, and the
TSA's [respond](tsp-respond.md). What .NET's `Rfc3161TimestampRequest`, BouncyCastle, `jarsigner -tsa` and the advanced
signatures' levels T and LTA use; Go has none. The transport over HTTP (RFC 3161 §3.4) is the network's: crypto has no
network, and a TSA inside a program ([local_stamper](tsp-local_stamper.md)) needs none. Tested both ways against
OpenSSL's `ts`. **The implementation has not been through an independent cryptographic audit.**

## Rules

- **A token verifies** when its SignerInfo verifies, its signing-certificate attribute (v2, or v1 of SHA-1) names
  the certificate that signed, that certificate's extendedKeyUsage is critical and timeStamping alone (§2.3), and its
  chain verifies at the token's own time (genTime) unless the options name another; revocation is not checked here
  (the advanced signatures' level LT carries it).
- **A response verifies** for its request: granted, the request's imprint, nonce and policy in the token, the TSA's
  certificate in it when the request asked for it.
- **The responder** writes ESSCertIDv2 of SHA-256, a random serial of 159 bits, the request's nonce, its policy
  (one of the TSA's) or the TSA's default; it rejects, as a TimeStampResp, what it cannot grant: badDataFormat, badAlg
  (SHA-1 among them), unacceptedPolicy, unacceptedExtension.
- **Errors**: `errc::verification` for what does not verify, named; `errc::malformed` for bytes that do not read;
  `errc::unsupported` for a hash the module does not have.

## How it works

A token is read once, its SignedData and TSTInfo; the Accuracy is read by position, at most one seconds, one millis
and one micros in that order (anything else: `errc::malformed`). Verifying a token finds its signer by a scan of
the token's certificates, then the options', up to the first that the SignerInfo names, and checks that SignerInfo's
signature over the signed attributes, exactly one signing-certificate attribute naming the certificate that signed,
that certificate's critical extendedKeyUsage of timeStamping alone, and its chain, built from a pool of the token's
certificates and the options', and compares the imprint with the data's digest. Its cost is one signature
verification and one chain build (and the digest of the data when the data is given rather than its digest); nothing
is fetched and no revocation data is read. A request is made, and [respond](tsp-respond.md) grants one, only for
SHA-256, SHA-384 and SHA-512 (respond answers badAlg for another).

## Member types

| Type | Definition |
|---|---|
| [failure](tsp-failure.md) | the failure a rejection names (an enumeration) |
| [request](tsp-request/README.md) | a TimeStampReq: the imprint, the nonce, the policy |
| [request_options](tsp-request_options.md) | the hash, the policy, the nonce and the certificate a request asks |
| [respond_options](tsp-respond_options.md) | the TSA's policy, time, accuracy, ordering, certificates and other policies |
| [response](tsp-response/README.md) | a TimeStampResp: the status and the token |
| [stamper](tsp-stamper.md) | what gets a token for a request: a TSA over HTTP or in the program |
| [status](tsp-status.md) | PKIStatus (an enumeration) |
| [token](tsp-token/README.md) | a TimeStampToken: the time, the imprint, the TSA's signature |
| [verified](tsp-verified.md) | what a verified token establishes: the time, the TSA's chain |
| [verify_options](tsp-verify_options.md) | the TSA's chain's options, its certificate when the token does not carry it |

## Non-member functions

| Function | Description |
|---|---|
| [local_stamper](tsp-local_stamper.md) | a stamper answering from respond(): a TSA in the program |
| [respond](tsp-respond.md) | a TimeStampResp for a TimeStampReq: the TSA's side |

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
                                    {.policy = "1.3.6.1.4.1.67295.1.1"}).value();
    auto resp = crypto::tsp::response::parse(der);

    auto token = resp->verify(req, {.chain = {.roots = roots}});
    println("{} {}", token.has_value(), token->policy());
}
```

Output:

```text
true 1.3.6.1.4.1.67295.1.1
```

## See also

- [cms](cms.md): the SignedData a token is
- [x509::certificate_template](x509-certificate_template.md): `critical_ext_key_usage`, a TSA's certificate
