[sgcl](../README.md) › [crypto](README.md) › [smime](smime.md)

# sgcl::crypto::smime::sign

```cpp
expected<vector<byte>, error> sign(span<const byte> entity, const x509::certificate& signer,     // (1)
                                   const x509::signing_key& key);
expected<vector<byte>, error> sign(span<const byte> entity, const x509::certificate& signer,     // (2)
                                   const x509::signing_key& key, const cms::sign_options& o);
```

A MIME entity signed: the bytes of a `multipart/signed` (RFC 1847, RFC 8551 §3.5.3) whose first part is the entity,
its line ends made CRLF, and whose second is its detached SignedData ([cms::sign](cms-sign.md)) as
`application/pkcs7-signature`, with `MIME-Version` and the `micalg` of the key's hash: what goes below a message's
own header fields (From, To, Subject), or is a part of a message. Mail readers verify it, and those without S/MIME
still show the first part.

## How it works

An entity whose lines already end in CRLF is read where it lies; one with a bare LF is made canonical in one
copy first. Its digest is taken where it lies, and the message is written once into a vector of its exact size: the
entity copied once into its first part, the SignedData's base64 written straight into its lines. Besides the
message, the call allocates only the SignedData, which does not grow with the entity.

## Parameters

| Parameter | Description |
|---|---|
| `entity` | the entity: its header fields, an empty line, its body |
| `signer` | the key's certificate |
| `key` | the private key |
| `o` | the certificates and the signing time ([cms::sign_options](cms-sign_options.md)); `detached` is set |

## Return value

The bytes of the `multipart/signed` entity, or a [crypto::error](error/README.md) when the key does not sign: a failure
of a token's key (a removed device, a closed session) with the token's code and message, as
[pkcs11::private_key::sign](pkcs11-private_key/sign.md) gives them; [errc::closed](errc.md) for the key of a closed
PKCS #12 file ([pkcs12::close](pkcs12/close.md)), answered before the certificate and the key are checked: with a
certificate of another key it is `errc::closed`, not `std::invalid_argument`.

## Complexity

Linear in the length of the entity, and one signature.

## Exceptions

- `std::invalid_argument` for a certificate of another key, an Ed448 key (RFC 8419 §3 wants SHAKE256 digests for it,
  which the module does not write).
- `std::runtime_error` from an RSA signature that does not verify under its own key (a fault of the computation, as
  [rsa::private_key::sign_digest](rsa-private_key/sign_digest.md) checks).

A key that does not sign throws nothing: its failure is the error of the result.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA and a leaf of S/MIME it issued (a program reads its own from files or a .p12)
    auto ca_key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template ct;
    ct.common_name = "Example CA";
    ct.is_ca = true;
    auto ca = crypto::x509::create_certificate(ct, ca_key).value();
    auto key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template lt;
    lt.common_name = "alice";
    lt.email_addresses = {"alice@example.test"};
    lt.ext_key_usages = {crypto::x509::ext_key_usage::email_protection};
    auto alice = crypto::x509::create_certificate(lt, key.public_key().to_pkix_der(), ca,
                                                  ca_key).value();
    crypto::cms::verify_options trust;
    trust.chain.roots = crypto::x509::certificate_pool();
    trust.chain.roots->add(ca);
    // a MIME entity: header fields, an empty line, the body
    const string entity = "Content-Type: text/plain; charset=utf-8\r\n\r\nThe plan is ready.\r\n";
    auto signed_ = crypto::smime::sign(entity.as_span(), alice, key).value();
    auto v = crypto::smime::verify(signed_, trust);
    println("{}", string(v->content) == entity);
}
```

Output:

```text
true
```

## See also

- [verify](smime-verify.md)
- [sgcl::crypto::smime](smime.md)
