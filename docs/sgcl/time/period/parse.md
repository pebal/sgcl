[sgcl](../../README.md) › [time](../README.md) › [period](README.md)

# sgcl::time::period::parse

```cpp
static expected<period, error> parse(string_view text) noexcept;
```

Reads ISO 8601's text of a period (ISO 8601-1 5.5.2, the durations of XML Schema and of RFC 3339's appendix A):

    [+|-]P[nY][nM][nW][nD][T[nH][nM][nS]]

at least one field, in this order. A number may carry a sign of its own (`P-1Y2M`, as Java's `Period.parse` reads it),
and a sign before the `P` negates them all. A week is seven days (`P2W` is `P14D`). The last field of the time may
have a fraction after a point or a comma (`PT0,5S`, `PT1.5H`), taken exactly and truncated to the nanosecond; a
fraction anywhere else is an error, as a fraction of a year or a month has no length. Letters are read in either case.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, from a setting, a file, the network |

## Return value

The period, or an [error](../error/README.md) with a sentence and the byte the reading stopped on: a text that does not start with `P`, a field out of order or repeated, a letter that is not a field's, a field past 32 bits, a time past some 292 years.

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
    for (const char* text : {"P1Y2M10DT2H30M", "PT36H", "P2W", "-P1D", "PT0,5S", "P1D1Y", "P1.5Y"}) {
        auto p = time::period::parse(text);
        if (p) {
            println("{} -> {}", text, *p);
        } else {
            println("{}: {} (byte {})", text, p.error().message(), p.error().offset());
        }
    }
}
```

Output:

```text
P1Y2M10DT2H30M -> P1Y2M10DT2H30M
PT36H -> PT36H
P2W -> P14D
-P1D -> -P1D
PT0,5S -> PT0.5S
P1D1Y: the fields out of order (Y, M, W, D, then T) (byte 4)
P1.5Y: a fraction only on the last field of the time (byte 1)
```

## See also

- [(constructor)](period.md): a literal text
- [to_string](to_string.md): the text written
- [interval::parse](../interval/parse.md): a period beside an instant
- [sgcl::time::period](README.md)
