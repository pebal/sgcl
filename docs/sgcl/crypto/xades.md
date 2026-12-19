[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::xades

```cpp
#include <sgcl/crypto/xades.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::xades {
    struct verified;
    
    expected<string, error> sign_enveloped(const string& document, const x509::certificate& signer,
                                           const x509::signing_key& key,
                                           const esig::sign_options& o = {});
    expected<string, error> sign_detached(span<const byte> data, const string& uri,
                                          const x509::certificate& signer,
                                          const x509::signing_key& key,
                                          const esig::sign_options& o = {});
    expected<string, error> sign_enveloping(span<const byte> data,
                                            const x509::certificate& signer,
                                            const x509::signing_key& key,
                                            const esig::sign_options& o = {});
    async::task<expected<string, error>> async_sign_enveloped(string document,
                                                              x509::certificate signer,
                                                              x509::signing_key key,
                                                              esig::sign_options o) noexcept;
    async::task<expected<string, error>> async_sign_detached(vector<byte> data, string uri,
                                                             x509::certificate signer,
                                                             x509::signing_key key,
                                                             esig::sign_options o) noexcept;
    async::task<expected<string, error>> async_sign_enveloping(vector<byte> data,
                                                               x509::certificate signer,
                                                               x509::signing_key key,
                                                               esig::sign_options o) noexcept;
    expected<string, error> extend(const string& signed_document, const esig::sign_options& o);
    expected<string, error> extend_detached(const string& signature, span<const byte> data,
                                            const esig::sign_options& o);
    async::task<expected<string, error>> async_extend(string signed_document,
                                                      esig::sign_options o) noexcept;
    expected<verified, error> verify(const string& document, const esig::verify_options& o = {});
    expected<verified, error> verify_detached(const string& signature, span<const byte> data,
                                              const esig::verify_options& o = {});
}
```

`sgcl::crypto::xades` is XAdES (ETSI EN 319 132-1), the advanced electronic signature on XML Signature, at the
baseline levels B-B, B-T, B-LT and B-LTA ([esig](esig.md) has the options and the report), enveloped, detached and
enveloping: what ePUAP produces and accepts, what KSeF's XAdES authentication takes over an AuthTokenRequest, what
e-invoices and EU registries carry. Tested against the JDK's `javax.xml.crypto.dsig` (every form, key kind and
level) and OpenSSL's `ts`. **The implementation has not been through an independent audit.**

## Rules

- **Exclusive XML Canonicalization** throughout; the signature method the key's (RSA-SHA256, ECDSA-SHA256/384/512
  as r ‖ s, Ed25519 of RFC 9231), the digests `o.hash`'s (SHA-256, SHA-384, SHA-512). verify also takes C14N 1.0
  and 1.1, RSA-SHA384/512 and RSA-PSS (RFC 6931's `sha256-rsa-MGF1` ...).
- **One signature per document in verify**: the document element when it is a ds:Signature, else its ds:Signature
  child. At most 16 References, one of them outside the document (verify_detached), at most 64 archive time-stamps.
- **Against wrapping**: the nodes the References cover are handed back; an Id two elements carry, a SignedProperties
  Reference to another element than the Signature's own SignedProperties, an enveloped transform outside the element
  it covers are refused.

## How it works

The model of the levels, the time-stamps and the revocation data is [esig](esig.md#how-it-works)'s. Every part is
canonicalized from its own node, never the document from its root: each Reference (at most 16) is dereferenced and
digested once, the SignatureValue once for each canonicalization the signature time-stamps ask (at most 4), and the
archive time-stamps' input hashed once more for each change of canonicalization or hash along them
([verify](xades-verify.md#how-it-works)). [extend](xades-extend.md#how-it-works) writes the unsigned properties into
the text and keeps the rest as it was. A sign form holds a PKCS #12 file's key against the file's
[close](pkcs12/close.md) from its start to the signature, the reading of the document and the writing of the Signature
included: a `close()` on another thread in that time zeroes the key when the signature ends.

## Member types

| Type | Definition |
|---|---|
| [verified](xades-verified.md) | what a verification gives: the report, the document, the nodes covered |

## Non-member functions

| Function | Description |
|---|---|
| [async_extend](xades-async_extend.md) | extend as a task |
| [extend](xades-extend.md) | a signed document raised to a level |
| [extend_detached](xades-extend_detached.md) | a detached signature raised to a level, its data given |
| [sign_detached, async_sign_detached](xades-sign_detached.md) | a XAdES signature over data kept elsewhere; as a task |
| [sign_enveloped, async_sign_enveloped](xades-sign_enveloped.md) | a document with an enveloped XAdES signature; as a task |
| [sign_enveloping, async_sign_enveloping](xades-sign_enveloping.md) | a XAdES signature that holds the data; as a task |
| [verify](xades-verify.md) | the signature verified, its level, the nodes it covers |
| [verify_detached](xades-verify_detached.md) | verify over the data given |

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
    auto doc = crypto::xades::sign_enveloped("<AuthTokenRequest><Challenge>20250514-CR-226FB7B000</Challenge></AuthTokenRequest>", signer, key,
                                             {.level = crypto::esig::level::b_t, .timestamps = stamper, .certificates = {ca}});
    auto v = crypto::xades::verify(*doc, {.chain = {.roots = roots}});
    println("{} {}", v->signatures[0].level == crypto::esig::level::b_t, v->references[0].local_name());
}
```

Output:

```text
true AuthTokenRequest
```

## See also

- [esig](esig.md): the levels, the options, the report
- [xmldsig](xmldsig.md): XML Signature
- [tsp](tsp.md): the time-stamps
