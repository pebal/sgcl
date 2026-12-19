[sgcl](../../README.md) › [txt](../README.md) › [selector_error](README.md)

# sgcl::txt::operator==, operator!= (sgcl::txt::selector_error)

```cpp
friend bool operator==(const selector_error& a, const selector_error& b) noexcept;
```

Whether the two errors have the same sentence at the same byte. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors |

## Return value

`true` when the sentences and the offsets are the same.

## Complexity

Linear in the length of the sentences.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto a = txt::css_selector::parse("p::x");
    auto b = txt::css_selector::parse("p::y");
    println(a.error() == b.error());
}
```

Output:

```text
true
```

## See also

- [sgcl::txt::selector_error](README.md)
