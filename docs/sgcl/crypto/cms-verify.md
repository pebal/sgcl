[sgcl](../README.md) › [crypto](README.md) › [cms](cms.md)

# sgcl::crypto::cms::verify

```cpp
[[nodiscard]]
expected<verified, error> verify(span<const byte> signed_data) noexcept;                            // (1)
[[nodiscard]]
expected<verified, error> verify(span<const byte> signed_data,                                      // (2)
                                 const verify_options& o) noexcept;
[[nodiscard]]
expected<verified, error> verify(const req::declares<family::bytes> auto& signed_data) noexcept;    // (3)
[[nodiscard]]
expected<verified, error> verify(const req::declares<family::bytes> auto& signed_data,              // (4)
                                 const verify_options& o) noexcept;
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]]
expected<verified, error> verify(const expected<B, E>& signed_data);                                // (5)
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]]
expected<verified, error> verify(const expected<B, E>& signed_data,                                 // (6)
                                 const verify_options& o);
```

The content of a SignedData (DER, or the BER OpenSSL streams) whose every signer's signature verifies: each
signer's certificate found among those the SignedData carries or `o.certificates`, the content type and the message
digest of its signed attributes checked against the content (each of them, and the signing time, given once: RFC
5652 §11), its signature checked under the certificate's key
(RSA PKCS #1 v1.5 and PSS, ECDSA on the three curves, Ed25519; signatures without signed attributes too), and its
chain verified under `o.chain` — the roots, more intermediates, the time (now by default, never the signer's own
claim) and the key usages, emailProtection when none are asked, as OpenSSL's `cms -verify`. A signer's certificate
with a keyUsage must allow digitalSignature or nonRepudiation (RFC 8550 §4.4.2): a certificate for key agreement or
key transport alone does not sign.

- (1–2) The SignedData as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the
  call, into a managed buffer of its length, since what the parse reads are views of the bytes.
- (3–4) The SignedData as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes with their
  owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
- (5–6) An [expected](../core/expected/README.md) of such an object, passed whole (`verify(io::read_file(p))`),
  taken as its value: read as the object of (3–4) is, with no `*` at the call; without a value,
  `bad_expected_access<E>` with the error's message.

## Parameters

| Parameter | Description |
|---|---|
| `signed_data` | the ContentInfo of a SignedData carrying its content |
| `o` | (2, 4, 6) the chain's options and more certificates ([verify_options](cms-verify_options.md)); the system's roots by default |

## Return value

The [verified](cms-verified.md) content, the first signer's chain and its signing time, or an error:
`errc::verification` for a signature, a digest or a chain that does not verify (a SHA-1 signature among them), a
signer whose certificate is nowhere, or whose key usage is not for signatures (`reason::incompatible_usage`);
`errc::unsupported` for an algorithm the module does not have, and for more SignerInfos than `o.max_signers`; `errc::malformed` for bytes that do not read (a signed
attribute given twice among them), and for a detached SignedData ([verify_detached](cms-verify_detached.md) reads
those).

## Complexity

Linear in the length of the content, one signature and one chain verified a signer, at most `o.max_signers` of
them; a signed attribute given twice is refused where it comes, the content hashed once a signer.

## Exceptions

- (1–4) None.
- (5–6) `bad_expected_access<E>` with the error's message when `signed_data` holds no value.

## Example

```cpp
#include <sgcl/crypto.h>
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
    auto signed_ = crypto::cms::sign(string("hello").as_span(), alice, key).value();
    println("{}", bool(crypto::cms::verify(signed_, trust)));
    signed_[60] ^= byte(1);   // a byte of the signed part changed
    println("{}", bool(crypto::cms::verify(signed_, trust)));
}
```

Output:

```text
true
false
```

## See also

- [sign](cms-sign.md), [verify_detached](cms-verify_detached.md)
- [sgcl::crypto::cms](cms.md)
