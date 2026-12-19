[sgcl](../../../README.md) › [net](../../README.md) › [sigv4](../README.md) › [credentials](README.md)

# sgcl::net::sigv4::credentials::from_environment

```cpp
static optional<credentials> from_environment();
```

The credentials of the environment: `AWS_ACCESS_KEY_ID`, `AWS_SECRET_ACCESS_KEY` and `AWS_SESSION_TOKEN`, as the
AWS tools read them; the secret and the token each copied into a
[crypto::secret_text](../../../crypto/secret_text/README.md).

## Parameters

None.

## Return value

The credentials; none when either of the first two is not set or is empty.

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
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    println("{}", net::sigv4::credentials::from_environment().has_value());
}
```

Sample output:

```text
false
```

## See also

- [credentials](README.md)
