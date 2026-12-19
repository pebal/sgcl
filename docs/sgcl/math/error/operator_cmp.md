[sgcl](../../README.md) › [math](../README.md) › [error](README.md)

# sgcl::math::operator==, operator!= (sgcl::math::error)

```cpp
friend bool operator==(const error& a, const error& b) noexcept;
```

Compares two errors whole: the same code and the same sentence. An error a program made of a code and the
library's of the same code differ, the library's sentence naming its function; where only the kind matters, compare
their [code](code.md)s. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors compared |

## Return value

`true` when the codes and the sentences are equal.

## Complexity

Linear in the length of the sentences.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 2}, {2, 4}};
    math::error first = math::lu(a).solve(vector<double>{1, 1}).error();
    math::error second = math::lu(a).solve(vector<double>{3, 4}).error();
    math::error mine(math::errc::singular);
    println("{} {} {}", first == second, first == mine, first.code() == mine.code());
}
```

Output:

```text
true false true
```

## See also

- [code](code.md)
- [sgcl::math::error](README.md)
