[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::days

```cpp
constexpr int days() const noexcept;
```

The days; a week of the text is seven of them.

## Parameters

None.

## Return value

The days, of any sign.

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
    println(time::period("P2W3D").days());
}
```

Output:

```text
17
```

## See also

- [time](time.md): the time of the clock
- [normalized](normalized.md): the months in years
- [sgcl::time::period](README.md)
