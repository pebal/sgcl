[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::text

```cpp
const string& text() const noexcept;
```

The service's message alone.

## Parameters

None.

## Return value

The message.

## Complexity

Constant.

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
    net::s3::error e("NoSuchKey", "The specified key does not exist.", 404);
    println("{}", e.text());
}
```

Output:

```text
The specified key does not exist.
```

## See also

- [error](README.md)
