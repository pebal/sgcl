[sgcl](../README.md) › [crypto](README.md) › [tsp](tsp.md)

# sgcl::crypto::tsp::request_options

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    struct request_options {
        hash_id hash = hash_id::sha256;
        string policy;
        bool nonce = true;
        bool certificate = true;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::request_options` is what a [request](tsp-request/README.md) asks of the TSA.

## Member objects

| Member | Description |
|---|---|
| `hash` | the message imprint's hash: SHA-256 (the default), SHA-384 or SHA-512; SHA-1 is refused |
| `policy` | reqPolicy, an OID; empty: the TSA's default |
| `nonce` | a random 64-bit nonce, which the response must repeat (RFC 3161 recommends one) |
| `certificate` | certReq: the TSA's certificate asked into the token |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request req(string("data").as_span(),
                             {.hash = crypto::hash_id::sha512, .nonce = false});
    println("{} {}", req.digest().size(), req.nonce().size());
}
```

Output:

```text
64 0
```

## See also

- [request](tsp-request/README.md)
- [sgcl::crypto::tsp](tsp.md)
