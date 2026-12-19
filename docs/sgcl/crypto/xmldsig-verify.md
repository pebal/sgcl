[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::verify

```cpp
[[nodiscard]] expected<verified, error> verify(const string& document, const rsa::public_key& key,     // (1)
                                               const verify_options& o = {});
[[nodiscard]] expected<verified, error> verify(const string& document, const p256::public_key& key,    // (2)
                                               const verify_options& o = {});
[[nodiscard]] expected<verified, error> verify(const string& document,                                 // (3)
                                               const x509::certificate& signer,
                                               const verify_options& o = {});
```

Verifies the `ds:Signature` child of the document element (or of the element whose ID `o.signature_of` names): the
signature of its canonical SignedInfo under (1) an RSA key, (2) a P-256 key, (3) the key of a certificate the
program trusts (verified by [x509](x509.md) or pinned; KeyInfo's is never used); then each Reference: its URI's
nodes (`""` the whole document: the document element and the processing instructions before and after it, not its
comments; `"#id"` the one element of the ID), its transforms (the enveloped signature, one canonicalization), its
SHA-256 digest. The InclusiveNamespaces PrefixList of Exclusive C14N (the element in its namespace; one of another
is not read) is taken where the signer put it, under SignedInfo's CanonicalizationMethod as under a Reference's
Transform, 64 prefixes at most: a signer's list names a handful, and it is read before the signature is checked.
`[[nodiscard]]`.

## Parameters

| Parameter | Description |
|---|---|
| `document` | the document, XML text: a `string`, which the XML reader of its canonical form keeps for the call, so other text is made one at the call |
| `key` | the signer's public key |
| `signer` | the signer's certificate |
| `o` | which Signature, the ID attributes, the most References |

## Return value

The [verified](xmldsig-verified.md) nodes, or an [error](error/README.md): [errc::verification](errc.md) for a
signature or a digest that does not match, an ID no element or two elements carry, an enveloped signature outside its
reference; [errc::unsupported](errc.md) for an algorithm, a transform or a reference outside the document, a
PrefixList of more than 64 prefixes;
[errc::malformed](errc.md) for what is not XML or not a Signature of its shape.

## Complexity

Linear in the document's length: a parse and a canonical form per Reference.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    // signature wrapping: the signed element moved aside, a forged one in its place, its ID
    string assertion = "<Assertion ID=\"a1\"><Subject>alice</Subject></Assertion>";
    string signed_assertion = crypto::xmldsig::sign_enveloped(assertion, key, {.id = "a1"}).value();
    string evil = "<Response><Assertion ID=\"a1\"><Subject>mallory</Subject></Assertion>"
                  "<Wrapper>" + signed_assertion + "</Wrapper></Response>";
    auto r = crypto::xmldsig::verify(evil, key.public_key(), {.signature_of = "a1"});
    println("{}", r.error().message());
}
```

Output:

```text
xmldsig: two elements carry the ID the signature is asked of
```

## See also

- [verified](xmldsig-verified.md): what it gives
- [sign_enveloped](xmldsig-sign_enveloped.md): the other way
- [sgcl::crypto::xmldsig](xmldsig.md)
