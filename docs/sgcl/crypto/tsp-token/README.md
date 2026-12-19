[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md)

# sgcl::crypto::tsp::token

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    class token {
    public:
        static expected<token, error> parse(span<const byte> der) noexcept;

        time::datetime time() const noexcept;
        optional<duration> accuracy() const noexcept;
        const string& policy() const noexcept;
        const vector<byte>& serial_number() const noexcept;
        hash_id hash() const noexcept;
        const vector<byte>& digest() const noexcept;
        const vector<byte>& nonce() const noexcept;
        bool ordering() const noexcept;
        const x509::chain& certificates() const noexcept;
        slice<const byte> raw() const noexcept;

        expected<verified, error> verify(span<const byte> data, const verify_options& o = {}) const;
        expected<verified, error> verify_digest(hash_id hash, span<const byte> digest,
                                                const verify_options& o = {}) const;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::token` is a TimeStampToken (RFC 3161 §2.4.2): a CMS SignedData of a TSTInfo, the TSA's
signature over the hash of the data and the time. Read from a response, from a file beside the data, from the unsigned
attributes of a signature; its fields are readable at once, and [verify](verify.md) says whether they are to be
believed.

## Rules

- **A handle of one word**: the token keeps its own copy of its bytes, its fields read from them once.
- **Read is not verified**: what the fields say counts after [verify](verify.md).

## How it works

The bytes are copied once into the token and read where they lie: the SignedData, the TSTInfo, the certificates.
[verify](verify.md) checks the one SignerInfo (its signed attributes' digest and signature), the signing-certificate
attribute against the signer's certificate (one hash), the certificate's usage, and builds and checks its chain under
the options: no network, no revocation.

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | a token read (static) |

#### Observers

| Function | Description |
|---|---|
| [time](time.md) | genTime |
| [accuracy](accuracy.md) | how far genTime may be off |
| [policy](policy.md) | the TSA's policy |
| [serial_number](serial_number.md) | the token's serial number |
| [hash](hash.md) | the imprint's hash |
| [digest](digest.md) | the imprint |
| [nonce](nonce.md) | the request's nonce |
| [ordering](ordering.md) | whether the TSA's tokens are ordered by genTime |
| [certificates](certificates.md) | the certificates carried |
| [raw](raw.md) | the token's bytes |

#### Verification

| Function | Description |
|---|---|
| [verify](verify.md) | the token of the data, signed by a TSA of a chain the options trust; verify_digest of a digest |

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
    println("{} {}", v.has_value(), v->tsa[0].subject().common_name());
}
```

Output:

```text
true Test TSA
```

## See also

- [response](../tsp-response/README.md)
- [sgcl::crypto::tsp](../tsp.md)
