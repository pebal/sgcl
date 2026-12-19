[sgcl](../../README.md) › [time](../README.md) › [interval](README.md)

# sgcl::time::operator==, operator!= (sgcl::time::interval)

```cpp
friend bool operator==(const interval& a, const interval& b) noexcept;
```

Whether the two intervals have the same start and the same end as instants, whatever zones they are seen in.
`!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the intervals |

## Return value

`true` when the starts are the same instant and so are the ends.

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
    time::interval utc("2026-01-01T00:00Z/PT1H");
    time::interval warsaw("2026-01-01T01:00+01:00/2026-01-01T02:00+01:00");
    println("{} {}", utc == warsaw, utc == time::interval("2026-01-01T00:00Z/PT2H"));
}
```

Output:

```text
true false
```

## See also

- [sgcl::time::interval](README.md)
