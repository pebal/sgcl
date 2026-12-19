[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::random_access\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct random_access;  // an element is reached by position in constant time; implies bidirectional<T>
}
```

A range whose elements are reached by position in constant time: the iterator of `begin()` is random access,
what `std::random_access_iterator_tag` says of it, so `it + n`, `it[n]` and `end() - begin()` are one step, and
the searches of a sorted range are O(log n). The family is static: its operations are called per element, on the
library's classes and the program's, each through its own type ([the families](README.md)).

## Contract

What a function over `const req::declares<family::random_access<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin() const` | A random-access iterator to the first element, of the element type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |
| `size()` | `size_t size() const` | The number of elements, convertible to `size_t` | Always | Constant |

The contract asks for no `noexcept`.

## Implications

It implies [bidirectional](bidirectional.md), and through it [enumerable](enumerable.md).
[contiguous](contiguous.md) implies it.

## Provider

[mixin::container_ops](../mixin/container_ops/README.md) takes its fast path where the iterator is random access:
the binary searches of a sorted range in O(log n) steps rather than O(n), and the sorts, which exist only there
and on a class that declares [sequence](sequence.md). The family has no code of its own; of the families the
provider looks at, `sequence` alone.

## Value

None. The family is static: its operations are called per element, and nothing keeps a range of an erased type
past the call (DESIGN 786).

## The form of a function

A function takes the full class, `const req::declares<family::random_access<>> auto&`, or with its kind,
`family::random_access<int>`, and calls the contract's and the provider's methods by name; one that writes takes
`req::declares<family::random_access<>> auto&`, a sink or a coroutine takes it by value. A test checks membership
with `static_assert(req::declares<deque<int>, family::random_access<int>>)` and its negation for a type outside,
`static_assert(!req::declares<list<int>, family::random_access<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::random_access<int>>;` after its first
`public:`, a random-access `begin()`, its `end()` and `size()`; deriving `mixin::container_ops<C, int>` gives it
the provider's questions and searches as well. A type the program cannot change joins through one specialization
of `family_traits`, the one place that knows its spelling.

## Satisfied by

- `deque`, `flat_map`, `flat_multimap`, `immutable::vector`, a `range` over random-access iterators,
  `range(n)`, which declare it;
- every member of [contiguous](contiguous.md), which implies it: `vector`, `array`, `dynamic_array`,
  `inplace_vector`, `flat_set`, `flat_multiset`, `slice`, `string` and the wide strings.

Not by `list`, `forward_list`, the maps and sets other than the flat ones, nor by `immutable::list`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// The middle element of any range reached by position: the contract gives it + n and size()
decltype(auto) middle(const req::declares<family::random_access<>> auto& r) {
    return r.begin()[r.size() / 2];
}

int main() {
    vector numbers = {1, 2, 3, 4, 5};
    deque<string> words = {"left", "centre", "right"};
    println("{} {} {}", middle(numbers), middle(words), middle(range(10)));
    println("{} {}", req::declares<list<int>, family::random_access<>>,
            req::declares<deque<int>, family::contiguous<>>);
}
```

Output:

```text
3 centre 5
false false
```

## See also

- [The families](README.md)
- [mixin::container_ops](../mixin/container_ops/README.md): the sorts and the searches, which take the fast path
  here
- [bidirectional](bidirectional.md): what it implies; [contiguous](contiguous.md): what implies it
- [req::declares](../req/declares.md)
