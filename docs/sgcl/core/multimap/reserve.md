[sgcl](../../README.md) › [core](../README.md) › [multimap](README.md)

# sgcl::multimap\<Key, T, Hash, KeyEqual\>::reserve

```cpp
void reserve(size_type count);
```

Sets the number of buckets for `count` elements, [rehash](rehash.md)`(count / max_load_factor())` rounded up:
the multimap then takes `count` elements without growing. As `rehash`, it may shrink a table larger than it needs.

A `count` whose buckets would pass [max_bucket_count()](max_bucket_count.md), `count / max_load_factor()` above 2^59,
throws `length_error`, checked on entry with the multimap unchanged; it is decided in integers, as
`count > max_bucket_count() * max_load_factor()`, a product a `double` holds exactly (a power of two times a
`float`), so a count one past the limit is refused, never rounded down into it. Within the limit, buckets the managed
heap cannot give end the program as any refused managed allocation does
([collector](../collector/README.md#the-memory-limit)), as [rehash](rehash.md) of their number does.

## Parameters

| Parameter | Description |
|---|---|
| `count` | the number of elements to make room for |

## Return value

None.

## Complexity

Linear in `size()` and the new `bucket_count()`.

## Exceptions

`length_error` when the buckets for `count` elements would pass `max_bucket_count()`; the multimap is unchanged.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    multimap<int, int> m;
    m.reserve(1000);
    auto buckets = m.bucket_count();
    for (int i : range(1000)) {
        m.emplace(i, i);
    }
    println("{} {}", buckets, m.bucket_count() == buckets);

    m.max_load_factor(0.5f);
    m.reserve(1000);
    println("{}", m.bucket_count());
}
```

Output:

```text
1024 true
2048
```

## See also

- [rehash](rehash.md): sets the number of buckets
- [max_load_factor](max_load_factor.md): the load factor the table grows at
- [sgcl::multimap\<Key, T, Hash, KeyEqual\>](README.md)
