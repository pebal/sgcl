[sgcl](../../README.md) › [txt](../README.md) › [regex](README.md)

# sgcl::txt::regex::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the regex holds a pattern: `false` for a default-constructed regex, `true` for one made by a
[constructor](regex.md) or by [compile](compile.md) and for its copies.

## Parameters

None.

## Return value

`true` when the regex holds a pattern.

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
    txt::regex re;
    println("{}", bool(re));
    try {
        re.contains("abc");
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }
    re = txt::regex("b+");
    println("{} {}", bool(re), re.contains("abc"));
}
```

Output:

```text
false
sgcl::txt::regex: an operation on an empty handle (default-constructed)
true true
```

## See also

- [(constructor)](regex.md): a regex that holds none
- [sgcl::txt::regex](README.md)
