[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::period

```cpp
constexpr period() noexcept;                                                       // (1)
constexpr period(int years, int months, int days, duration time = {}) noexcept;    // (2)
explicit period(string_view text);                                                 // (3)
period(std::nullptr_t) = delete;                                                   // (4)
```

1. `P0D`: every field zero.
2. The fields as they are given, of any sign; nothing is carried (`period(0, 14, 0)` is `P14M`).
3. The period a literal text of the program spells, as [parse](parse.md) reads it; a text from outside the program is
   parsed, and its error is a value.
4. Deleted: `period(nullptr)` and `period(0)` do not compile; a null pointer, which a literal `0` also is, would
   otherwise reach the text's view.

## Parameters

| Parameter | Description |
|---|---|
| `years`, `months`, `days` | the fields of the calendar |
| `time` | the time of the clock, elapsed time |
| `text` | ISO 8601's text of a period |

## Complexity

Constant; (3) linear in the length of the text.

## Exceptions

`bad_expected_access<time::error>` from (3) with `parse`'s message when the text is not a period; (1) and (2) none.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::period none;
    time::period quarter(0, 3, 0);
    time::period shift(0, 0, 0, std::chrono::hours(8));
    time::period literal("P2W");
    println("{} {} {} {}", none, quarter, shift, literal);
}
```

Output:

```text
P0D P3M PT8H P14D
```

## See also

- [parse](parse.md): a text from outside
- [sgcl::time::period](README.md)
