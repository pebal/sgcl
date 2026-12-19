[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::to_string, sgcl::time::operator\<\< (sgcl::time::period)

```cpp
string to_string() const noexcept;                                                             // (1)
template<class CharT, class Traits>
friend std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,    // (2)
                                                     const period& p);
```

1. ISO 8601's text: the fields that are not zero in their order, `P1Y2M10DT2H30M`; the time's hours, minutes and seconds, the seconds with their fraction to the nanosecond, trailing zeros dropped (`PT1.5S`); `P0D` for a period of nothing. When no field is above zero the sign is written once before the `P` (`-P1Y2M`), otherwise each negative field has its own (`P1Y-2M`). [parse](parse.md) reads the text back to the same fields.
2. Writes `p.to_string()` to a stream.

## Parameters

| Parameter | Description |
|---|---|
| `os` | the stream |
| `p` | the period |

## Return value

- (1) The text.
- (2) `os`.

## Complexity

Constant: some 70 characters at most.

## Exceptions

- (1) None.
- (2) What the stream throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    println("{} {} {}", time::period(0, 0, 14), time::period(-1, -2, 0, -std::chrono::hours(3)), time::period(1, -2, 0));
    println("{} {}", time::period(0, 0, 0, std::chrono::milliseconds(1500)), time::period());
}
```

Output:

```text
P14D -P1Y2MT3H P1Y-2M
PT1.5S P0D
```

## See also

- [parse](parse.md): the text read
- [sgcl::time::period](README.md)
