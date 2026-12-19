[sgcl](../../README.md) › [core](../README.md) › [ordered_map](README.md)

# sgcl::ordered_map\<Key, T, Hash, KeyEqual\>::reserve

```cpp
void reserve(size_type count);
```

Makes room for `count` elements: `rehash(count / max_load_factor())`, rounded up, so that `count` elements are
inserted with no growth on the way. As [rehash](rehash.md), it may shrink the table, never below what the
elements there need, and it does not touch the order.

A `count` whose buckets would pass [max_bucket_count()](max_bucket_count.md), `count / max_load_factor()` above 2^59,
throws `length_error`, checked on entry with the map unchanged; it is decided in integers, as
`count > max_bucket_count() * max_load_factor()`, a product a `double` holds exactly (a power of two times a
`float`), so a count one past the limit is refused, never rounded down into it. Within the limit, buckets the managed
heap cannot give end the program as any refused managed allocation does
([collector](../collector/README.md#the-memory-limit)), as [rehash](rehash.md) of their number does.

## Parameters

| Parameter | Description |
|---|---|
| `count` | the number of elements the table is to hold |

## Return value

None.

## Complexity

Linear in `size()` and in the new number of buckets.

## Exceptions

`length_error` when the buckets for `count` elements would pass `max_bucket_count()`; the map is unchanged.

## Notes

On a map with no bucket array, `reserve` makes the array and the sentinel: its [end()](end.md) from then on is
the one the insertions keep. A rehash invalidates the local iterators, which hold the bucket's number and the
mask of the old array; the other iterators stay valid.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    ordered_map<int, int> m;
    m.reserve(1000);
    auto buckets = m.bucket_count();
    for (int i : range(1000)) {
        m.emplace(i, i);
    }
    println("{} {} {}", buckets, m.bucket_count(), m.load_factor() <= m.max_load_factor());
}
```

Output:

```text
1024 1024 true
```

## See also

- [rehash](rehash.md): sets the number of buckets
- [bucket_count](bucket_count.md): the number of buckets
- [sgcl::ordered_map\<Key, T, Hash, KeyEqual\>](README.md)
