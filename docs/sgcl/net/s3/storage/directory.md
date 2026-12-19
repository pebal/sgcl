[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [storage](README.md)

# sgcl::net::s3::storage::directory

```cpp
static expected<storage, io::error> directory(string_view root);
```

The storage of a directory, made when it is missing: its format checked, every bucket's configuration, every version's and every upload's description read into the index, and the files no description refers to — the bytes of a write that never committed, a temporary file — removed.

## Parameters

| Parameter | Description |
|---|---|
| `root` | the directory |

## Return value

The storage; the directory's errors, `EINVAL` for a directory of another format.

## Complexity

Linear in the versions held.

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
    auto st = net::s3::storage::directory("data");
    println("{} {}", st.has_value(), st->is_memory());
}
```

Output:

```text
true false
```

## See also

- [memory](memory.md)
- [storage](README.md)
