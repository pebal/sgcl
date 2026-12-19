[sgcl](../../README.md) › [core](../README.md) › [map](README.md)

# sgcl::map\<Key, T, Hash, KeyEqual\>::rehash

```cpp
void rehash(size_type count);
```

Sets the number of buckets to the smallest power of two not below `count` and not below what the elements need,
`size() / max_load_factor()`; it may shrink the table. `rehash(0)` on an empty map that has no buckets leaves it
without them.

The nodes are relinked into a new bucket array in the order of the chain, hashing nothing (the hash of each key
is cached in its node).

A `count` above [max_bucket_count()](max_bucket_count.md), 2^59, throws `length_error`, checked on entry with the
map unchanged, as a `vector`'s `reserve` past `max_size()` does. Within the limit, up to `max_bucket_count()`
itself, buckets the managed heap cannot give end the program as any refused managed allocation does
([collector](../collector/README.md#the-memory-limit)).

## Parameters

| Parameter | Description |
|---|---|
| `count` | the number of buckets wanted |

## Return value

None.

## Complexity

Linear in `size()` and the new `bucket_count()`.

## Exceptions

`length_error` when `count > max_bucket_count()`; the map is unchanged.

## Notes

A rehash invalidates no iterator, reference or pointer to an element: the elements stay in their nodes, and only
the links change. It changes the order of iteration, and invalidates the local iterators.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    map<int, string> m = {{1, "one"}, {2, "two"}};
    auto one = m.find(1);

    m.rehash(100);
    println("{} {}", m.bucket_count(), one->second);  // the iterator is still valid

    m.rehash(1);  // shrinks, but not below what the elements need
    println("{}", m.bucket_count());

    map<int, int> empty;
    empty.rehash(0);
    println("{}", empty.bucket_count());
}
```

Output:

```text
128 one
2
0
```

## See also

- [reserve](reserve.md): the buckets for a number of elements
- [max_load_factor](max_load_factor.md): the load factor the table grows at
- [sgcl::map\<Key, T, Hash, KeyEqual\>](README.md)
