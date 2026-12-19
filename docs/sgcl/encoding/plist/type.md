[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::type

```cpp
kind type() const noexcept;
```

The [kind](../plist-kind.md) of the value.

## Parameters

None.

## Return value

The kind.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::plist("x").type() == encoding::plist::kind::string);
}
```

Output:

```text
true
```

## See also

- [as_string, as_date, as_data, as_uid](as_string.md)
- [sgcl::encoding::plist](README.md)
