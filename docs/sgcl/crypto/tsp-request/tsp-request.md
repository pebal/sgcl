[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::request

```cpp
explicit request(span<const byte> data, const request_options& o = {});
```

A request for the data: hashed here by `o.hash`, a random nonce of 64 bits when `o.nonce`, `o.policy`, the TSA's
certificate asked for when `o.certificate`.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the data to stamp: bytes (a text through `as_span()`) |
| `o` | the hash, the policy, the nonce, the certificate ([request_options](../tsp-request_options.md)) |

## Complexity

Linear in the size of the data.

## Exceptions

`std::invalid_argument` for a hash other than SHA-256, SHA-384, SHA-512, or a policy that is not an OID.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request req(string("data").as_span());
    println("{} {}", req.digest().size(), req.certificate_requested());
}
```

Output:

```text
32 true
```

## See also

- [of_digest](of_digest.md)
- [sgcl::crypto::tsp::request](README.md)
