[sgcl](../../README.md) › [txt](../README.md) › [fuzzy_pattern](README.md)

# sgcl::txt::fuzzy_pattern::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a pattern: `false` for a default-constructed one, `true` for one made by a
[constructor](fuzzy_pattern.md) of a pattern and for its copies, the empty pattern's too.

## Parameters

None.

## Return value

`true` when the handle holds a pattern.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::fuzzy_pattern p;
    println("{} {}", bool(p), bool(txt::fuzzy_pattern("")));
    try {
        println("{}", p.score("abc").has_value());
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }
    p = txt::fuzzy_pattern("ac");
    println("{} {}", bool(p), *p.score("abc"));
}
```

Output:

```text
false true
sgcl::txt::fuzzy_pattern: an operation on an empty handle (default-constructed)
true 49
```

## See also

- [(constructor)](fuzzy_pattern.md): a handle that holds none
- [sgcl::txt::fuzzy_pattern](README.md)
