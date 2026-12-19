[sgcl](../README.md) › [crypto](README.md) › [xmldsig](xmldsig.md)

# sgcl::crypto::xmldsig::sign_enveloped

```cpp
expected<string, error> sign_enveloped(const string& document, const rsa::private_key& key,     // (1)
                                       const sign_options& o = {});
expected<string, error> sign_enveloped(const string& document, const p256::private_key& key,    // (2)
                                       const sign_options& o = {});
```

The document with an enveloped signature: a `ds:Signature` inserted into its bytes as the document element's last
child, or after the child `o.insert_after` names, its one Reference over the whole document (`URI=""`: the document
element and the processing instructions before and after it) or over the document element alone (`URI="#id"` with
`o.id`), with the enveloped-signature transform and Exclusive C14N, a SHA-256 digest, and the signature of the
canonical SignedInfo:

1. RSA-SHA256 (PKCS #1 v1.5);
2. ECDSA-SHA256 on P-256, r ‖ s as RFC 4051 writes it.

Nothing else of the document is written again: its bytes stay as they were around the Signature.

## Parameters

| Parameter | Description |
|---|---|
| `document` | the document, XML text: a `string`, which the XML reader of its canonical form keeps for the call, so other text is made one at the call |
| `key` | the signer's private key |
| `o` | the ID, the place, the certificate for KeyInfo |

## Return value

The signed document, or an [error](error/README.md) of [errc::malformed](errc.md): not XML, a document element that
holds a `ds:Signature` already (a second enveloped signature would break the first, and [verify](xmldsig-verify.md)
reads the first), no element of `o.id`, no child of `o.insert_after`, or a document element without an end tag.

## Complexity

Linear in the document's length: a canonical form and a parse.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::p256::private_key::generate();
    string document = "<Invoice ID=\"inv-1\"><Issuer>ACME</Issuer><Total>42.00</Total></Invoice>";
    auto s = crypto::xmldsig::sign_enveloped(document, key);
    println("{}", s->find("<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">") != string::npos);
    println("{}", crypto::xmldsig::verify(*s, key.public_key()).has_value());
}
```

Output:

```text
true
true
```

## See also

- [verify](xmldsig-verify.md): the other way
- [sign_options](xmldsig-sign_options.md): what else it writes
- [sgcl::crypto::xmldsig](xmldsig.md)
