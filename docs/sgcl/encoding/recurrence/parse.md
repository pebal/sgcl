[sgcl](../../README.md) › [encoding](../README.md) › [recurrence](README.md)

# sgcl::encoding::recurrence::parse

```cpp
static expected<recurrence, error> parse(string_view text) noexcept;
```

A rule's text: parts `NAME=value` separated by `;`, in any order, names in any case, each once; `X-` parts passed
over. By the [rules](README.md#rules).

COUNT and INTERVAL take any number of digits, leading zeros among them (RFC 5545's `1*DIGIT`), up to the bounds of
their values: COUNT up to 9223372036854775807, the largest `int64_t`, INTERVAL up to 2147483647, the largest `int`.
INTERVAL is a positive integer, so `INTERVAL=0` is refused; `COUNT=0` is taken, as the grammar allows, and makes a
rule with no instance.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text, an RRULE's value |

## Return value

The rule, or the [error](../error/README.md) with its place: `syntax` for no FREQ, an unknown part, a part twice, a
value out of its range or no number, `INTERVAL=0`, a part the frequency forbids, COUNT with UNTIL, BYSETPOS alone;
`limit_exceeded` for a COUNT or an INTERVAL past its bound, at the value, the message naming the bound.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto rule = encoding::recurrence::parse("FREQ=YEARLY;BYMONTH=11;BYDAY=4TH").value();
    println("{} {}", rule.by_day()[0].ordinal, rule.to_string());
    encoding::recurrence wide("FREQ=DAILY;COUNT=0000000001;INTERVAL=2147483647");
    println("{} {}", *wide.count(), wide.interval());
    for (const char* bad : {"COUNT=3", "FREQ=WEEKLY;BYDAY=1MO", "FREQ=DAILY;COUNT=1;UNTIL=20300101",
                            "FREQ=DAILY;BYHOUR=24", "FREQ=DAILY;INTERVAL=0",
                            "FREQ=DAILY;COUNT=9223372036854775808"}) {
        println(encoding::recurrence::parse(bad).error().message());
    }
}
```

Output:

```text
4 FREQ=YEARLY;BYDAY=4TH;BYMONTH=11
1 2147483647
1:1: a rule without FREQ
1:1: a numbered BYDAY in a rule but MONTHLY and YEARLY, or with BYWEEKNO
1:1: a rule of both UNTIL and COUNT
1:19: a BYHOUR past 0 to 23
1:21: an INTERVAL that is no positive number
1:18: a COUNT past 9223372036854775807
```

## See also

- [to_string](to_string.md)
- [sgcl::encoding::recurrence](README.md)
