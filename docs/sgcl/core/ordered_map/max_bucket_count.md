[sgcl](../../README.md) › [core](../README.md) › [ordered_map](README.md)

# sgcl::ordered_map\<Key, T, Hash, KeyEqual\>::max_bucket_count

```cpp
size_type max_bucket_count() const noexcept;
```

Returns the most buckets the table makes, 2^59 (576 460 752 303 423 488): the largest power of two whose array
of 8-byte links fits in `PTRDIFF_MAX` bytes. It is below [max_size()](max_size.md), the largest number of
elements, which no array of links could match. [rehash](rehash.md) and [reserve](reserve.md) past it throw
`length_error`.

## Parameters

None.

## Return value

The most buckets the table makes, 2^59.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    ordered_map<int, int> m;
    println("{} {}", m.max_bucket_count(), m.max_bucket_count() == size_t(1) << 59);
}
```

Output:

```text
576460752303423488 true
```

## See also

- [bucket_count](bucket_count.md): the number of buckets
- [sgcl::ordered_map\<Key, T, Hash, KeyEqual\>](README.md)
