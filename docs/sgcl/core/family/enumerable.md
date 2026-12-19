[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::enumerable\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct enumerable;  // the elements are walked from begin() to end(); T the element type, or void
}
```

The family of the ranges of the library: the elements are walked from `begin()` to `end()`. Every container
that iterates declares it, directly or through a family that implies it: `vector`, `list`, the maps and the
sets, `slice`, `range`, `runes`, the immutable containers. It is the family every other family of a range builds
on, so a function over `family::enumerable<>` takes the members of all of them. The kind `T` is the element
type the iterator gives: `family::enumerable<char32_t>` is what `runes` declares, and `family::enumerable<>`
holds for every element type. The family is static: its operations are called per element, on the library's
classes and the program's, each through its own type ([the families](README.md)).

## Contract

What a function over `const req::declares<family::enumerable<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin() const` | An input iterator to the first element, of the element type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |

The contract asks for no `noexcept`: a member's `begin()` and `end()` are `noexcept` where they can be.

## Implications

It implies nothing. [bidirectional](bidirectional.md), [sequence](sequence.md), [ordered](ordered.md),
[lookup](lookup.md) and [immutable](immutable.md) imply it directly, [random_access](random_access.md) and
[contiguous](contiguous.md) through `bidirectional`: a member of any of them is an `enumerable` of the same kind.

## Provider

[mixin::container_ops](../mixin/container_ops/README.md) gives a member the questions asked of the elements over
`begin()` and `end()` alone — `contains`, `index_of`, `last_index_of`, `find_if`, `find_index`, `exists`, `all`,
`count_of`, `min`, `max`, `for_each` — each a walk of the range, linear in its length, allocating nothing, and the
ones that compare elements only for elements that compare. The questions look at no other family; a member
derives the provider for the shared code and keeps the line that declares the family.

## Value

None. The family is static: its operations are called per element, where an indirect call would cost more than
the work, and nothing keeps a range of an erased type past the call (DESIGN 786).

## The form of a function

A function takes the full class, `const req::declares<family::enumerable<>> auto&`, and calls the contract's and
the provider's methods by name; the class's own method is the one that runs. Asked by its kind,
`family::enumerable<int>`, the parameter takes a range of `int` alone. A function that writes to the range takes
`req::declares<family::enumerable<>> auto&`, a sink or a coroutine takes it by value, and where the type stands
twice the parameter is named, `template<class R> requires req::declares<R, family::enumerable<>>`. A test checks
membership with `static_assert(req::declares<vector<int>, family::enumerable<int>>)` and its negation for a type
outside, `static_assert(!req::declares<std::vector<int>, family::enumerable<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::enumerable<int>>;` after its first
`public:` and the two methods of the contract; deriving `mixin::container_ops<C, int>` gives it the provider's
questions as well. A type the program cannot change joins through one specialization,
`template<> struct sgcl::family_traits<Vendor> { using families = sgcl::families<family::enumerable<int>>; };`,
the one place that knows its spelling.

## Satisfied by

- every container of core that iterates: `vector`, `array`, `dynamic_array`, `inplace_vector`, `deque`,
  `list`, `forward_list`, the flat, hash, ordered and sorted maps and sets;
- [slice](../slice/README.md), [range](../range/README.md), [runes](../runes/README.md);
- [string](../string/README.md), through `contiguous<char>`: `family::enumerable<char>`;
- the four containers of [immutable](../../immutable/README.md), the ranges of [txt](../../txt/README.md);
- a class of the program's that lists it and gives `begin()` and `end()`.

Not by a `std` container, which declares nothing, nor by `string_view`, nor by the adapters (`queue`, `stack`,
`priority_queue`) and the weak containers, which do not iterate as a range of values. A `std` container enters
through an adapter: `range(v.begin(), v.end())`, or `slice(v)` for contiguous memory.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

// Any range of the library, through the family: the body uses what the
// contract and the provider give
size_t count_odd(const req::declares<family::enumerable<>> auto& r) {
    return r.count_of([](int x) { return x % 2 != 0; });
}

// The program's own range: the line declares, the provider gives count_of
class evens
: public mixin::container_ops<evens, int> {
public:
    using families = sgcl::families<family::enumerable<int>>;

    explicit evens(int n) : _n(n) {}
    counting_iterator<int> begin() const noexcept { return counting_iterator<int>(0); }
    counting_iterator<int> end() const noexcept { return counting_iterator<int>(_n); }

private:
    int _n;
};

int main() {
    vector numbers = {1, 2, 3};
    list<int> more = {5, 7};
    println("{} {} {} {}", count_odd(numbers), count_odd(more), count_odd(range(10)),
            count_odd(evens(4)));

    std::vector<int> plain = {1, 3};
    println("{} {}", req::declares<std::vector<int>, family::enumerable<>>,
            count_odd(range(plain.begin(), plain.end())));
    println("{} {}", req::declares<runes, family::enumerable<char32_t>>,
            req::declares<runes, family::enumerable<char>>);
}
```

Output:

```text
2 2 5 2
false 2
true false
```

## See also

- [The families](README.md)
- [mixin::container_ops](../mixin/container_ops/README.md): the provider, the members it gives
- [bidirectional](bidirectional.md), [sequence](sequence.md), [ordered](ordered.md), [lookup](lookup.md),
  [immutable](immutable.md): the families that imply it
- [req::declares](../req/declares.md)
