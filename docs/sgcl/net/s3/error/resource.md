[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::resource

```cpp
const string& resource() const noexcept;
```

The bucket or the key the error is of (`/photos/cat.jpg`); a removal of many gives each key's error its key here.

## Parameters

None.

## Return value

The resource.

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
    net::s3::error e("NoSuchKey", "", 404, "/photos/cat.jpg", "4442587FB7D0A2F9");
    println("{}", e.resource());
}
```

Output:

```text
/photos/cat.jpg
```

## See also

- [error](README.md)
