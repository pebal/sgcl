[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::key

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct key {
        string access_key;
        crypto::secret_text secret_key;
        vector<pair<string, access>> buckets;
        bool admin = false;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::key` is an access key of a [server](server/README.md), its secret, and what it may do: its buckets,
each by name or `"*"` with its [access](access.md) (none listed: every bucket, read and write), and whether it may
make, remove and configure buckets. Finer rules — by prefix, by time, by tenant — are the
[server_options](server_options.md)' hook's.

The secret is a [crypto::secret_text](../../crypto/secret_text/README.md): a literal sets it, as in
`{"ops", "ops-secret", {}, true}`, a `string` only by name, `crypto::secret_text(s)`; the struct copies it with
itself, each copy in storage of its own zeroed when it goes. A key needs a secret: an empty one is a valid HMAC key
anyone could sign with, so the [server](server/server.md)'s constructor, [serve and async_serve](serve.md) refuse a key
with an empty secret (`std::invalid_argument`). The server keeps a copy of each key, whose secret its
[close](server/close.md) zeroes; from then on it knows no key.

## Member objects

| Member | Description |
|---|---|
| `access_key` | the key's id, what Credential= names |
| `secret_key` | its secret, what signatures are made under, a `crypto::secret_text` |
| `buckets` | its buckets and their access; none: every bucket, `read_write` |
| `admin` | it may create, remove and configure buckets (versioning, lifecycle); `false` by default |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    auto rw = net::s3::access::read_write;
    so.keys.push_back({"backup", "backup-secret", {{"backups", rw}}, false});
    so.keys.push_back({"ops", "ops-secret", {}, true});
    println("{}", so.keys.size());
}
```

Output:

```text
2
```

## See also

- [server_options](server_options.md), [access](access.md)
- [s3](README.md)
