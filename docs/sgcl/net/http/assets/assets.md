[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::assets

```cpp
assets() noexcept = default;
```

Makes an assets of no files: every name unknown, an empty import map, a handler that answers 404. The files come from
[load](load.md) or [from_manifest](from_manifest.md); this is the value to hold before them.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::assets none;
    println("{} {}", none.size(), none.import_map());
}
```

Output:

```text
0 {"imports":{}}
```

## See also

- [load](load.md)
- [assets](README.md)
