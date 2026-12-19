[sgcl](../../README.md) › [io](../README.md) › [follower](README.md)

# sgcl::io::operator==, operator!= (sgcl::io::follower)

```cpp
friend bool operator==(const follower& a, const follower& b) noexcept;
```

Checks whether `a` and `b` are handles of the same follower, made by one call of [follow](../follow.md). Two followers
of one path are not the same. A hidden friend; `a != b` is rewritten to it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when `a` and `b` refer to the same follower.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("app.log", "").value();
    io::follower a = io::follow("app.log").value();
    io::follower copy = a;
    io::follower b = io::follow("app.log").value();
    println("{} {}", a == copy, a != b);
    a.close();
    b.close();
}
```

Output:

```text
true true
```

## See also

- [sgcl::io::follower](README.md)
