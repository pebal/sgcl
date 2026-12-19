[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::years

```cpp
constexpr int years() const noexcept;
```

The years.

## Parameters

None.

## Return value

The years, of any sign.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    println(time::period(3, 14, 0).years());
}
```

Output:

```text
3
```

## See also

- [time](time.md): the time of the clock
- [normalized](normalized.md): the months in years
- [sgcl::time::period](README.md)
