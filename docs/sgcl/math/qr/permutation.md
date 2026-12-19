[sgcl](../../README.md) › [math](../README.md) › [qr](README.md)

# sgcl::math::qr::permutation

```cpp
const vector<size_t>& permutation() const noexcept;
```

P as the columns of A: column i of A P is column `permutation()[i]` of A. 0, 1, … n − 1 without pivoting. The
unknowns of R's system are in this order; [solve](solve.md) puts them back.

## Parameters

None.

## Return value

The n indices.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::matrix a = {{1, 0, 5}, {0, 1, 5}, {0, 0, 5}};
    println("{}", math::qr(a).permutation());
    println("{}", math::qr(a, true).permutation());
}
```

Output:

```text
[0, 1, 2]
[2, 1, 0]
```

## See also

- [qr](README.md)
