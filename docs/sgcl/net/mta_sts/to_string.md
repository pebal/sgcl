[sgcl](../../README.md) › [net](../README.md) › [mta_sts](README.md)

# sgcl::net::mta_sts::to_string

```cpp
string to_string(mode m) noexcept;
```

The mode as a policy file writes it: `"none"`, `"testing"`, `"enforce"`.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the mode |

## Return value

Its name.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    using net::mta_sts::mode;
    for (auto m : {mode::none, mode::testing, mode::enforce}) {
        println("{}", net::mta_sts::to_string(m));
    }
}
```

Output:

```text
none
testing
enforce
```

## See also

- [mode](mode.md)
- [mta_sts](README.md)
