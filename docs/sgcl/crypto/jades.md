[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::jades

```cpp
#include <sgcl/crypto/jades.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::jades {
    struct verified;
    
    expected<string, error> sign(span<const byte> payload, const x509::certificate& signer,
                                 const x509::signing_key& key, const esig::sign_options& o = {});
    expected<string, error> sign_detached(span<const byte> payload,
                                          const x509::certificate& signer,
                                          const x509::signing_key& key,
                                          const esig::sign_options& o = {});
    async::task<expected<string, error>> async_sign(vector<byte> payload, x509::certificate signer,
                                                    x509::signing_key key,
                                                    esig::sign_options o) noexcept;
    async::task<expected<string, error>> async_sign_detached(vector<byte> payload,
                                                             x509::certificate signer,
                                                             x509::signing_key key,
                                                             esig::sign_options o) noexcept;
    expected<string, error> extend(const string& signature, const esig::sign_options& o);
    expected<string, error> extend_detached(const string& signature, span<const byte> payload,
                                            const esig::sign_options& o);
    async::task<expected<string, error>> async_extend(string signature,
                                                      esig::sign_options o) noexcept;
    expected<verified, error> verify(string_view signature, const esig::verify_options& o = {});
    expected<verified, error> verify_detached(string_view signature, span<const byte> payload,
                                              const esig::verify_options& o = {});
}
```

`sgcl::crypto::jades` is JAdES (ETSI TS 119 182-1 v1.2.1), the advanced electronic signature on JWS (RFC 7515),
at the baseline levels B-B, B-T, B-LT and B-LTA ([esig](esig.md) has the options and the report): JSON documents
and API messages signed so that the EU's validators accept them. B-B is a compact JWS any JOSE library verifies.
Tested against OpenSSL (the JWS signature over its signing input, the time-stamps). **The implementation has not
been through an independent audit.**

## Rules

- **The protected header** holds `alg`, `x5t#S256`, `x5c`, `iat` (the claimed time; `sigT` is read in signatures
  made before 2025-07-15, never written) and `cty`, `srCms`, `sigPl`, `srAts`, `sigPId` when the options ask.
- **The unprotected `etsiU`** holds base64url-encoded elements: `sigTst` (B-T), `anyValData` with `xVals` and
  `rVals` (B-LT), `arcTst` (B-LTA, renewed by extend). An etsiU in clear JSON is read, its arcTst not verified
  (it would need JSON canonicalization).
- **verify reports every signature** of a general serialization (at most 64); `crit` naming a parameter the module
  does not take, `b64`, and `alg` of another key are refused.

## How it works

The model of the levels, the time-stamps and the revocation data is [esig](esig.md#how-it-works)'s. Each signature
of a serialization (at most 64) is verified on its own, with its own pool of certificates and its own revocation
check. The payload is kept once for all of them and hashed once for each distinct signature; an archive time-stamp's
input is the payload, the protected header and the signature, then the etsiU elements before it, hashed once for
each hash along the time-stamps ([verify](jades-verify.md#how-it-works)). [extend](jades-extend.md#how-it-works)
refuses a serialization of several signatures before it reads them, and appends to etsiU what the level asks and the
signature does not hold.

## Member types

| Type | Definition |
|---|---|
| [verified](jades-verified.md) | what a verification gives: the reports, the payload, the header |

## Non-member functions

| Function | Description |
|---|---|
| [async_extend](jades-async_extend.md) | extend as a task |
| [extend](jades-extend.md) | a signature raised to a level |
| [extend_detached](jades-extend_detached.md) | a detached signature raised to a level, its payload given |
| [sign, async_sign](jades-sign.md) | a JAdES signature of the payload, attached; as a task |
| [sign_detached, async_sign_detached](jades-sign_detached.md) | a JAdES signature of the payload, detached; as a task |
| [verify](jades-verify.md) | every signature verified and its level |
| [verify_detached](jades-verify_detached.md) | verify over the payload given |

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
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::jades::sign(string(R"({"invoice":"7/2026"})").as_span(), signer, key,
                                 {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::jades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->signatures[0].level == crypto::esig::level::b_t,
            v->header["alg"].as_string());
}
```

Output:

```text
true ES256
```

## See also

- [esig](esig.md): the levels, the options, the report
- [jose](jose.md): JWS, JWT
- [tsp](tsp.md): the time-stamps
