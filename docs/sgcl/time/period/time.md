[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::time

```cpp
constexpr duration time() const noexcept;
```

The part of the clock: the hours, minutes and seconds of the text and their fraction, as one [duration](../../core/duration/README.md) of elapsed time.

## Parameters

None.

## Return value

The time, of any sign.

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
    time::period p("PT1H30M0.5S");
    println("{} {}", p.time(), p.time().milliseconds());
}
```

Output:

```text
1h30m0.5s 5400500
```

## See also

- [years](years.md), [months](months.md), [days](days.md): the fields of the calendar
- [sgcl::time::period](README.md)
