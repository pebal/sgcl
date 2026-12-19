[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::interval

```cpp
interval() noexcept;                                              // (1)
interval(const datetime& start, const datetime& end) noexcept;    // (2)
interval(const datetime& start, const period& p) noexcept;        // (3)
interval(const period& p, const datetime& end) noexcept;          // (4)
explicit interval(string_view text);                              // (5)
interval(std::nullptr_t) = delete;                                // (6)
```

1. The empty interval at 1970-01-01T00:00:00Z.
2. From `start` to `end`; an `end` before `start` is the empty interval at `start`.
3. From `start` to `start + p` ([operator+](../period/operator_arith.md)).
4. From `end - p` to `end`.
5. The interval a literal text of the program spells, as [parse](parse.md) reads it; a text from outside is parsed.
6. Deleted: `interval(nullptr)` and `interval(0)` do not compile; a null pointer, which a literal `0` also is, would
   otherwise reach the text's view.

## Parameters

| Parameter | Description |
|---|---|
| `start`, `end` | the instants |
| `p` | the period from the start, or to the end |
| `text` | ISO 8601's text of an interval |

## Complexity

Constant; (3–4) a lookup of the zone's changes; (5) linear in the length of the text.

## Exceptions

`bad_expected_access<time::error>` from (5) with `parse`'s message when the text is not an interval; (1–4) none.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::datetime start("2026-01-31T00:00:00Z", time::rfc3339);
    println(time::interval(start, time::period(0, 1, 0)));
    println(time::interval(time::period(0, 0, 1), start));
    println(time::interval(start, start - std::chrono::hours(1)).is_empty());
}
```

Output:

```text
2026-01-31T00:00:00Z/2026-02-28T00:00:00Z
2026-01-30T00:00:00Z/2026-01-31T00:00:00Z
true
```

## See also

- [parse](parse.md): a text from outside
- [sgcl::time::interval](README.md)
