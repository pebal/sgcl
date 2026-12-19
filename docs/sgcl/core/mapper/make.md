[sgcl](../../README.md) › [core](../README.md) › [mapper](README.md)

# sgcl::mapper\<T\>::make

```cpp
template<class V>
expected<T, mapper_error> make(string_view name, const V& value) const;    // (1)
template<class V>
expected<T, mapper_error> make(size_t index, const V& value) const;        // (2)
```

Returns a new `T`: made by its default constructor, then the entry set from `value` as [set](set.md) sets it. For a
scalar with representations, a value made from one of them: `length.make("in", 2.0)` is 144 points. A name is
found once with [find](../mapper_view/find.md) and the index used after.

1. The entry of a name, read as a [string_view](../aliases.md), which every text converts to; no string is made
   for the search.
2. The entry of an index.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name |
| `index` | the entry's index |
| `value` | the value given to the entry |

## Return value

The object, or the [mapper_error](../mapper_error/README.md) of the set.

## Complexity

The default constructor of `T`, and what [set](set.md) costs.

## Exceptions

What the default constructor of `T`, the setter or the copy of `V` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto length = mapper<double>({
        {"pt", [](double& v, double x) { v = x; }, [](double v) { return v; }},
        {"in", [](double& v, double x) { v = x * 72; }, [](double v) { return v / 72; }},
        {"pc", [](double& v, double x) { v = x * 12; }, [](double v) { return v / 12; }},
    });
    println("{}", length.make("in", 2.0).value());
    auto pc = length.find("pc");
    println("{}", length.make(*pc, 6.0).value());
    println("{}", length.get<double>(144.0, "in").value());
    println(length.make("mm", 1.0).error().message());
}
```

Output:

```text
144
72
2
mm: no such entry
```

## See also

- [set](set.md): an entry of an object there is
- [sgcl::mapper](README.md)
