[sgcl](../../README.md) › [immutable](../README.md) › [map](README.md)

# sgcl::immutable::map\<Key, T, Hash, KeyEqual\>::max_size

```cpp
constexpr size_type max_size() const noexcept;
```

Returns the largest number of elements a map may hold: the largest `ptrdiff_t` divided by the size of an entry of a
node of the trie, the form of `std`'s containers. It is never reached: a version shares its nodes with others, but
holds each of its elements in an entry of its own trie, so the memory of the machine ends long before it, and no
operation checks it. A [builder](../map-builder/README.md) has no `max_size`.

## Parameters

None.

## Return value

The largest number of elements.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<int, int> squares = {{2, 4}, {3, 9}};
    immutable::map<string, int> ages = {{"Ada", 36}};
    println("{} {}", squares.max_size(), ages.max_size());
}
```

Output:

```text
576460752303423487 384307168202282325
```

## See also

- [size](size.md): the number of elements
- [sgcl::immutable::map\<Key, T, Hash, KeyEqual\>](README.md)
