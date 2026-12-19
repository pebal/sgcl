[sgcl](../../README.md) › [core](../README.md) › [multiset](README.md)

# sgcl::multiset\<Key, Hash, KeyEqual\>::rehash

```cpp
void rehash(size_type count);
```

Sets the number of buckets to the smallest power of two that is not below `count` and not below
`size() / max_load_factor()`, and relinks the nodes into the new bucket array. The table may shrink as well as
grow. When that number is 0 (an empty multiset, `count` 0) or the bucket count already, nothing happens.

A `count` above [max_bucket_count()](max_bucket_count.md), 2^59, throws `length_error`, checked on entry with the
multiset unchanged, as a `vector`'s `reserve` past `max_size()` does. Within the limit, up to `max_bucket_count()`
itself, buckets the managed heap cannot give end the program as any refused managed allocation does
([collector](../collector/README.md#the-memory-limit)).

## Parameters

| Parameter | Description |
|---|---|
| `count` | the number of buckets wanted |

## Return value

None.

## Complexity

Linear in `size()` and the new bucket count.

## Exceptions

`length_error` when `count > max_bucket_count()`; the multiset is unchanged.

## Notes

A rehash relinks the nodes in the order of the chain, so the runs of equal elements stay together and in their
order. It hashes nothing, each node's hash being cached; it moves no element and invalidates no iterator, only
the local ones. The old bucket array is left to the collector.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    multiset<int> s;
    s.insert({1, 2, 2, 3});
    auto it = s.find(2);
    println("{}", s.bucket_count());

    s.rehash(100);
    println("{} {} {}", s.bucket_count(), it == s.find(2), s.count(2));

    s.rehash(0);  // as few as the four elements need
    println("{}", s.bucket_count());
}
```

Output:

```text
8
128 true 2
4
```

## See also

- [reserve](reserve.md): the buckets for a number of elements
- [bucket_count](bucket_count.md): the number of buckets
- [max_load_factor](max_load_factor.md): the load factor at which the table grows
- [sgcl::multiset\<Key, Hash, KeyEqual\>](README.md)
