[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::length

```cpp
duration length() const noexcept;
```

The elapsed time from the start to the end, `end() - start()`: what a stopwatch would show, so a day across a change of the clock is 23 or 25 hours.

## Parameters

None.

## Return value

The length, zero for an empty interval.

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
    println(time::interval("2026-03-28T12:00+01:00/2026-03-29T12:00+02:00").length());
}
```

Output:

```text
23h0m0s
```

## See also

- [between](../between.md): the same stretch as a period of the calendar
- [sgcl::time::interval](README.md)
