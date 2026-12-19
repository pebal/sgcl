[sgcl](../../README.md) › [core](../README.md) › [mapper_error](README.md)

# sgcl::mapper_error::mapper_error

```cpp
mapper_error(reason why, string field, string detail = string()) noexcept;
```

Constructs an error of the reason `why` for the entry `field`, with the setter's words `detail`. The views and the
mappers make one; a program makes one to compare with, or to report a refusal of its own the same way.

## Parameters

| Parameter | Description |
|---|---|
| `why` | the [reason](../mapper_error-reason.md) |
| `field` | the entry's name |
| `detail` | the setter's words; empty for the other reasons |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    mapper_error e(mapper_error::reason::refused, "email", "not an e-mail address");
    println(e.message());
}
```

Output:

```text
email: not an e-mail address
```

## See also

- [message](message.md)
- [sgcl::mapper_error](README.md)
