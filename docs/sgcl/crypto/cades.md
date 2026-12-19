[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::cades

```cpp
#include <sgcl/crypto/cades.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::cades {
    struct verified;
    
    expected<vector<byte>, error> sign(span<const byte> content,
                                       const x509::certificate& signer,
                                       const x509::signing_key& key,
                                       const esig::sign_options& o = {});
    expected<vector<byte>, error> sign_detached(span<const byte> content,
                                                const x509::certificate& signer,
                                                const x509::signing_key& key,
                                                const esig::sign_options& o = {});
    async::task<expected<vector<byte>, error>> async_sign(vector<byte> content,
                                                          x509::certificate signer,
                                                          x509::signing_key key,
                                                          esig::sign_options o) noexcept;
    async::task<expected<vector<byte>, error>> async_sign_detached(vector<byte> content,
                                                                   x509::certificate signer,
                                                                   x509::signing_key key,
                                                                   esig::sign_options o) noexcept;
    expected<vector<byte>, error> extend(span<const byte> signature,
                                         const esig::sign_options& o);
    expected<vector<byte>, error> extend(const req::declares<family::bytes> auto& signature,
                                         const esig::sign_options& o);
    expected<vector<byte>, error> extend_detached(span<const byte> signature,
                                                  span<const byte> content,
                                                  const esig::sign_options& o);
    expected<vector<byte>, error> extend_detached(const req::declares<family::bytes> auto& signature,
                                                  span<const byte> content,
                                                  const esig::sign_options& o);
    async::task<expected<vector<byte>, error>> async_extend(vector<byte> signature,
                                                            esig::sign_options o) noexcept;
    expected<verified, error> verify(span<const byte> signature,
                                     const esig::verify_options& o = {});
    expected<verified, error> verify(const req::declares<family::bytes> auto& signature,
                                     const esig::verify_options& o = {});
    expected<verified, error> verify_detached(span<const byte> signature,
                                              span<const byte> content,
                                              const esig::verify_options& o = {});
    expected<verified, error> verify_detached(const req::declares<family::bytes> auto& signature,
                                              span<const byte> content,
                                              const esig::verify_options& o = {});
}
```

`sgcl::crypto::cades` is CAdES (ETSI EN 319 122-1), the advanced electronic signature on CMS, at the baseline
levels B-B, B-T, B-LT and B-LTA ([esig](esig.md) has the options and the report): what `.p7s` and `.p7m` files of
qualified signatures are, and what PAdES puts in a PDF. Its output verifies as CMS with OpenSSL's `cms -verify`.
Tested against OpenSSL's `cms`, `ts` and `ca`. **The implementation has not been through an independent audit.**

## Rules

- **B-B** signs content-type, message-digest, signing-time and signing-certificate-v2 (ESSCertIDv2 of SHA-256
  without issuerSerial, EN 319 122-1 table 1), and mime-type, commitment-type-indication, signer-location,
  signer-attributes-v2 and signature-policy-identifier when the options ask for them; **B-T** adds the
  signature-time-stamp; **B-LT** the certificates and the CRLs and OCSP responses (RFC 5940) in the SignedData;
  **B-LTA** an archive-time-stamp-v3 with its ats-hash-index-v3, renewed by extend at `b_lta` again.
- **verify reports every SignerInfo** and its level; a SignedData without signing-certificate (v2 or v1) is not
  CAdES and does not verify (CMS's [verify](cms.md) takes it). At most 64 archive time-stamps are checked.

## How it works

The model of the levels, the time-stamps and the revocation data is [esig](esig.md#how-it-works)'s. A verification
reads the SignedData once, takes at most 64 SignerInfos (more: `errc::unsupported`) and makes what they share once:
the content's digest for each hash, the hashes of the certificates and CRLs, sorted, for each hash, one pool of
certificates and one revocation check for all SignerInfos. Each SignerInfo's signer is found through one index of
the certificates, its own signature verified and its chain built; an archive time-stamp costs the reading of its
token and of its hash index, and a time-stamp of the same bytes over the same input at the same time is verified
once in the whole verification ([verify](cades-verify.md#how-it-works)). [extend](cades-extend.md#how-it-works)
takes at most 64 SignerInfos too and raises each; the SignedData's certificates are read once for all of them at B-LT,
and the content and the certificates and CRLs hashed once for all of them at B-LTA.

## Member types

| Type | Definition |
|---|---|
| [verified](cades-verified.md) | what a verification gives: the reports, the content |

## Non-member functions

| Function | Description |
|---|---|
| [async_extend](cades-async_extend.md) | extend as a task |
| [extend](cades-extend.md) | a signature raised to a level |
| [extend_detached](cades-extend_detached.md) | a detached signature raised to a level, its content given |
| [sign, async_sign](cades-sign.md) | a CAdES signature of the content, attached; as a task |
| [sign_detached, async_sign_detached](cades-sign_detached.md) | a CAdES signature of the content, detached; as a task |
| [verify](cades-verify.md) | every SignerInfo verified and its level |
| [verify_detached](cades-verify_detached.md) | verify over the content given |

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
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.67295.1.1"});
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

- [esig](esig.md): the levels, the options, the report
- [cms](cms.md): CMS signatures
- [tsp](tsp.md): the time-stamps
