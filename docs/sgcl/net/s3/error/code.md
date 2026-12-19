[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::code

```cpp
const string& code() const noexcept;
```

The service's code (`"NoSuchKey"`, `"AccessDenied"`, `"SignatureDoesNotMatch"`); empty for a failure of the transport.

## Parameters

None.

## Return value

The code.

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
    net::s3::error e("NoSuchBucket", "The specified bucket does not exist", 404);
    println("{}", e.code());
}
```

Output:

```text
NoSuchBucket
```

## See also

- [error](README.md)
