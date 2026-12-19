[sgcl](../../README.md) › [office](../README.md) › [cell](README.md)

# sgcl::office::cell::cell

```cpp
cell() noexcept;
```

An empty cell at A1, of the 1900 date system. The cells of a sheet are made by its reading; the copy and the move are
the implicit ones.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    office::cell c;
    println("{} {} [{}]", c.type() == office::cell::kind::empty, c.row(), c.to_string());
}
```

Output:

```text
true 0 []
```

## See also

- [sgcl::office::cell](README.md)
