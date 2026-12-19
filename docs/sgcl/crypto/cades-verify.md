[sgcl](../README.md) › [crypto](README.md) › [cades](cades.md)

# sgcl::crypto::cades::verify

```cpp
[[nodiscard]] expected<verified, error> verify(span<const byte> signature,                            // (1)
                                               const esig::verify_options& o = {});
[[nodiscard]] expected<verified, error> verify(const req::declares<family::bytes> auto& signature,    // (2)
                                               const esig::verify_options& o = {});
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]] expected<verified, error> verify(const expected<B, E>& signature,                       // (3)
                                               const esig::verify_options& o = {});
```

Every SignerInfo of the signature verified, and the level each reaches: its signature over the signed
attributes, the message digest of the content, signing-certificate-v2 (or v1) naming the certificate that verified,
the chain to `o.chain`'s anchors at the proven time; each signature time-stamp over the signature value; for B-LT
the CRLs and OCSP responses of the SignedData; for B-LTA each archive time-stamp over its input and its hash index,
its TSA at the next one's time. A signature below `o.require`: `errc::verification`, the reason the next level is
not reached named.

1. The signature as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the call,
   into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The signature as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes with their owner
   (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../core/expected/README.md) of such an object, passed whole (`verify(io::read_file(p))`), taken as
   its value: read as the object of (2) is, with no `*` at the call; without a value, `bad_expected_access<E>` with
   the error's message.

## How it works

The SignedData is read once and at most 64 SignerInfos are taken (more: `errc::unsupported`). What stays the same
along the verification is made once: the content's digest for each hash, used by every SignerInfo's message-digest
check and every archive time-stamp's input; the hashes of the SignedData's certificates and CRLs, sorted, for each
hash; one index of the certificates by which the signers are found; one pool of certificates for the signers'
chains and one for the time-stamps'; one revocation check for all SignerInfos ([esig](esig.md#how-it-works)). Of
each SignerInfo, the signature over its signed attributes is verified and its signer's chain built, and its unsigned attributes' hashes, sorted, and the front of its archive input (the content
type, the content's digest, its fields up to the signature) are made once for each hash. An archive time-stamp then
costs the reading of its token and of its ats-hash-index-v3: each entry is looked up by binary search among the
sorted hashes, and the index is hashed after the front; an index of a hash other than SHA-256, SHA-384 or SHA-512
ends B-LTA. An archive time-stamp of the same bytes over the same input judged at the same time is verified once in
the whole verification, in its SignerInfo or another, and so is a signature time-stamp of the same bytes over the
same signature value judged at the same time: copies of a token cost no signature checks, while a copied SignerInfo
costs its own signature and its chain again, at most 64 times.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a CAdES signature, DER or BER, its content attached |
| `o` | the anchors, the time, the level required ([verify_options](esig-verify_options.md)) |

## Return value

What was established ([verified](cades-verified.md)), or `errc::verification` for what does not verify, `errc::malformed` for bytes that do not read.

## Complexity

Linear in the signature's size: the content digested once for each hash, the certificates' and CRLs' hashes made and sorted once for each hash, a SignerInfo's own parts (at most 64 SignerInfos) once for each hash; an archive time-stamp (at most 64 a SignerInfo, checked in order up to the first that fails) costs its index and the reading of its token. A signature verification and a chain per SignerInfo (its signer found through one index of the certificates), per distinct signature time-stamp and per distinct archive time-stamp of the verification (the same bytes over the same input at the same time), the chains built from one pool of the certificates, and each OCSP response's and CRL's signature checked once for each issuer, its status once for each certificate of the chains.

## Exceptions

- (1–2) None: what does not verify is an error value.
- (3) `bad_expected_access<E>` with the error's message when `signature` holds no value.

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
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key);
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->signatures[0].signer[0].subject().common_name(), v->signatures[0].level == crypto::esig::level::b_b);
}
```

Output:

```text
Jan Kowalski true
```

## See also

- [verify_detached](cades-verify_detached.md), [verified](cades-verified.md)
- [sgcl::crypto::cades](cades.md)
