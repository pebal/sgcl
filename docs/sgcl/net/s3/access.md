[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::access

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    enum class access : uint8_t { none, read, read_write };
}
```

What a server's [key](key.md) may do with a bucket.

| Value | Description |
|---|---|
| `none` | nothing |
| `read` | list it, read and head its objects |
| `read_write` | and write, copy, remove, upload in parts |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::key k{"reader", "reader-secret", {{"photos", net::s3::access::read}}, false};
    println("{}", k.buckets[0].second == net::s3::access::read);
}
```

Output:

```text
true
```

## See also

- [key](key.md)
- [s3](README.md)
