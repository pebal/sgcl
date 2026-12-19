[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md)

# sgcl::crypto::tsp::request

```cpp
#include <sgcl/crypto/tsp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::tsp {
    class request {
    public:
        explicit request(span<const byte> data, const request_options& o = {});
        static request of_digest(hash_id hash, span<const byte> digest,
                                 const request_options& o = {});
        static expected<request, error> parse(span<const byte> der) noexcept;
        static expected<request, error> parse(const req::declares<family::bytes> auto& der) noexcept;

        vector<byte> to_der() const;
        hash_id hash() const noexcept;
        const vector<byte>& digest() const noexcept;
        const vector<byte>& nonce() const noexcept;
        const string& policy() const noexcept;
        bool certificate_requested() const noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::tsp::request` is a TimeStampReq (RFC 3161 §2.4.1): the message imprint (the hash of the data), a
nonce, a policy, whether the TSA's certificate is asked for. Made of the data or of its digest, written to DER and
sent; read from DER on the TSA's side.

## Rules

- **A handle of one word**, read or made once and never changed: a copy shares it.
- **The data is hashed when the request is made** and never kept: a request holds a digest of 32 to 64 bytes, a nonce
  of 8, the policy.

## Member functions

| Function | Description |
|---|---|
| [request](tsp-request.md) | a request for the data |
| [of_digest](of_digest.md) | a request for a digest (static) |
| [parse](parse.md) | a TimeStampReq read (static) |
| [to_der](to_der.md) | the TimeStampReq's DER |

#### Observers

| Function | Description |
|---|---|
| [hash](hash.md) | the imprint's hash |
| [digest](digest.md) | the imprint |
| [nonce](nonce.md) | the nonce |
| [policy](policy.md) | reqPolicy |
| [certificate_requested](certificate_requested.md) | certReq |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request req(string("contract.pdf bytes").as_span());
    auto back = crypto::tsp::request::parse(req.to_der());
    println("{} {}", back->digest() == req.digest(), back->nonce() == req.nonce());
}
```

Output:

```text
true true
```

## See also

- [response](../tsp-response/README.md)
- [sgcl::crypto::tsp](../tsp.md)
