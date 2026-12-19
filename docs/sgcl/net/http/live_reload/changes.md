[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [live_reload](README.md)

# sgcl::net::http::live_reload::changes

```cpp
uint64_t changes() const noexcept;
```

Returns how many changes the middleware has sent to its pages so far: each a burst of file events within the
coalescing time, of every watched directory.

## Parameters

None.

## Return value

The count.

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
    net::http::live_reload reload({.watch = {}});
    println("{}", reload.changes());
}
```

Output:

```text
0
```

## See also

- [live_reload](README.md)
