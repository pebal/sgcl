[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::error

```cpp
error() noexcept = default;                                                             // (1)
error(const string& code, const string& message, int status) noexcept;                  // (2)
error(const string& code, const string& message, int status, const string& resource,    // (3)
      const string& request_id) noexcept;
explicit error(const io::error& e) noexcept;                                            // (4)
```

1. No error: no code, status 0.
2. The service's answer: `"NoSuchKey"`, `"The specified key does not exist."`, 404.
3. The same with the resource and the request's id.
4. A failure of the transport.

## Parameters

| Parameter | Description |
|---|---|
| `code` | the service's code |
| `message` | its message |
| `status` | the HTTP status |
| `resource` | the bucket or the key |
| `request_id` | the request's id |
| `e` | the transport's error |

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
    net::s3::error e("SlowDown", "Please reduce your request rate.", 503);
    println("{}", e.message());
}
```

Output:

```text
SlowDown: Please reduce your request rate. (503)
```

## See also

- [error](README.md)
