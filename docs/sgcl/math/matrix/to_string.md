[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::to_string

```cpp
string to_string() const;
```

The matrix as text: the rows in brackets inside brackets, `"[[1, 2], [3, 4]]"`, numbers and rows separated by a comma
and a space. Each number is the shortest text that reads back as the same double (`std::to_chars`): `0.1`, `1e+300`,
`inf`, `-inf`, and a NaN `nan` or `-nan` by its sign. So [parse](parse.md) of it is the same matrix, bit for bit. A
0 × 0 matrix is `"[]"`, one of rows without columns `"[[]]"` and so on.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the elements.

## Exceptions

None.

## Notes

The text is written into one string sized at the start for the longest it can be (26 bytes a number and 4 a row),
with no copy after.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

#include <cmath>

using namespace sgcl;

int main() {
    math::matrix a = {{0.1, 1e300, -0.0}, {1.0 / 3, INFINITY, -std::nan("")}};
    string text = a.to_string();
    println("{}", text);
    auto back = math::matrix::parse(text);
    println("{}", back->to_string() == text);
    println("{} {}", math::matrix().to_string(), math::matrix(2, 0).to_string());
}
```

Output:

```text
[[0.1, 1e+300, -0], [0.3333333333333333, inf, -nan]]
true
[] [[], []]
```

## See also

- [parse](parse.md): the text read back
- [matrix](README.md)
