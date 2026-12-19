[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::transliterator

```cpp
transliterator() noexcept;                    // (1)
explicit transliterator(const string& id);    // (2)
```

1. The identity: [transform](transform.md) gives the text back; its ID is `Any-Null`.
2. The transform a literal of the program names: [find](find.md)'s value, or `bad_expected_access<transform_error>`
   with find's error (DESIGN 234). An ID read from outside the program is found.

## Parameters

| Parameter | Description |
|---|---|
| `id` | (2) the ID |

## Complexity

(1) Constant. (2) As [find](find.md).

## Exceptions

- (1) None.
- (2) `bad_expected_access<transform_error>` for an ID that names no transform.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::transliterator none;
    txt::transliterator greek("Greek-Latin");
    println("{} {}", none.transform("abc").value(), greek.transform("λόγος").value());
    return 0;
}
```

Output:

```text
abc lógos
```

## See also

- [find](find.md)
- [transliterator](README.md)
