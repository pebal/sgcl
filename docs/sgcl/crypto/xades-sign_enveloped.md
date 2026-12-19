[sgcl](../README.md) › [crypto](README.md) › [xades](xades.md)

# sgcl::crypto::xades::sign_enveloped, async_sign_enveloped

```cpp
expected<string, error> sign_enveloped(const string& document,                               // (1)
                                       const x509::certificate& signer,
                                       const x509::signing_key& key,
                                       const esig::sign_options& o = {});
async::task<expected<string, error>> async_sign_enveloped(string document,                   // (2)
                                                          x509::certificate signer,
                                                          x509::signing_key key,
                                                          esig::sign_options o) noexcept;
```

The document with an enveloped XAdES signature at `o.level`: a ds:Signature, the document element's last child
(after the child `o.insert_after` names), over the whole document (`URI=""`: the document element and the
instructions around it) or over the document element (`o.id`: `URI="#id"`), with the enveloped transform and
Exclusive C14N; a second Reference, of Type `http://uri.etsi.org/01903#SignedProperties`, to the SignedProperties
of its QualifyingProperties: SigningTime, SigningCertificateV2, the SignaturePolicyIdentifier,
SignatureProductionPlaceV2 and SignerRoleV2 the options ask for, a DataObjectFormat of the data (its MimeType
`o.content_type`, `text/xml` when empty), CommitmentTypeIndication. KeyInfo carries the signer's certificate and
`o.certificates`. From B-T the SignatureTimeStamp; from B-LT CertificateValues, RevocationValues and
AnyValidationData; at B-LTA an xades141:ArchiveTimeStamp. The bytes of the document around the Signature are kept
as they were. What KSeF's XAdES authentication takes over its AuthTokenRequest, and ePUAP over its documents.

1. Waits on the calling thread for the time-stamps and the revocation data the level asks for.
2. The same as a task: the time-stamps and the revocation data awaited, the arguments owned. A key of the
   module's kinds is a view that must outlive the task; a token's key is held by the task, its handle copied.
   The errors as (1)'s; (1)'s exceptions end the task with them.

## How it works

The Signature is written into the document's text with markers where the digests and the value go, the text
read once, the data's octets (the document canonicalized without the Signature) and the canonical SignedProperties
digested into their places, the text read again and the canonical SignedInfo signed (ECDSA as r ‖ s, RFC 4051;
RSA PKCS #1 v1.5 of SHA-256; Ed25519 of RFC 9231). A level raised adds unsigned properties into the text the same
way: the SignatureTimeStamp stamps the canonical ds:SignatureValue, the ArchiveTimeStamp the references' octets,
SignedInfo, SignatureValue, KeyInfo, the unsigned properties before it and the other ds:Objects (EN 319 132-1
§5.5.2.3), each canonicalized. A PKCS #12 file's key is held against the file's [close](pkcs12/close.md) from the
start of the call (of the task in (2)) to the signature, the document's reading and writing included: a `close()` on
another thread in that time zeroes the key when the signature ends.

## Parameters

| Parameter | Description |
|---|---|
| `document` | the XML document; (2) owned by the task |
| `signer` | the signer's certificate: its key is `key`'s |
| `key` | its private key, of any kind [x509::signing_key](x509-signing_key/README.md) takes but Ed448 (a key in a file, a PKCS #12 file's, a token's): one of the module's kinds must outlive the call (1) or the task (2), a token's is held by the task |
| `o` | the [level](esig-level.md), the stamper, the validation data, the properties ([sign_options](esig-sign_options.md)) |

## Return value

- (1) The signed document, or `errc::malformed` (text that is not XML, a document element that is a Signature or holds
  one already, an `o.id` it does not carry, an `o.insert_after` child it does not have), a key that does not sign (a
  token's failure, a removed device or a closed session, with the token's code and message; [errc::closed](errc.md) for
  the key of a closed PKCS #12 file, [pkcs12::close](pkcs12/close.md)), or the stamper's or the revocation source's
  error. A closed file's key is answered before the certificate, the key, the level and the document are checked: with
  a certificate of another key, or a text that is not XML, it is `errc::closed`.
- (2) A task of what (1) returns.

## Complexity

Linear in the document's size, one signature, and a time-stamp per level from B-T. (2) the same.

## Exceptions

- (1) `std::invalid_argument` for a certificate whose key is not `key`, an Ed448 `key` (not written in this format), a level of `b_t` or above without `o.timestamps`.
- (2) None of its own: a task.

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
    auto doc = crypto::xades::sign_enveloped("<AuthTokenRequest><Challenge>20250514-CR-226FB7B000</Challenge></AuthTokenRequest>", signer, key);
    auto v = crypto::xades::verify(*doc, {.chain = {.roots = roots}});
    println("{} {}", v->references[0].local_name(), v->signatures[0].signer[0].subject().common_name());
}
```

Output:

```text
AuthTokenRequest Jan Kowalski
```

## See also

- [sign_detached](xades-sign_detached.md), [sign_enveloping](xades-sign_enveloping.md)
- [verify](xades-verify.md)
- [xmldsig](xmldsig.md): XML Signature without the XAdES properties
- [sgcl::crypto::xades](xades.md)
