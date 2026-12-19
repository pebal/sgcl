[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::name

```cpp
string name(size_t i) const noexcept;
```

Returns the name of the entry `i`, in the view's order: the key a format writes it under. An index past the
entries gives an empty string.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the entry's index, from 0 |

## Return value

The entry's name, or an empty string.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct order {
    int64_t id = 0;
    string customer;
};

int main() {
    auto columns = mapper_view<order>({{"id", &order::id}, {"customer", &order::customer}});
    for (size_t i : range(columns.size())) {
        println("{}: {}", i, columns.name(i));
    }
    println("[{}]", columns.name(5));
}
```

Output:

```text
0: id
1: customer
[]
```

## See also

- [find](find.md): the index of a name
- [size](size.md)
- [sgcl::mapper_view](README.md)
