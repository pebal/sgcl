[sgcl](../../README.md) › [txt](../README.md) › [searcher](README.md)

# sgcl::txt::operator== (sgcl::txt::searcher)

```cpp
friend bool operator==(const searcher& a, const searcher& b) noexcept;
```

Whether two searchers share one prepared pattern: a copy and the searcher it was copied from are equal, two
searchers made of the same pattern are not. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the searchers compared |

## Return value

`true` when the two hold the same prepared pattern, or both none.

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
    txt::searcher a("kota");
    txt::searcher b = a;
    txt::searcher c("kota");
    println("{} {} {}", a == b, a == c, txt::searcher() == txt::searcher());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](searcher.md): prepares a pattern
- [sgcl::txt::searcher](README.md)
