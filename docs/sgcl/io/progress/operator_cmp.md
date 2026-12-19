[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::operator==, operator!= (sgcl::io::progress)

```cpp
friend bool operator==(const progress& a, const progress& b) noexcept;
```

Checks whether `a` and `b` are handles of the same bar: copies of one another, sharing its counts. Two bars made apart
are not the same, whatever their counts. A hidden friend; `a != b` is rewritten to it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when `a` and `b` refer to the same bar.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress a(100);
    io::progress copy = a;
    io::progress b(100);
    copy.add(40);
    println("{} {} {}", a == copy, a != b, a.done());
}
```

Output:

```text
true true 40
```

## See also

- [sgcl::io::progress](README.md)
