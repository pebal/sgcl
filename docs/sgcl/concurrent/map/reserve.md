[sgcl](../../README.md) › [concurrent](../README.md) › [map](README.md)

# sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>::reserve

```cpp
void reserve(size_type count) noexcept;
```

Grows the bucket array to at least `count` slots, doubling it as the insertions would, and puts that many buckets in
use, so that `count` elements fit without a growth on the way: the array is grown now rather than by the
insertions. An array that has `count` slots already is not grown. The count is also the floor of the buckets in use
from then on: an erasure or a [clear](clear.md) never lowers them below `count`, rounded up to a power of two, and a
smaller `reserve` later leaves the floor where it is.

## Parameters

| Parameter | Description |
|---|---|
| `count` | the number of elements to make room for |

## Return value

None.

## Complexity

Linear in the slots of the array after the call when it grows, each doubling copying the slots; constant
otherwise.

## Exceptions

None.

## Notes

May run concurrently with anything. One thread doubles the array at a time: while another thread doubles it,
`reserve` tries again until the array has the slots asked for, so it may spin for the length of another thread's
doubling. The buckets of the new half get their dummy nodes on their first use, not here, and the buckets under the
floor stay in use, their dummies in the list: a map that is emptied and filled again keeps its buckets and their
dummies, and none of its erasures gives them up ([How it works](README.md#how-it-works)).

A `count` whose buckets the managed heap cannot give, up to `SIZE_MAX`, ends the program at the doubling it refuses,
as any refused managed allocation does ([collector](../../core/collector/README.md#the-memory-limit)).

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::map<int, int> ids;
    ids.reserve(100000);
    println("{}", ids.bucket_count());

    for (int i : range(100000)) {
        ids.try_emplace(i, i);
    }
    println("{} {}", ids.size(), ids.bucket_count());

    ids.reserve(10);
    println("{}", ids.bucket_count());

    ids.clear();
    println("{} {}", ids.size(), ids.bucket_count());
}
```

Output:

```text
131072
100000 131072
131072
0 131072
```

## See also

- [bucket_count](bucket_count.md): the buckets in use, and when they double or fall
- [(constructor)](map.md): a map with its buckets from the start
- [sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>](README.md)
