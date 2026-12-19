[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::to_der

```cpp
vector<byte> to_der() const;
```

The TimeStampReq's DER: what is sent to the TSA (`application/timestamp-query`). Without a nonce, a policy or
certReq, a request of SHA-256 is 56 bytes: the version (3), the imprint's AlgorithmIdentifier (15) and digest (34), in
a SEQUENCE.

## Parameters

None.

## Return value

The bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request req(string("data").as_span(), {.nonce = false, .certificate = false});
    println("{}", req.to_der().size());
}
```

Output:

```text
56
```

## See also

- [parse](parse.md)
- [sgcl::crypto::tsp::request](README.md)
