[sgcl](../README.md) › [crypto](README.md) › [cades](cades.md)

# sgcl::crypto::cades::sign, async_sign

```cpp
expected<vector<byte>, error> sign(span<const byte> content,                             // (1)
                                   const x509::certificate& signer,
                                   const x509::signing_key& key,
                                   const esig::sign_options& o = {});
async::task<expected<vector<byte>, error>> async_sign(vector<byte> content,              // (2)
                                                      x509::certificate signer,
                                                      x509::signing_key key,
                                                      esig::sign_options o) noexcept;
```

A CAdES signature of the content at `o.level`, the content attached: a ContentInfo of SignedData (DER) whose
SignerInfo signs the attributes content-type, message-digest, signing-time, signing-certificate-v2 (ESSCertIDv2
without issuerSerial, EN 319 122-1 table 1) and those the options ask for (mime-type, commitment-type-indication,
signer-location, signer-attributes-v2 with the claimed roles, signature-policy-identifier). From B-T the
signature-time-stamp over the signature value; from B-LT the certificates and the revocation data in the SignedData
(CRLs, and OCSP responses in RFC 5940's form); at B-LTA an archive-time-stamp-v3 with its ats-hash-index-v3.

1. Waits on the calling thread for the time-stamps and the revocation data the level asks for.
2. The same as a task: the time-stamps and the revocation data awaited, the arguments owned. A key of the
   module's kinds is a view that must outlive the task; a token's key is held by the task, its handle copied.
   The errors as (1)'s; (1)'s exceptions end the task with them.

## How it works

The digest of the content (o.hash; SHA-512 for an Ed25519 key, RFC 8419), the signed attributes as a DER SET
signed once by the key (a token's key signs on the token), then each level's unsigned attributes added to the
SignerInfo: the stamper is awaited for the signature time-stamp, the revocation source for each chain (the signer's,
the TSA's), the stamper again for the archive time-stamp over its input (EN 319 122-1 §5.5.3).

## Parameters

| Parameter | Description |
|---|---|
| `content` | the data signed; (2) owned by the task |
| `signer` | the signer's certificate: its key is `key`'s |
| `key` | its private key, of any kind [x509::signing_key](x509-signing_key/README.md) takes but Ed448 (a key in a file, a PKCS #12 file's, a token's): one of the module's kinds must outlive the call (1) or the task (2), a token's is held by the task |
| `o` | the [level](esig-level.md), the stamper, the validation data, the properties ([sign_options](esig-sign_options.md)) |

## Return value

- (1) The DER of the signature, or the error: a key that does not sign (a token's failure, a removed device or a closed
  session, with the token's code and message; [errc::closed](errc.md) for the key of a closed PKCS #12 file,
  [pkcs12::close](pkcs12/close.md)), the stamper's or the revocation source's. A closed file's key is answered
  before the certificate, the key and the level are checked: with a certificate of another key it is `errc::closed`, not
  `std::invalid_argument`.
- (2) A task of what (1) returns.

## Complexity

Linear in the content's size, one signature, and a time-stamp per level from B-T. (2) the same.

## Exceptions

- (1) `std::invalid_argument` for a certificate whose key is not `key`, an Ed448 `key` (RFC 8419 §3 wants SHAKE256 digests for it, which the module does not write), a level of `b_t` or above without `o.timestamps`.
- (2) None of its own: a task.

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
                                 {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->signatures[0].level == crypto::esig::level::b_t, v->content.size());
}
```

Output:

```text
true 15
```

## See also

- [sign_detached](cades-sign_detached.md)
- [verify](cades-verify.md)
- [sgcl::crypto::cades](cades.md)
