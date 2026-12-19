[sgcl](../../README.md) › [txt](../README.md) › [searcher](README.md)

# sgcl::txt::searcher::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the searcher holds a pattern: `false` for a default-constructed searcher, `true` for one made by a
[constructor](searcher.md) of a pattern and for its copies, an empty pattern's too.

## Parameters

None.

## Return value

`true` when the searcher holds a pattern.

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
    txt::searcher s;
    println("{}", bool(s));
    try {
        println("{}", s.count("abc"));
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }
    s = txt::searcher("b");
    println("{} {}", bool(s), s.count("abcb"));
}
```

Output:

```text
false
sgcl::txt::searcher: an operation on an empty handle (default-constructed)
true 2
```

## See also

- [(constructor)](searcher.md): a searcher that holds none
- [sgcl::txt::searcher](README.md)
