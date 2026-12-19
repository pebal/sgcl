[sgcl](../../README.md) › [encoding](../README.md) › [xpath](README.md)

# sgcl::encoding::xpath::xpath

```cpp
xpath() noexcept;                                                          // (1)
explicit xpath(const string& expression);                                  // (2)
xpath(const string& expression, const map<string, string>& namespaces);    // (3)
```

1. The expression `/`, the root.
2. The expression [parse](parse.md) compiles, without prefixes: for an expression the program itself writes.
3. The same with the prefixes of its names bound to namespaces.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `expression` | an expression of XPath 1.0 |
| `namespaces` | each prefix the expression uses and its namespace's URI |

## Complexity

Linear in the size of the expression.

## Exceptions

- (2–3) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` when the text is not an
  expression.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto doc = encoding::xml::parse("<r xmlns='urn:x'><a/><a/></r>").value();
    println(encoding::xpath("count(/r/a)").number_of(doc));
    println(encoding::xpath("count(/x:r/x:a)", map<string, string>{{"x", "urn:x"}}).number_of(doc));
}
```

Output:

```text
0
2
```

## See also

- [parse](parse.md)
- [sgcl::encoding::xpath](README.md)
