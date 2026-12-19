[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::size, elements, members

```cpp
size_t size() const noexcept;                    // (1)
slice<const plist> elements() const noexcept;    // (2)
slice<const member> members() const noexcept;    // (3)
```

1. The elements of an array or the members of a dictionary; 0 for the rest.
2. An array's elements in order; none for another kind.
3. A dictionary's members in order; none for another kind.

## Parameters

None.

## Return value

- (1) The count.
- (2–3) The elements, the members, each a [slice](../../core/slice/README.md) of the buffer they lie in, nothing
  copied: they live as long as any slice of them, after the value is gone.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto p = encoding::plist::array({1, 2, 3});
    int sum = 0;
    for (const auto& e : p.elements()) {
        sum += int(e.as_int(0));
    }
    println("{} {}", p.size(), sum);
}
```

Output:

```text
3 6
```

## See also

- [operator[], contains](operator_at.md)
- [sgcl::encoding::plist](README.md)
