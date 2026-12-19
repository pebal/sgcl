[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [storage](README.md)

# sgcl::net::s3::storage::buckets

```cpp
vector<string> buckets() const;
```

The buckets the storage holds, by name.

## Parameters

None.

## Return value

The names.

## Complexity

Linear in the buckets.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    auto st = net::s3::storage::memory();
    net::s3::server store(st, {});
    store.create_bucket("photos").value();
    println("{}", st.buckets().size());
}
```

Output:

```text
1
```

## See also

- [server::create_bucket](../server/create_bucket.md)
- [storage](README.md)
