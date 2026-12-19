[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::esig

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    enum class level : uint8_t;
    enum class commitment : uint8_t;
    struct policy;
    struct place;
    struct validation_data;
    using revocation_source = function<async::task<expected<validation_data, error>>(x509::chain)>;
    struct sign_options;
    struct verify_options;
    enum class timestamp_kind : uint8_t;
    struct timestamp;
    struct report;
}
```

`sgcl::crypto::esig` is the shared model of the advanced electronic signatures of eIDAS: [CAdES](cades.md) (ETSI EN
319 122, on CMS), [XAdES](xades.md) (EN 319 132, on XML Signature) and [JAdES](jades.md) (TS 119 182-1, on JWS),
each at four [levels](esig-level.md) — B-B (signed properties binding the signer's certificate and the claimed time),
B-T (a time-stamp over the signature), B-LT (the certificates and the revocation data that validate it, inside it),
B-LTA (archive time-stamps over all of it, renewed before their algorithms weaken). One set of
[sign_options](esig-sign_options.md) and one [report](esig-report.md) for the three: the levels, the properties and
their verification are the same model, only the encodings differ. The Polish ePUAP, KSeF's XAdES authentication and
the EU's DSS take these forms. **The implementation has not been through an independent audit.**

## Rules

- **Time-stamps come through a [tsp::stamper](tsp-stamper.md), revocation data through a
  [revocation_source](esig-revocation_source.md)**: crypto has no network, and a TSA or validation data of the
  program's own makes every level work offline.
- **Verification is a report, not ETSI EN 319 102-1's validation.** Checked: every signature value and digest, the
  signing certificate's binding (signing-certificate-v2, SigningCertificateV2, x5t#S256), the chain to the program's
  anchors at the proven time, every time-stamp, for B-LT the revocation data showing every certificate of the chains
  but the root not revoked at the proven time, for B-LTA each archive time-stamp over its input with its TSA's chain
  at the next one's time. Not done: signature policy processing, the EU trusted lists and the qualified status.
- **The data a signature covers is handed back** (CAdES `content`, JAdES `payload`, XAdES `references`): a program
  reads what was verified, never its own lookup.
- **Errors**: `errc::verification` for what does not verify or a level below `require`, the reason named;
  `errc::malformed` for what does not read; `errc::unsupported` for an algorithm or a form the module does not take;
  the stamper's and the revocation source's errors as they come.

## How it works

A verification fetches nothing: it reads the signature once and works with the certificates, the time-stamps and
the revocation data the signature carries and the options give. Of each signature it checks the value and the
digests it covers; the archive time-stamps, oldest first, each over its input and its TSA's chain judged at the next
one's time (the last at `o.at`, else now); the signature time-stamps over the signature value, their TSAs judged at
the first archive time-stamp's time when B-LTA is reached (else at `o.at` or now); the signer's chain at the proven
time, the earliest signature time-stamp's (else at `o.at` or now); then the revocation data, and the level reached is
held to `o.require`.

The certificates of a verification are gathered once into one pool, each once (the signature's, the options'
intermediates, each token's own), and a chain is built for each time-stamp from that pool; a token that does not
carry its signer's certificate finds it through one index of the signature's certificates, made once, rather than
by a scan of them; a signature time-stamp repeated in a signature is verified once. Only an imprint of SHA-256, SHA-384 or SHA-512 makes a time-stamp: a
signature time-stamp of another hash (SHA-1 among them) is `errc::verification`, an archive time-stamp of one ends
B-LTA. A signature time-stamp that does not verify fails the verification; an archive time-stamp that does not
verify ends B-LTA there (the later ones are not checked, the reason is kept), and the signature still reaches B-LT
when its data shows it. At most 64 archive time-stamps of a signature are checked: with more, B-LTA is not reached.

For B-LT every certificate but the root of the signer's chain and of each signature time-stamp's TSA chain is
shown not revoked at that chain's time (the signer's at the proven time, a TSA's at its token's time) by an OCSP
response or a CRL of its issuer that verifies and is current at or after that time: the OCSP responses first, then
the CRLs, in the order the data holds them, the first that shows a status deciding. A certificate revoked at or
before that time, or one no data shows, leaves the signature at B-T with the reason named (`errc::verification`
when `o.require` asks more). The archive time-stamps' TSA chains are not checked against revocation data. Each
OCSP response's and CRL's signature is checked once for each issuer met (a CRL of another issuer is passed over
unchecked) and its status read once for each certificate and its issuer: at most (responses + CRLs) × issuers
signature checks and (responses + CRLs) × certificates status reads, however many chains and time-stamps share
them. That check is made once for a CAdES or XAdES verification, once for each signature of a JAdES serialization.

Signing awaits the stamper for each time-stamp and the revocation source for each chain;
[extending](cades-extend.md) does the same for the levels it adds, verifies nothing of what is there and adds only
what the signature does not hold yet.

## Member types

| Type | Definition |
|---|---|
| [commitment](esig-commitment.md) | a commitment type of ETSI TS 119 172-1 (an enumeration) |
| [level](esig-level.md) | B-B, B-T, B-LT, B-LTA (an enumeration) |
| [place](esig-place.md) | where the signature was made |
| [policy](esig-policy.md) | a signature policy: its OID and the hash of its document |
| [report](esig-report.md) | what the verification of one signature established |
| [revocation_source](esig-revocation_source.md) | what fetches the validation data of a chain |
| [sign_options](esig-sign_options.md) | how a signature is made: the level, the stamper, the properties |
| [timestamp](esig-timestamp.md) | a time-stamp of a signature, verified |
| [timestamp_kind](esig-timestamp_kind.md) | what a time-stamp stamped (an enumeration) |
| [validation_data](esig-validation_data.md) | the certificates, OCSP responses and CRLs of B-LT |
| [verify_options](esig-verify_options.md) | the anchors, the time, the level required |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA, a signer and a TSA it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::cades::sign(string("Umowa nr 7/2026").as_span(), signer, key,
                                  {.level = crypto::esig::level::b_t,
                                   .timestamps = stamper,
                                   .certificates = {ca},
                                   .commitment = crypto::esig::commitment::proof_of_approval});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    const auto& r = v->signatures[0];
    println("{} {}", r.level == crypto::esig::level::b_t, r.signer[0].subject().common_name());
}
```

Output:

```text
true Jan Kowalski
```

## See also

- [cades](cades.md), [xades](xades.md), [jades](jades.md)
- [tsp](tsp.md): the time-stamps
- [x509::revocation_list](x509-revocation_list/README.md), [x509::ocsp_response](x509-ocsp_response/README.md): the validation data
