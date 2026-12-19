[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [document_ops](README.md)

# sgcl::encoding::mixin::document_ops\<D\>::empty

```cpp
bool empty() const noexcept
requires requires(const D& d) { d.size(); };
```

Whether the value has no elements and no members: `size() == 0`, the class's own [size](../../json/size.md). An
empty array or map is empty (an object of JSON, a table of TOML, a mapping of YAML, a map of CBOR, a dictionary of a
property list), and so is every value that is neither, an empty string or not. It takes part only for a class that
has `size()`: a [json::token](../../json-token/README.md) has none.

## Parameters

None.

## Return value

`true` when `size()` is 0.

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
    encoding::json doc = encoding::json::parse(R"([[], {}, [0], "text", null])").value();
    for (auto& v : doc.elements()) {
        println("{} {}", v.to_string(), v.empty());
    }
    println("{} {}", encoding::toml::parse("").value().empty(),
            encoding::plist::dictionary({{"a", 1}}).empty());
}
```

Output:

```text
[] true
{} true
[0] false
"text" true
null true
true false
```

## See also

- [json::size](../../json/size.md), [toml::size](../../toml/size.md), [yaml::size](../../yaml/size.md),
  [cbor::size](../../cbor/size.md), [plist::size](../../plist/size.md): the number of elements or members
- [sgcl::encoding::mixin::document_ops\<D\>](README.md)
