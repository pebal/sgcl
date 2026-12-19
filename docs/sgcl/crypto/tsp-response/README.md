[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md)

# sgcl::crypto::tsp::response

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    class response {
    public:
        static expected<response, error> parse(span<const byte> der) noexcept;
        static expected<response, error> parse(const req::declares<family::bytes> auto& der) noexcept;

        tsp::status status() const noexcept;
        const string& status_text() const noexcept;
        tsp::failure failure() const noexcept;
        optional<tsp::token> token() const noexcept;

        expected<tsp::token, error> verify(const request& r, const verify_options& o = {}) const;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::response` is a TimeStampResp (RFC 3161 §2.4.2): the TSA's answer to a request, its status and,
when granted, the token. [verify](verify.md) checks it is the answer to the request and gives the token.

## Rules

- **A handle of one word**, read once.

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | a response read (static) |

#### Observers

| Function | Description |
|---|---|
| [status](status.md) | PKIStatus |
| [status_text](status_text.md) | the TSA's texts |
| [failure](failure.md) | what a rejection names |
| [token](token.md) | the token, when granted |

#### Verification

| Function | Description |
|---|---|
| [verify](verify.md) | the token of the response to a request, verified |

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
    crypto::tsp::request req(string("data").as_span());
    auto der = crypto::tsp::respond(req.to_der(), tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    auto resp = crypto::tsp::response::parse(der.value());
    println("{}", resp->verify(req, {.chain = {.roots = roots}}).has_value());
}
```

Output:

```text
true
```

## See also

- [token](../tsp-token/README.md)
- [sgcl::crypto::tsp](../tsp.md)
