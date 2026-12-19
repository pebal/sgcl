[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::verify

```cpp
[[nodiscard]] expected<verified, error> verify(const string& document,
                                               const esig::verify_options& o = {});
```

The XAdES signature of the document verified (the document element when it is a ds:Signature, else its
ds:Signature child) and the level it reaches: one QualifyingProperties whose Target is the Signature's Id, exactly
one Reference of Type SignedProperties covering its SignedProperties (by path: an element elsewhere carrying the
same Id is refused), the signer the certificate SigningCertificateV2 names among KeyInfo's and `o.chain`'s
intermediates, SignedInfo's value under its key, every Reference's digest (an ID two elements carry is refused, an
enveloped transform outside the element it covers too), the chain at the proven time; each SignatureTimeStamp over
the canonical SignatureValue; the CertificateValues, RevocationValues, TimeStampValidationData and
AnyValidationData for B-LT; each ArchiveTimeStamp over its input, its TSA at the next one's time. Read the nodes of
`references`, never the document by a path of the program's own.

## How it works

The document is read once and its Signature located. Every part is canonicalized from its own node, never the
document from its root. The SignatureValue over SignedInfo is verified; each Reference (at most 16, more:
`errc::unsupported`) is dereferenced, transformed and digested once, linear in the document for each. The certificates (KeyInfo's, the
validation data's, the tokens' own) are gathered once into one pool for the time-stamps' chains, and one revocation
check is made ([esig](esig.md#how-it-works)). The SignatureValue is canonicalized once for each canonicalization the
signature time-stamps ask, at most 4 different (more: `errc::unsupported`), since white space in its base64 lets an
input choose its size. The archive time-stamps' input (the References' octets, SignedInfo, SignatureValue, KeyInfo,
the unsigned properties before the token, the other ds:Objects) is made part by part: the References' octets once
more and hashed once for each hash the archive time-stamps use, the other parts once for each change of
canonicalization or hash along the tokens; a token of the same canonicalization and hash as the one before carries
on from its hash by the properties between them. A signature time-stamp repeated is verified once.

## Parameters

| Parameter | Description |
|---|---|
| `document` | the signed XML document: a `string`, which the XML reader of its canonical form keeps for the call, so other text is made one at the call |
| `o` | the anchors, the time, the level required ([verify_options](esig-verify_options.md)) |

## Return value

What was established ([verified](xades-verified.md)), or `errc::verification` for what does not verify (a plain XML signature, without SignedProperties, among it), `errc::malformed` for text that does not read, `errc::unsupported` for an algorithm or a transform the module does not take.

## Complexity

Linear in the document's size per Reference (at most 16), and once more for each change of canonicalization or hash along the archive time-stamps (at most 64, checked in order up to the first that fails); each part canonicalized from its own node, the SignatureValue once per canonicalization of the signature time-stamps (at most 4). A signature verification per signature and per time-stamp (a signature time-stamp repeated is verified once), a chain built per time-stamp from one pool of the certificates, and each OCSP response's and CRL's signature checked once for each issuer, its status once for each certificate of the signer's and the time-stamp authorities' chains.

## Exceptions

None: what does not verify is an error value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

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
    auto doc = crypto::xades::sign_enveloped("<AuthTokenRequest><Challenge>20250514-CR-226FB7B000</Challenge></AuthTokenRequest>", signer, key, {.roles = {"Prezes Zarządu"}});
    auto v = crypto::xades::verify(*doc, {.chain = {.roots = roots}});
    println("{} {}", v->references[0].child("Challenge").text(), v->signatures[0].roles[0]);
}
```

Output:

```text
20250514-CR-226FB7B000 Prezes Zarządu
```

## See also

- [verify_detached](xades-verify_detached.md), [verified](xades-verified.md)
- [sgcl::crypto::xades](xades.md)
