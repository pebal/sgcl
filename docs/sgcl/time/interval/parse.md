[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::interval::parse

```cpp
static expected<interval, error> parse(string_view text) noexcept;
```

Reads ISO 8601's text of an interval (ISO 8601-1 5.6) in its three forms with an instant: `start/end`, `start/period`
and `period/end`. The instants are read as the [iso8601](../layout/README.md) layout reads them — a date alone is its
midnight, a time with no offset is UTC — and the period as [period::parse](../period/parse.md) reads it; between them
a solidus, or a double hyphen (`--`), which ISO 8601 allows where a solidus cannot stand, in a file name. An interval of
two periods, with no instant, and the abbreviated end (`2026-02-10/15`) are not read, nor the repeating intervals of
ISO 8601 (`R5/…`), which a recurrence rule of iCalendar says better.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |

## Return value

The interval, or an [error](../error/README.md) with a sentence and the byte the reading stopped on: no solidus, two
periods, an instant or a period that is not one, an end before the start, a period that goes back
(`2026-01-01/-P1D`, `-P1D/2026-01-02`).

The instant a period gives is saturated at the ends of the range, as a datetime's
[arithmetic](../datetime/operator_arith.md) is: `start/period` past the last instant ends there, `period/end`
before the first instant starts there, and a period that goes back from an instant already at an end of the range
(a start at the first instant, an end at the last) stays there, giving an empty interval instead of the error.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    for (const char* text : {"2026-01-01T00:00Z/2026-01-02T12:00Z", "2026-01-01/P1M",
                             "P1D/2026-01-02", "20260101T000000Z--20260102T000000Z",
                             "2026-02-01/2026-01-01", "P1D/P2D"}) {
        auto i = time::interval::parse(text);
        if (i) {
            println(*i);
        } else {
            println("{}: {} (byte {})", text, i.error().message(), i.error().offset());
        }
    }
}
```

Output:

```text
2026-01-01T00:00:00Z/2026-01-02T12:00:00Z
2026-01-01T00:00:00Z/2026-02-01T00:00:00Z
2026-01-01T00:00:00Z/2026-01-02T00:00:00Z
2026-01-01T00:00:00Z/2026-01-02T00:00:00Z
2026-02-01/2026-01-01: the end before the start (byte 11)
P1D/P2D: an interval has a time on at least one side of the solidus (byte 0)
```

## See also

- [(constructor)](interval.md): a literal text
- [to_string](to_string.md): the text written
- [sgcl::time::interval](README.md)
