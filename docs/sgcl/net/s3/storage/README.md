[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md)

# sgcl::net::s3::storage

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    class storage;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::storage` is where a [server](../server/README.md) keeps its buckets: a [directory](directory.md),
durable, or [memory](memory.md). In a directory each version's bytes are a file written to a temporary name,
synced and renamed, and each version's description (its key, fields, metadata, encryption, the files of its bytes)
a JSON file beside them whose rename is the version's commit; the index of keys and versions is held in memory
and read back from the descriptions when the storage is opened, what no description refers to removed then.

## Rules

- A handle of one word: a copy is the same storage. Two servers over one storage share its buckets.
- One process opens a directory at a time.

## Member functions

| Function | Description |
|---|---|
| [directory](directory.md) | the storage of a directory, its index read |
| [memory](memory.md) | an empty storage in memory |
| [buckets](buckets.md) | the buckets it holds |
| [is_memory](is_memory.md) | whether it is in memory |
| [operator==](operator_cmp.md) | whether two handles are the same storage |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    auto st = net::s3::storage::directory("s3-data").value();
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(st, so);
    store.create_bucket("photos").value();
    println("{}", net::s3::storage::directory("s3-data")->buckets()[0]);
}
```

Output:

```text
photos
```

## See also

- [server](../server/README.md)
- [s3](../README.md)
