[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::bidirectional\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct bidirectional;  // the elements are walked from the back too; implies enumerable<T>
}
```

A range whose elements are walked from the back as well as from the front: the iterator of `begin()` is
bidirectional, what `std::bidirectional_iterator_tag` says of it, so `--it`, the reverse iterators and
`last_index_of` cost no more than the walk forwards. The family is static: its operations are called per
element, on the library's classes and the program's, each through its own type ([the families](README.md)).

## Contract

What a function over `const req::declares<family::bidirectional<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin() const` | A bidirectional iterator to the first element, of the element type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |

The contract asks for no `noexcept`.

## Implications

It implies [enumerable](enumerable.md): a class that lists `family::bidirectional<T>` is an `enumerable<T>` too,
and is taken by a function over either. [random_access](random_access.md) implies it, and
[contiguous](contiguous.md) through `random_access`.

## Provider

[mixin::container_ops](../mixin/container_ops/README.md) chooses its path by the iterator, not by the
declaration: `last_index_of` walks from the back where the iterator is bidirectional, and `reverse` exists on a
class that declares [sequence](sequence.md) and whose iterator is. Neither allocates. Of the families it looks at
`sequence` alone; a member derives it for the shared code and keeps the line that declares the family.

## Value

None. The family is static: its operations are called per element, and nothing keeps a range of an erased type
past the call (DESIGN 786).

## The form of a function

A function takes the full class, `const req::declares<family::bidirectional<>> auto&`, or with its kind,
`family::bidirectional<int>`, and calls the contract's and the provider's methods by name; one that writes takes
`req::declares<family::bidirectional<>> auto&`, a sink or a coroutine takes it by value. A test checks membership
with `static_assert(req::declares<list<int>, family::bidirectional<int>>)` and its negation for a type outside,
`static_assert(!req::declares<forward_list<int>, family::bidirectional<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::bidirectional<int>>;` after its first
`public:`, a bidirectional `begin()` and its `end()`; deriving `mixin::container_ops<C, int>` gives it the
provider's questions as well. A type the program cannot change joins through one specialization of
`family_traits`, the one place that knows its spelling.

## Satisfied by

- `list`, `sorted_map`, `sorted_multimap`, `sorted_set`, `sorted_multiset` and [runes](../runes/README.md), the
  code points of a text, which declare it;
- every member of [random_access](random_access.md) and [contiguous](contiguous.md), which imply it: `vector`,
  `array`, `dynamic_array`, `inplace_vector`, `deque`, `flat_map`, `flat_set` and their multi forms, `slice`,
  `string` and the wide strings, `immutable::vector`, a `range` over bidirectional or better iterators,
  `range(n)`.

Not by `forward_list`, `immutable::list`, nor by the hash containers `map` and `set` and the ordered
`ordered_map` and `ordered_set`, whose iterators walk one way.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any range walked backwards: the contract gives a bidirectional begin()
void print_backwards(const req::declares<family::bidirectional<>> auto& r) {
    auto it = r.end();
    print("{}", *--it);
    while (it != r.begin()) {
        print(" {}", *--it);
    }
    println();
}

int main() {
    vector numbers = {1, 2, 3};
    list<string> words = {"a", "b"};
    sorted_set<int> keys = {5, 3, 4};
    print_backwards(numbers);
    print_backwards(words);
    print_backwards(keys);
    println("{} {}", req::declares<forward_list<int>, family::bidirectional<>>,
            req::declares<set<int>, family::bidirectional<>>);
    println("{} {}", req::declares<list<int>, family::enumerable<>>,
            req::declares<runes, family::bidirectional<char32_t>>);
}
```

Output:

```text
3 2 1
b a
5 4 3
false false
true true
```

## See also

- [The families](README.md)
- [mixin::container_ops](../mixin/container_ops/README.md): `last_index_of` from the back, `reverse`, which ask
  for a bidirectional iterator
- [enumerable](enumerable.md): what it implies; [random_access](random_access.md): what implies it
- [req::declares](../req/declares.md)
