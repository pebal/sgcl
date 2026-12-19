[sgcl](../../README.md) › [encoding](../README.md) › [json_path](README.md)

# sgcl::encoding::json_path::singular

```cpp
bool singular() const noexcept;
```

Whether the query selects at most one node, whatever the value: it has names and indexes alone, one in each segment
and no descendant, what RFC 9535 calls a singular query. Only such a query may be compared inside a filter.

## Parameters

None.

## Return value

`true` for a singular query.

## Complexity

Linear in the segments.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    for (const char* q : {"$", "$.a[0]['b']", "$.a[*]", "$..a", "$.a[0,1]"}) {
        println("{} {}", q, encoding::json_path(q).singular());
    }
}
```

Output:

```text
$ true
$.a[0]['b'] true
$.a[*] false
$..a false
$.a[0,1] false
```

## See also

- [select, nodes](select.md)
- [sgcl::encoding::json_path](README.md)
