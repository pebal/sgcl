[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::sse

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    enum class sse : uint8_t { none, s3 };
}
```

The encryption at rest a write asks the server for (`x-amz-server-side-encryption`); SSE-C is asked by a
[sse_customer_key](sse_customer_key.md) instead.

At the [server](server/README.md) every key of SSE is a [crypto::secret\<32\>](../../crypto/secret/README.md)
and no text form of one is built: an object's data key is drawn into one, stored only wrapped by AES-256-GCM under
the master key or the client's key and unwrapped into one for a read; the client's key is decoded into one from its
field, where its base64 stays as the protocol sends it. Each is zeroed when its work ends: a request's keys when the
request ends, a write's data key once its last block is sealed or the write is given up, a read's once the last byte
of its range is given or a read fails, one dropped before then when the collector destroys what holds it, and the
master key at the server's [close](server/close.md). Holding a key allocates nothing (wrapping one and sealing a
block do); a copy of a key costs a zeroing of 32 bytes.

| Value | Description |
|---|---|
| `none` | none asked (a server that encrypts everything still does) |
| `s3` | SSE-S3, `AES256`: the server's keys |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::put_options o;
    o.server_side = net::s3::sse::s3;
    println("{}", o.server_side == net::s3::sse::s3);
}
```

Output:

```text
true
```

## See also

- [put_options](put_options.md)
- [s3](README.md)
