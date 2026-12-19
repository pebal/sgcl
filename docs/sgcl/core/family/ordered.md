[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::ordered\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct ordered;  // the range has an order the program asks about; implies enumerable<T>
}
```

A range whose order is a property the program asks about and makes: whether it is sorted, the searches that
assume it is, the sorting that makes it so. The sorted and hash containers do not declare it: their order is the
container's own; the sorted ones answer `lower_bound` and `contains` by the key, the hash ones `contains` by the hash,
and have no searches of a sorted range at all. The family is static: its operations
are called per element, on the library's classes and the program's, each through its own type
([the families](README.md)).

## Contract

What a function over `const req::declares<family::ordered<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin() const` | A forward iterator to the first element, of the element type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |

The contract is the walk alone; whether the elements compare is asked by each operation, so a `vector<point>` of
a `point` without `<` is a member whose `is_sorted()` and `sort()` do not compile, in one line at the call. The
contract asks for no `noexcept`.

## Implications

It implies [enumerable](enumerable.md). Nothing implies it.

## Provider

[mixin::container_ops](../mixin/container_ops/README.md) gives a member `is_sorted`, `binary_search`,
`sorted_index_of`, `lower_bound` and `upper_bound` for elements that compare (`<=>` or `<`) or with a comparator
given, O(log n) comparisons on every member, in O(log n) steps where the iterator is random access and O(n) steps
otherwise, none allocating, the four searches not on a class that names a `hasher` (a hash container, whose walk
no program sorts); and `sort`, `sort_by` and `stable_sort` only on a class that declares
[sequence](sequence.md) and whose iterator is random access. Of the families it looks at, `sequence` alone. A
member derives it for the shared code and keeps the line that declares the family.

## Value

None. The family is static: its operations are called per element, and nothing keeps a range of an erased type
past the call (DESIGN 786).

## The form of a function

A function takes the full class, `const req::declares<family::ordered<>> auto&`, or with its kind,
`family::ordered<int>`, and calls the contract's and the provider's methods by name; one that sorts takes
`req::declares<family::ordered<>> auto&` and asks for [sequence](sequence.md) beside it,
`requires req::declares<R, family::ordered<>> && req::declares<R, family::sequence<>>`. A test checks membership
with `static_assert(req::declares<vector<int>, family::ordered<int>>)` and its negation for a type outside,
`static_assert(!req::declares<sorted_set<int>, family::ordered<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::ordered<int>>;` after its first `public:`,
`begin()` and `end()`; deriving `mixin::container_ops<C, int>` gives it the searches and, where it declares
`sequence` too, the sorts. A type the program cannot change joins through one specialization of `family_traits`,
the one place that knows its spelling.

## Satisfied by

- the sequences: `vector`, `array`, `dynamic_array`, `inplace_vector`, `deque`, `list`, `forward_list`;
- `slice`, `range`, `immutable::vector`, `immutable::list`;
- a class of the program's that lists it and gives `begin()` and `end()`.

Not by the flat, hash, ordered and sorted maps and sets (`sorted_set`, `flat_set`, `map`), which keep their own
order and answer by the key, nor by `runes`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    int x, y;
};

// Any ordered range of comparable elements: the provider's max() and is_sorted()
void describe(const req::declares<family::ordered<>> auto& r) {
    println("max {}, sorted {}", r.max(), r.is_sorted());
}

int main() {
    vector numbers = {3, 9, 4};
    describe(numbers);
    describe(numbers.as_slice(0, 1));
    println("{} {}", req::declares<sorted_set<int>, family::ordered<>>,
            req::declares<vector<point>, family::ordered<>>);
    // describe(vector<point>{});  // error: no max() and no is_sorted() for a point without <
}
```

Output:

```text
max 9, sorted false
max 3, sorted true
false true
```

## See also

- [The families](README.md)
- [mixin::container_ops](../mixin/container_ops/README.md): the provider, the members it gives
- [enumerable](enumerable.md): what it implies; [sequence](sequence.md), [random_access](random_access.md): what
  the sorts ask for besides
- [req::comparable](../req/comparable.md): the elements' order, which each operation asks for
- [req::declares](../req/declares.md)
