[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::xmldsig

```cpp
#include <sgcl/crypto/xmldsig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::xmldsig {
    struct sign_options;
    struct verify_options;
    struct verified;

    expected<string, error> sign_enveloped(const string& document, const rsa::private_key& key,
                                           const sign_options& o = {});
    expected<string, error> sign_enveloped(const string& document, const p256::private_key& key,
                                           const sign_options& o = {});
    string sign_detached(span<const byte> data, string_view uri, const rsa::private_key& key,
                         const sign_options& o = {});
    string sign_detached(span<const byte> data, string_view uri, const p256::private_key& key,
                         const sign_options& o = {});
    expected<verified, error> verify(const string& document, const rsa::public_key& key,
                                     const verify_options& o = {});
    expected<verified, error> verify(const string& document, const p256::public_key& key,
                                     const verify_options& o = {});
    expected<verified, error> verify(const string& document, const x509::certificate& signer,
                                     const verify_options& o = {});
    expected<void, error> verify_detached(string_view signature, span<const byte> data,
                                          const rsa::public_key& key);
    expected<void, error> verify_detached(string_view signature, span<const byte> data,
                                          const p256::public_key& key);
    expected<void, error> verify_detached(string_view signature, span<const byte> data,
                                          const x509::certificate& signer);
}
```

`sgcl::crypto::xmldsig` is XML Signature (XML Signature Syntax and Processing 1.1, W3C), the part of it SAML 2.0,
WS-Security and electronic invoices use: an enveloped signature, a `ds:Signature` element inside the document it
signs, and a detached one, beside data kept elsewhere; RSA-SHA256 and ECDSA-SHA256 on P-256, SHA-256 digests, the
Exclusive XML Canonicalization of [encoding::xml](../encoding/xml/README.md) for what is signed. Java and .NET have it in
their standard libraries; Go has it outside.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Read the nodes [verify](xmldsig-verify.md) gives, nothing else.** A verification does not say "the document is
  signed": it gives, per Reference, the element the signature covers. The attacks on XML signatures (signature
  wrapping) keep a valid signature over one element and put another where the program looks for its data; a program
  that reads `verified::references` reads what was signed.
- **Refused besides**: an ID two elements carry (the signed element moved and a forged one put in its place under its
  ID), an enveloped signature outside the element it references, a reference outside the document, transforms other
  than the enveloped one and one canonicalization (no XPath, XSLT or Base64 transforms), SHA-1.
- **The key is the program's.** KeyInfo's certificate is written by [sign_enveloped](xmldsig-sign_enveloped.md) for a
  verifier to choose a key by, and never trusted by `verify`: the program gives the key, or a certificate it has
  verified or pinned itself.
- **Text in, text out.** A signature is inserted into the document's own bytes, so nothing else of it is written
  again; `verify` reads the document with its white space, as its canonical form needs.
- **`URI=""` signs the whole document**: the document element and the processing instructions before and after it (a
  stylesheet instruction changed breaks the signature), as XML Signature §4.4.3.3 has it.
- **Comments** do not take part (the canonical form without comments): a text split by a comment reads in the
  returned node as it was signed.
- **Tested against the specification's structure and the known attacks**, and against one signature of the whole
  document made outside the library, verified and made again byte for byte: its canonical form by Python's C14N 2.0,
  which gives Exclusive C14N's bytes for that document (no prefixes), its value by OpenSSL. No other XML Signature
  implementation was run against it; interoperability with xmlsec and others is still to be checked.

## Member types

| Type | Definition |
|---|---|
| [xmldsig::sign_options](xmldsig-sign_options.md) | the ID, the place of the Signature and the certificate of a signature made |
| [xmldsig::verified](xmldsig-verified.md) | the document, the Signature and the nodes a verification covers |
| [xmldsig::verify_options](xmldsig-verify_options.md) | which Signature, the ID attributes, the most References |

## Non-member functions

| Function | Description |
|---|---|
| [xmldsig::sign_detached](xmldsig-sign_detached.md) | a detached Signature element over data kept elsewhere |
| [xmldsig::sign_enveloped](xmldsig-sign_enveloped.md) | the document with an enveloped signature over it |
| [xmldsig::verify](xmldsig-verify.md) | a document's signature verified, and the nodes it covers |
| [xmldsig::verify_detached](xmldsig-verify_detached.md) | a detached signature over data verified |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    string document = "<Invoice ID=\"inv-1\"><Issuer>ACME</Issuer><Total>42.00</Total></Invoice>";
    auto signed_document = crypto::xmldsig::sign_enveloped(document, key).value();
    auto checked = crypto::xmldsig::verify(signed_document, key.public_key());
    println("{}", checked->references.front().child("Total").text());

    // the total changed after the signing
    auto forged = signed_document.replace("42.00", "4200.00");
    println("{}", crypto::xmldsig::verify(forged, key.public_key()).error().message());
}
```

Output:

```text
42.00
xmldsig: a Reference's digest does not match
```

## See also

- [encoding::xml](../encoding/xml/README.md): the tree and its canonical forms
- [cms](cms.md): signatures of binary data
- [The module](README.md)
