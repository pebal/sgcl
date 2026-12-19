[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::contiguous\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct contiguous;  // the elements lie in one block; implies random_access<T>
}
```

A range whose elements lie next to each other in memory: the iterator of `begin()` is contiguous, what
`std::contiguous_iterator_tag` says of it — a pointer, or as good as one — so the elements are an array,
`std::to_address(begin())` is a pointer to the first of them, and a function that takes a pointer and a count
takes them. The kind matters here more than elsewhere: `family::contiguous<char>` is a contiguous range of
`char`, what a `string_slice` declares and a `vector<int>` does not, and a function that wants characters
rather than elements of any type asks for it by its kind. The family is static: its operations are called per
element, on the library's classes and the program's, each through its own type ([the families](README.md)).

## Contract

What a function over `const req::declares<family::contiguous<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin() const` | A contiguous iterator to the first element, of the element type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |
| `size()` | `size_t size() const` | The number of elements, convertible to `size_t` | Always | Constant |

The contract asks for no `noexcept`.

## Implications

It implies [random_access](random_access.md), and through it [bidirectional](bidirectional.md) and
[enumerable](enumerable.md). Nothing implies it: `string` declares it of its characters beside
[text](text.md), which implies [bytes](bytes.md) alone.

## Provider

None. What a contiguous range shares is its memory, and a [slice](../slice/README.md) of it holds the block; the
provider of the families it implies, [mixin::container_ops](../mixin/container_ops/README.md), takes its fast
paths here because the iterator is random access, not because of this family.

## Value

None. The family is static: its operations are called per element, and nothing keeps a range of an erased type
past the call (DESIGN 786); what keeps contiguous elements past the call is a `slice` of them with its owner.

## The form of a function

A function takes the full class, `const req::declares<family::contiguous<int>> auto&` with the kind it reads, or
`family::contiguous<>` for any, and calls the contract's methods by name; one that writes takes
`req::declares<family::contiguous<int>> auto&`, a sink or a coroutine takes it by value. A function that only
reads contiguous memory may take `span<const T>` instead. A test checks membership with
`static_assert(req::declares<vector<int>, family::contiguous<int>>)` and its negation for a type outside,
`static_assert(!req::declares<deque<int>, family::contiguous<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::contiguous<int>>;` after its first
`public:`, a contiguous `begin()`, its `end()` and `size()`. A type the program cannot change joins through one
specialization of `family_traits`, the one place that knows its spelling.

## Satisfied by

- `vector`, `array`, `dynamic_array`, `inplace_vector`, `flat_set`, `flat_multiset`, `slice`, a `range` over
  pointers or other contiguous iterators; `string` and the wide strings, for their character type
  (`family::contiguous<char>`, `family::contiguous<char16_t>`).

Not by `deque`, whose elements lie in blocks, nor by `flat_map`, whose keys and values lie apart, nor by
`immutable::vector`, whose elements lie in a tree, nor by `range(n)`, which has no elements in memory at all.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <memory>

using namespace sgcl;

int sum_of(const int* values, size_t count) {  // a function of a C library
    int sum = 0;
    for (size_t i : range(count)) {
        sum += values[i];
    }
    return sum;
}

// Any contiguous range of int, by its kind: the contract gives one block and its size
int sum(const req::declares<family::contiguous<int>> auto& r) {
    return sum_of(std::to_address(r.begin()), r.size());
}

int main() {
    vector numbers = {1, 2, 3, 4};
    array<int, 3> fixed = {10, 20, 30};
    println("{} {} {}", sum(numbers), sum(fixed), sum(numbers.as_slice(2)));
    println("{} {}", req::declares<deque<int>, family::contiguous<>>,
            req::declares<vector<char>, family::contiguous<int>>);
}
```

Output:

```text
10 60 7
false false
```

## See also

- [The families](README.md)
- [random_access](random_access.md): what it implies
- [slice](../slice/README.md): a piece of a contiguous range, with its owner
- [req::declares](../req/declares.md)
