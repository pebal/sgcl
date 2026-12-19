[sgcl](../../README.md) › [concurrent](../README.md) › [map](README.md)

# sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>::bucket_count

```cpp
size_type bucket_count() const noexcept;
```

Returns the buckets in use, the number a key is hashed into now: a power of two, the floor at least, the array's
slots at most. They double once the elements outnumber them, a load factor of one: an insertion compares
[size](size.md) with them when it brings its stripe's count to a multiple of `bucket_count() / 128`, which is at
every insertion while they are fewer than 256 and every `bucket_count() / 8` insertions over all the stripes once
they are many; while they are fewer than the array's slots the count doubles alone, else the array doubles with it,
one thread at a time, another that finds a doubling under way going on with its own operation. They fall once the
elements fall below a quarter of them: an erasure compares [size](size.md) with a quarter of them when it brings its
stripe's count to a multiple of `bucket_count() / 128`, or of 16 when that is more, and lowers them to the largest
power of two at most four times the elements, never below the floor, the buckets the constructor was given (16 by
default) or the most [reserve](reserve.md) asked for.

## Parameters

None.

## Return value

The number of buckets in use.

## Complexity

Constant.

## Exceptions

None.

## Notes

Lock-free: the load of the array, made again while a doubling replaces it between the load's two reads, and the
load of its count. A doubling copies the slots of the old array into one twice as
long and publishes it with a compare-exchange; no node moves, and the slots of the new half are filled as their
buckets are first used. A lowering writes the count alone: the array keeps the slots of its peak, and the dummies of
the buckets given up are taken out of the list by the operations that pass them
([How it works](README.md#how-it-works)); a [clear](clear.md) lowers the count to the floor before its walk.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::map<int, int> numbers;
    println("{}", numbers.bucket_count());

    for (int i : range(16)) {
        numbers.try_emplace(i, i);
    }
    println("{}", numbers.bucket_count());

    numbers.try_emplace(16, 16);  // 17 elements in 16 buckets
    println("{}", numbers.bucket_count());

    for (int i : range(17, 1000)) {
        numbers.try_emplace(i, i);
    }
    numbers.clear();
    println("{} {}", numbers.size(), numbers.bucket_count());
}
```

Output:

```text
16
16
32
0 16
```

## See also

- [reserve](reserve.md): grows the array up front and sets its floor
- [size](size.md): the count the growth is decided by
- [sgcl::concurrent::map\<Key, T, Hash, KeyEqual\>](README.md)
