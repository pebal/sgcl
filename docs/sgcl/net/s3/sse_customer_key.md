[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::sse_customer_key

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct sse_customer_key {
        crypto::secret<32> key;

        explicit sse_customer_key(const crypto::secret_bytes& bytes);
        explicit sse_customer_key(crypto::secret<32>&& k) noexcept;
        explicit sse_customer_key(const sse_customer_key& other) noexcept;
        sse_customer_key(sse_customer_key&&) noexcept = default;

        sse_customer_key& operator=(const sse_customer_key& other) noexcept;
        sse_customer_key& operator=(sse_customer_key&&) noexcept = default;

        friend bool operator==(const sse_customer_key&, const sse_customer_key&) noexcept = default;
    };
}
```

`sgcl::net::s3::sse_customer_key` is the program's AES-256 key of SSE-C: sent with each request of the object (with its MD5), never stored by the service, which keeps only what recognises it. A read without it, or with another key, is refused. The requests go over HTTPS only.

The key is a [crypto::secret\<32\>](../../crypto/secret/README.md), made from a
[crypto::secret_bytes](../../crypto/secret_bytes/README.md) of 32 bytes, copied, or from a `crypto::secret<32>`,
taken over; a program fills one with `crypto::random::fill` into a `crypto::secret_bytes(32)`. The copy is explicit:
`put_options` and `get_options` copy the key with themselves and `o.sse_customer = k` copies it, a designated
initializer names the copy, `{.sse_customer = net::s3::sse_customer_key(k)}`, and `sse_customer_key b = k;` does
not compile. Every copy zeroes its bytes when it goes, and `==` compares two keys in constant time. A request
carries the key in base64 (and its MD5) in its header fields, as the protocol sends it: the base64 is written straight
into a `crypto::secret_text` and set as the request's secret field
([set_secret_header](../http/request/set_secret_header.md)), for a copy the source's key too, each zeroed once the
request has gone; the MD5 of the key is a plain field, as it says nothing of the key.

## Member objects

| Member | Description |
|---|---|
| `key` | the 32 bytes, a `crypto::secret<32>` |

## Member functions

| Function | Description |
|---|---|
| `sse_customer_key(bytes)` | the key of a `crypto::secret_bytes`, copied; `invalid_argument` when it is not 32 bytes |
| `sse_customer_key(k)` | the key of a `crypto::secret<32>`, taken over |
| `sse_customer_key(other)`, `operator=` | a copy, by name: `sse_customer_key(k)`, an assignment, the options that hold it |
| `operator==` | whether two keys are the same, compared in constant time |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    crypto::secret_bytes raw(32);
    crypto::random::fill(raw);
    net::s3::sse_customer_key k(raw);
    net::s3::put_options o;
    o.sse_customer = k;
    println("{}", o.sse_customer->key.size);
}
```

Output:

```text
32
```

## See also

- [put_options](put_options.md), [get_options](get_options.md)
- [s3](README.md)
