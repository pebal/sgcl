[sgcl](../../README.md) › [immutable](../README.md) › [set](README.md)

# sgcl::immutable::set\<Key, Hash, KeyEqual\>::max_size

```cpp
constexpr size_type max_size() const noexcept;
```

Returns the largest number of elements a set may hold: the largest `ptrdiff_t` divided by the size of an entry of a
node of the trie, the form of `std`'s containers. It is never reached: a version shares its nodes with others, but
holds each of its keys in an entry of its own trie, so the memory of the machine ends long before it, and no
operation checks it. A [builder](../set-builder/README.md) has no `max_size`.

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
    immutable::set<int> primes = {2, 3, 5, 7};
    println("{}", primes.max_size());
}
```

Output:

```text
576460752303423487
```

## See also

- [size](size.md): the number of elements
- [sgcl::immutable::set\<Key, Hash, KeyEqual\>](README.md)
