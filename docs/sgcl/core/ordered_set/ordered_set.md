[sgcl](../../README.md) › [core](../README.md) › [ordered_set](README.md)

# sgcl::ordered_set\<Key, Hash, KeyEqual\>::ordered_set

```cpp
ordered_set()                                                                                  // (1)
    noexcept(std::is_nothrow_default_constructible_v<hasher> &&
             std::is_nothrow_default_constructible_v<key_equal>);
explicit ordered_set(size_type bucket_count, const hasher& hash = hasher(),                    // (2)
                     const key_equal& equal = key_equal())
    noexcept(std::is_nothrow_copy_constructible_v<hasher> &&
             std::is_nothrow_copy_constructible_v<key_equal>);
template<std::input_iterator InputIt>
ordered_set(InputIt first, InputIt last, size_type bucket_count = 0,                           // (3)
            const hasher& hash = hasher(), const key_equal& equal = key_equal());
ordered_set(std::initializer_list<value_type> ilist, size_type bucket_count = 0,               // (4)
            const hasher& hash = hasher(), const key_equal& equal = key_equal());
ordered_set(const ordered_set& other);                                                         // (5)
ordered_set(ordered_set&& other)                                                               // (6)
    noexcept(std::is_nothrow_move_constructible_v<hasher> &&
             std::is_nothrow_move_constructible_v<key_equal>);
template<std::ranges::input_range R>
ordered_set(from_range_t, R&& r, size_type bucket_count = 0, const hasher& hash = hasher(),    // (7)
            const key_equal& equal = key_equal());
```

Constructs a set from one of the sources below.

1. An empty set. Nothing is allocated: `bucket_count()` is 0.
2. An empty set with `bucket_count` buckets, rounded up to a power of two (0: no bucket array yet), and the
   given hash and equality.
3. The elements of the range `[first, last)`, in the order of the range: of equal elements the first is kept,
   in its place. Given a forward range, the table is sized for the distance first.
4. The elements of `ilist`, as (3).
5. A copy of `other`: its elements in its order, its bucket count and its `max_load_factor`.
6. Takes the table of `other` over, the order with it; `other` is empty after, with no bucket array.
7. The elements of the range `r`, as (3); the end of `r` may be a sentinel of another type than its iterator. Its one
   spelling is C++23's, `ordered_set(from_range, r, ...)`: a range given without the tag does not compile. Takes part
   when a `value_type` is made of the elements of `r`; a ordered_set is a range like another here, its elements
   copied. `r | ranges::to<ordered_set>()` builds a ordered_set by it.

- (3–4) An element of the type `Key` is hashed and looked up where it is and copied once, into its node; a
  duplicate copies nothing. An element of another type is converted to a `Key` first, once.

- (2–4) A `bucket_count` the managed heap cannot give, up to `SIZE_MAX`, ends the program as any refused managed
  allocation does ([collector](../collector/README.md#the-memory-limit)): a count past the largest array an address space
  holds is taken as that array, refused in the same way.

## Parameters

| Parameter | Description |
|---|---|
| `bucket_count` | the number of buckets to start with, rounded up to a power of two |
| `hash` | the hash function |
| `equal` | the equality of the elements |
| `first`, `last` | the range the elements are copied from |
| `r` | the range the elements are made from |
| `ilist` | the list the elements are copied from |
| `other` | the set the elements are copied or taken from |

## Complexity

- (1) Constant.
- (2) Linear in `bucket_count`: the bucket array.
- (3) Linear in the distance between `first` and `last` on average.
- (4) Linear in the size of `ilist` on average.
- (5) Linear in `other.size()`: no lookup, every node is linked as it is copied.
- (6) Constant.
- (7) As (3), over the elements of `r`.

## Exceptions

- (1), (2), (6) What the construction of `Hash` and `KeyEqual` throws (their default constructors, their copies,
  their moves); none when it is noexcept.
- (3–5) What the construction of an element, or the copy of `Hash` or `KeyEqual`, throws.

When an element's constructor throws, the elements built before it are destroyed and the exception propagates:
no set is constructed.

## Notes

A set made by (1), or by (2) with 0, has no bucket array and no sentinel until its first insertion (or a
[reserve](reserve.md), a [rehash](rehash.md)): its [end()](end.md) is null until then, and is not the `end()`
of the set once it holds an element.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    ordered_set<int> empty;
    ordered_set<int> sized(100);
    ordered_set primes = {5, 3, 2, 7, 3};

    vector<string> words = {"b", "a", "b"};
    ordered_set from_range(words.begin(), words.end());  // deduced: ordered_set<string>
    ordered_set copy = primes;
    ordered_set taken = std::move(primes);

    println("{} {} {}", empty.bucket_count(), sized.bucket_count(), from_range);
    println("{} {} {}", copy, taken, primes.size());
}
```

Output:

```text
0 128 {"b", "a"}
{5, 3, 2, 7} {5, 3, 2, 7} 0
```

## See also

- [operator=](operator_assign.md): replaces the contents of a set
- [reserve](reserve.md): the buckets for the elements to come
- [sgcl::ordered_set\<Key, Hash, KeyEqual\>](README.md)
