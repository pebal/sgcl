[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::months

```cpp
constexpr int months() const noexcept;
```

The months, as given: not brought into years.

## Parameters

None.

## Return value

The months, of any sign.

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
    println(time::period(3, 14, 0).months());
}
```

Output:

```text
14
```

## See also

- [time](time.md): the time of the clock
- [normalized](normalized.md): the months in years
- [sgcl::time::period](README.md)
