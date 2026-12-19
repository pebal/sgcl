[sgcl](../../README.md) › [core](../README.md) › [multiset](README.md)

# sgcl::multiset\<Key, Hash, KeyEqual\>::max_bucket_count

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
    multiset<int> s;
    println("{} {}", s.max_bucket_count(), s.max_bucket_count() == size_t(1) << 59);
}
```

Output:

```text
576460752303423488 true
```

## See also

- [bucket_count](bucket_count.md): the number of buckets
- [max_size](max_size.md): the largest number of elements
- [sgcl::multiset\<Key, Hash, KeyEqual\>](README.md)
