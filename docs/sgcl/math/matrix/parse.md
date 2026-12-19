[sgcl](../../README.md) › [math](../README.md) › [matrix](README.md)

# sgcl::math::matrix::parse

```cpp
static expected<matrix, parse_error> parse(string_view text) noexcept;
```

Reads a matrix from its text as [to_string](to_string.md) writes it: the rows in brackets inside brackets,
`"[[1, 2], [3, 4]]"`, the numbers between commas. A number is a decimal in a double's range with an optional `+` or
`-`, `inf`, `infinity` and `nan` included, as `std::from_chars` reads them; a hexadecimal number and a value past
the doubles or below their least subnormal (`1e400`, `1e-400`) are refused. Spaces, tabs and line breaks may stand
between any two tokens. `"[]"` is 0 × 0, `"[[]]"` 1 × 0. What `to_string` wrote reads back as the same matrix, bit
for bit, a NaN's sign included.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |

## Return value

The matrix, or the [parse_error](../parse_error/README.md) whose [offset](../parse_error/offset.md) is the byte where
the reading stopped and whose [message](../parse_error/message.md) says why:

- `"empty text"` at 0 for a text of nothing but spaces;
- `"a bracket or a comma wanted"` at the byte where one was wanted, and at the first byte of anything after the
  closing bracket;
- `"not a number of a double's range"` at the start of a number that does not read, or that is out of range;
- `"a row of another length than the first"` at the opening bracket of that row.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Notes

The elements are read into a vector that grows by doubling and is shrunk to fit at the end: a text holds at most a
number in every two bytes, so its matrix takes at most 4 bytes for each byte of text.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    for (const char* text : {"[[1, 2],\n [3, 4]]", "[[+1e-3, -inf, nan]]", "[]", "[[1, 2], [3]]",
                             "[[1, 0x10]]", "[[1 2]]"}) {
        auto m = math::matrix::parse(text);
        if (m) {
            println("{} x {}: {}", m->rows(), m->columns(), m->to_string());
        } else {
            println("{}", m.error().message());
        }
    }
}
```

Output:

```text
2 x 2: [[1, 2], [3, 4]]
1 x 3: [[0.001, -inf, nan]]
0 x 0: []
a row of another length than the first at byte 9
a bracket or a comma wanted at byte 6
a bracket or a comma wanted at byte 4
```

## See also

- [to_string](to_string.md): the text it reads
- [(constructor)](matrix.md) (5): a literal of the program
- [parse_error](../parse_error/README.md)
- [matrix](README.md)
