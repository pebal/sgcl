[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::request_id

```cpp
const string& request_id() const noexcept;
```

The id of the request the service gave (`x-amz-request-id`, `<RequestId>`), what its operators ask for.

## Parameters

None.

## Return value

The id.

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
    println("{}", e.request_id());
}
```

Output:

```text
4442587FB7D0A2F9
```

## See also

- [error](README.md)
