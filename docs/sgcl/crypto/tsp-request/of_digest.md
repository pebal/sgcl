[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::of_digest

```cpp
static request of_digest(hash_id hash, span<const byte> digest,
                         const request_options& o = {});
```

A request for a digest the caller made (of a file hashed as it was read, a signature's value), as the constructor
makes one of data; `o.hash` is not used.

## Parameters

| Parameter | Description |
|---|---|
| `hash` | the digest's hash: SHA-256, SHA-384, SHA-512 |
| `digest` | the digest |
| `o` | the policy, the nonce, the certificate |

## Return value

The request.

## Complexity

Constant.

## Exceptions

`std::invalid_argument` for another hash, a digest of another length than the hash's, a policy that is not an OID.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto d = crypto::sha384::of("data");
    auto req = crypto::tsp::request::of_digest(crypto::hash_id::sha384, d);
    println("{}", req.hash() == crypto::hash_id::sha384);
}
```

Output:

```text
true
```

## See also

- [request](tsp-request.md)
- [sgcl::crypto::tsp::request](README.md)
