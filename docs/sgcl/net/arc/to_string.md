[sgcl](../../README.md) › [net](../README.md) › [arc](README.md)

# sgcl::net::arc::to_string

```cpp
string to_string(status s) noexcept;
```

The status as `cv=` and an Authentication-Results field write it: `"none"`, `"pass"`, `"fail"`.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the status |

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
    for (auto s : {net::arc::status::none, net::arc::status::pass, net::arc::status::fail}) {
        println("{}", net::arc::to_string(s));
    }
}
```

Output:

```text
none
pass
fail
```

## See also

- [status](status.md)
- [arc](README.md)
