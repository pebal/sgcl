[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::local_stamper

```cpp
stamper local_stamper(const x509::certificate& tsa, const x509::signing_key& key,
                      const respond_options& o);
```

A [stamper](tsp-stamper.md) that answers from [respond](tsp-respond.md): for a program that is its own TSA, and for
tests. Its task makes the response, reads it and gives its token; a rejection is `errc::verification` with the failure
named, and a key that does not sign is the task's error, as [respond](tsp-respond.md) answers it: a token's failure with
the token's code and message, [errc::closed](errc.md) for the key of a closed PKCS #12 file. The token is not verified
here: its chain is the verifier's of the signature it is put in.

## Parameters

| Parameter | Description |
|---|---|
| `tsa` | the TSA's certificate, kept |
| `key` | its key, kept as given: a key of the module's kinds is a view that must outlive the stamper; a token's key is held by the stamper, its handle copied, and a PKCS #12 file's key with its file |
| `o` | the responder's options, kept |

## Return value

The stamper.

## Complexity

Constant; each call as respond().

## Exceptions

None; each call's task throws what [respond](tsp-respond.md) throws.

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
    auto stamp = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.67295.1.1"});
    auto token = stamp(crypto::tsp::request(string("data").as_span())).wait();
    println("{}", token->policy());
}
```

Output:

```text
1.3.6.1.4.1.67295.1.1
```

## See also

- [stamper](tsp-stamper.md)
- [sgcl::crypto::tsp](tsp.md)
