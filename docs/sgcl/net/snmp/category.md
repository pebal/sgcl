[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::category

```cpp
const std::error_category& category() noexcept;
```

The error category of [errc](errc.md), named `"snmp"`: its messages are the agent's error-status by name
(`"notWritable"`) and the reports of USM in words.

## Parameters

None.

## Return value

The category, one object for the process.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>

using namespace sgcl;

int main() {
    println("{}", net::snmp::category().name());
}
```

Output:

```text
snmp
```

## See also

- [errc](errc.md)
- [make_error_code](make_error_code.md)
- [snmp](README.md)
