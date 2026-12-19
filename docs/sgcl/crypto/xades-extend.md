[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::extend

```cpp
expected<string, error> extend(const string& signed_document, const esig::sign_options& o);
```

The signed document (or a Signature of [sign_detached](xades-sign_detached.md) or
[sign_enveloping](xades-sign_enveloping.md)) raised to `o.level`: the unsigned properties missing added to the
QualifyingProperties — the SignatureTimeStamp, the signer's chain's CertificateValues and RevocationValues (the
TSAs' data, and what a later raise adds, in AnyValidationData), an ArchiveTimeStamp (at `b_lta` again: a renewal).
The rest of the text is kept as it was. A detached signature raised to `b_lta` needs its data:
[extend_detached](xades-extend_detached.md).

## How it works

Nothing of the signature is verified: the unsigned properties the level asks and the signature lacks are written into
the text. B-T awaits the stamper for a SignatureTimeStamp over the canonical SignatureValue, unless one is there; a
time-stamp is of `o.hash`, refused before the stamper is asked when it is not SHA-256, SHA-384 or SHA-512.
B-LT gathers the validation data of the signer's chain and of its time-stamps' TSAs (`o.validation`, then what
`o.revocation` fetches for each of them when it is set) and adds the certificates, CRLs and OCSP responses
the signature does not hold yet, each looked up by its bytes. B-LTA awaits the stamper for an ArchiveTimeStamp over
the References' octets, SignedInfo, SignatureValue, KeyInfo, the unsigned properties and the other ds:Objects, each
canonicalized once from its own node.

## Parameters

| Parameter | Description |
|---|---|
| `signed_document` | the document with its XAdES signature |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

The raised document, or the error: `errc::malformed` for a document that does not read or holds no Signature or SignatureValue, and for a detached signature raised to `b_lta` (its data is given to [extend_detached](xades-extend_detached.md)); `errc::unsupported` for a time-stamp of `o.hash` other than SHA-256, SHA-384 or SHA-512 (SHA-1 taken as SHA-256); `errc::verification` for an XML signature without SignedProperties; the stamper's or the revocation source's error.

## Complexity

Linear in the document's size (each part canonicalized once, from its own node; the certificates and revocation data added deduplicated in one pass), a time-stamp for each level added, and the revocation source called for each chain.

## Exceptions

`std::invalid_argument` for a level of `b_t` or above without `o.timestamps`, a precondition of the options; nothing the signature holds throws.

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
    auto doc = crypto::xades::sign_enveloped("<AuthTokenRequest><Challenge>20250514-CR-226FB7B000</Challenge></AuthTokenRequest>", signer, key);
    auto t = crypto::xades::extend(*doc, {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::xades::verify(*t, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].level == crypto::esig::level::b_t);
}
```

Output:

```text
true
```

## See also

- [extend_detached](xades-extend_detached.md), [async_extend](xades-async_extend.md)
- [sgcl::crypto::xades](xades.md)
