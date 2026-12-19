[sgcl](../../README.md) › [core](../README.md) › [mapper](README.md)

# sgcl::mapper\<T\>::writable

```cpp
bool writable(size_t i) const noexcept;
```

Returns whether the entry `i` has a setter: a format reading through the mapper sets it, [set](set.md) reaches it.
An entry a mapper kept of a view it extends without giving it a setter does not, and neither does an index past
the entries.

## Parameters

| Parameter | Description |
|---|---|
| `i` | the entry's index, from 0 |

## Return value

`true` when the entry can be written.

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

struct profile {
    int64_t id = 0;
    string bio;
};

int main() {
    auto shown = mapper_view<profile>({{"id", &profile::id}, {"bio", &profile::bio}});
    auto editable = mapper(shown, {{"bio", &profile::bio}});
    for (size_t i : range(editable.size())) {
        println("{} {}", editable.name(i), editable.writable(i));
    }
}
```

Output:

```text
id false
bio true
```

## See also

- [readable](../mapper_view/readable.md): whether an entry has a getter
- [sgcl::mapper](README.md)
