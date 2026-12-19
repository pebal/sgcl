[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [token](README.md)

# sgcl::crypto::tsp::token::verify

```cpp
[[nodiscard]] expected<verified, error> verify(span<const byte> data,                           // (1)
                                               const verify_options& o = {}) const;
[[nodiscard]] expected<verified, error> verify_digest(hash_id hash, span<const byte> digest,    // (2)
                                                      const verify_options& o = {}) const;
```

Whether the token stamps the data and a TSA the options trust signed it:

1. of the data, hashed here by the token's hash;
2. of a digest the caller made.

Checked: the one SignerInfo (the content type and message digest of its signed attributes, its signature, the
signer's certificate carried or among `o.certificates`, its keyUsage); the signing-certificate attribute (v2, or v1)
names that certificate; its extendedKeyUsage is critical and timeStamping alone (RFC 3161 §2.3); its chain verifies
under `o.chain` at genTime, unless `o.chain.time` names another (the key usage timeStamping); the imprint is the
data's. Revocation is not checked.

## Parameters

| Parameter | Description |
|---|---|
| `data` | (1) the data the token stamps |
| `hash` | (2) the digest's hash |
| `digest` | (2) the digest |
| `o` | the chain's options, the certificates not carried ([verify_options](../tsp-verify_options.md)) |

## Return value

What the token establishes ([verified](../tsp-verified.md)), or a [crypto::error](../error/README.md): `errc::verification` for each failure, named (with its `x509::reason` for the chain).

## Complexity

- (1) Linear in the size of the data, and a chain's verification.
- (2) A chain's verification.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a TSA of its own: a CA and a time-stamping certificate it issued
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    crypto::tsp::request req(string("contract.pdf bytes").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key,
                                    {.policy = "1.3.6.1.4.1.99999.1"}).value();
    auto token = crypto::tsp::response::parse(der)->verify(req, {.chain = {.roots = roots}});
    auto v = token->verify(string("contract.pdf bytes").as_span(), {.chain = {.roots = roots}});
    println("{}", v.has_value());
    println("{}", token->verify(string("other bytes").as_span(), {.chain = {.roots = roots}})
                      .error()
                      .message());
}
```

Output:

```text
true
sgcl::crypto::tsp: the token stamps other data
```

## See also

- [response::verify](../tsp-response/verify.md)
- [sgcl::crypto::tsp::token](README.md)
