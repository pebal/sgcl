[sgcl](../../README.md) › [async](../README.md) › [pool_error](README.md)

# sgcl::async::pool_error::pool_error

```cpp
explicit pool_error(reason r, string detail = string()) noexcept;
```

An error of the reason `r`, with `detail`, the text of a failure of the function that makes a resource.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the reason |
| `detail` | the text of the failure, for `failed` |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool_error e(async::pool_error::reason::failed, "disk full");
    println("{}", e.message());
}
```

Output:

```text
the resource could not be made: disk full
```

## See also

- [sgcl::async::pool_error](README.md)
