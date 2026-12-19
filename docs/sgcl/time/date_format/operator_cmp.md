[sgcl](../../README.md) › [time](../README.md) › [date_format](README.md)

# sgcl::time::operator==, operator!= (sgcl::time::date_format)

```cpp
friend bool operator==(const date_format& a, const date_format& b) noexcept;
```

Checks whether `a` and `b` are handles of the same format: copies of one handle, not two formats made apart, however
alike their locales and patterns. `a != b` is `!(a == b)`, rewritten by the compiler. Whether two formats write
alike is asked of their [pattern](pattern.md).

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one state; `false` otherwise.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    time::date_format f(txt::locale("pl"), time::style::detailed);
    time::date_format copy = f;
    time::date_format alike(txt::locale("pl"), time::style::detailed);
    println("{} {} {}", f == copy, f == alike, f.pattern() == alike.pattern());
}
```

Output:

```text
true false true
```

## See also

- [pattern](pattern.md)
- [sgcl::time::date_format](README.md)
