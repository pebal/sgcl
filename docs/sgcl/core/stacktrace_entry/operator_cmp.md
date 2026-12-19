[sgcl](../../README.md) › [core](../README.md) › [stacktrace_entry](README.md)

# sgcl::operator==, operator\<=\> (sgcl::stacktrace_entry)

```cpp
friend constexpr bool operator==(const stacktrace_entry& a,                               // (1)
                                 const stacktrace_entry& b) noexcept;
friend constexpr std::strong_ordering operator<=>(const stacktrace_entry& a,              // (2)
                                                  const stacktrace_entry& b) noexcept;
```

1. Whether the entries are the same frame address.
2. Their order by address.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the entries |

## Return value

The comparison's result.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    stacktrace t = stacktrace::current(0, 1);
    println("{} {}", t[0] == t[0], t[0] == stacktrace_entry());
}
```

Output:

```text
true false
```

## See also

- [sgcl::stacktrace_entry](README.md)
