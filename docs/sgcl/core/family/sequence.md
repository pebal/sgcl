[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::sequence\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct sequence;  // the elements can be written in place; implies enumerable<T>
}
```

A range whose elements can be written in place: the non-const `begin()` gives a forward iterator through which
an element of the element type is assigned. The order of the elements is the program's, not the container's,
which is why the sorts of [mixin::container_ops](../mixin/container_ops/README.md) exist only on a class that
declares it. The family is static: its operations are called per element, on the library's classes and the
program's, each through its own type ([the families](README.md)).

## Contract

What a function over `req::declares<family::sequence<>> auto&` may call; the parameter is not `const`, since the
family's operations write:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin()` | A forward iterator to the first element, writable with the element type, of the type `T` when the kind is given | Always | Constant |
| `end()` | `S end()` | The sentinel of `begin()`'s iterator | Always | Constant |

The contract asks for no `noexcept`.

## Implications

It implies [enumerable](enumerable.md). Nothing implies it: a [random_access](random_access.md) range need not
be written, and a class that is both declares both.

## Provider

[mixin::container_ops](../mixin/container_ops/README.md) gives a member `fill` and `reverse` over the contract
alone, each a walk of the range, `reverse` only where the iterator is bidirectional, and the sorts where it is
random access; none allocates but `stable_sort`. `sequence` is the one family the provider looks at: without it
the writing operations do not exist. A member derives it for the shared code and keeps the line that declares the
family.

## Value

None. The family is static: its operations are called per element, and nothing keeps a range of an erased type
past the call (DESIGN 786).

## The form of a function

A function takes the full class without `const`, `req::declares<family::sequence<>> auto&`, or with its kind,
`family::sequence<int>`, and calls the contract's and the provider's methods by name; a sink or a coroutine takes
it by value. A test checks membership with `static_assert(req::declares<vector<int>, family::sequence<int>>)` and
its negation for a type outside, `static_assert(!req::declares<slice<const int>, family::sequence<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::sequence<int>>;` after its first `public:`,
a writable `begin()` and its `end()`; deriving `mixin::container_ops<C, int>` gives it `fill`, `reverse` and the
sorts where its iterator allows them. A type the program cannot change joins through one specialization of
`family_traits`, the one place that knows its spelling.

## Satisfied by

- the mutable sequences: `vector`, `array`, `dynamic_array`, `inplace_vector`, `deque`, `list`, `forward_list`;
- `slice<T>` of a non-const `T`; a `range` over iterators that write.

Not by `slice<const T>`, `range(n)`, the immutable containers, nor by the flat, hash, ordered and sorted
containers, whose order is their own.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <algorithm>

using namespace sgcl;

// Any range written in place: the parameter is not const, and the contract's begin() writes
void clamp_all(req::declares<family::sequence<>> auto& r, int low, int high) {
    for (auto& x : r) {
        x = std::clamp(x, low, high);
    }
}

int main() {
    vector numbers = {-5, 3, 12};
    clamp_all(numbers, 0, 10);
    deque<int> more = {20, 1};
    clamp_all(more, 0, 10);
    println("{} {}", numbers, more);
    println("{} {}", req::declares<sorted_set<int>, family::sequence<>>,
            req::declares<slice<const int>, family::sequence<>>);
    println("{}", req::declares<slice<int>, family::sequence<>>);
}
```

Output:

```text
[0, 3, 10] [10, 1]
false false
true
```

## See also

- [The families](README.md)
- [mixin::container_ops](../mixin/container_ops/README.md): the provider, the members it gives
- [enumerable](enumerable.md): what it implies; [ordered](ordered.md): the sorts, which ask for both
- [req::declares](../req/declares.md)
