[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::immutable\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct immutable;  // a value that never changes, every change a new one; implies enumerable<T>
}
```

A value that never changes: no method writes an element in place, every change — `set`, `push_back`, `insert`,
`erase` — is a `const` method that returns a new container sharing the old one's structure, and a copy is one
word. A function that takes one may keep what it was given, hand it to another thread or compare it with a later
version, without a copy and without a lock, because nothing it holds will change under it. Not the same as not
being written: `slice<const T>` and `sorted_set` do not declare [sequence](sequence.md) either, but the object
under a `slice<const T>` may change behind it and a `sorted_set` has `insert`; what they do not say,
`family::immutable` says: the value is final. The family is static: its operations are called per element, on
the library's classes and the program's, each through its own type ([the families](README.md)).

## Contract

What a function over `const req::declares<family::immutable<>> auto&` may call:

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `begin()` | `It begin() const` | A forward iterator to the first element, of the element type `T` when the kind is given | Always | Constant |
| `end()` | `S end() const` | The sentinel of `begin()`'s iterator | Always | Constant |
| copy | `C(const C&)` | The class `C` is copy-constructible: a copy is the same value | Always | One word |

The contract asks for no `noexcept`. That no method writes is the promise the declaration makes; the contract
cannot ask it of a class.

## Implications

It implies [enumerable](enumerable.md). Nothing implies it.

## Provider

None. What its members share is the promise, which each class keeps itself; their walks and searches come from
[mixin::container_ops](../mixin/container_ops/README.md), through the families they declare beside it.

## Value

None. The family is static: its operations are called per element, and what a function keeps past the call is
the container itself, a copy of one word, not an erased one (DESIGN 786).

## The form of a function

A function takes the full class, `const req::declares<family::immutable<>> auto&`, or with its kind,
`family::immutable<int>`; one that keeps it names its type,
`template<class R> requires req::declares<R, family::immutable<>>`, and copies it, a sink or a coroutine takes it
by value. A test checks
membership with `static_assert(req::declares<immutable::vector<int>, family::immutable<int>>)` and its negation
for a type outside, `static_assert(!req::declares<vector<int>, family::immutable<>>)`.

## A class of the program

A class joins with the line `using families = sgcl::families<family::immutable<int>>;` after its first
`public:`, `begin()`, `end()` and a copy constructor, and keeps the promise itself. A type the program cannot
change joins through one specialization of `family_traits`, the one place that knows its spelling.

## Satisfied by

- the four containers of [immutable](../../immutable/README.md): `immutable::vector`, `immutable::list`,
  `immutable::map`, `immutable::set`.

Not by `slice<const T>` or `sorted_set`, which are merely not written through here, nor by any mutable
container.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

// Kept as it is: nothing can change the version handed over
template<req::declares<family::immutable<>> R>
void remember(vector<R>& history, const R& state) {
    history.push_back(state);
}

int main() {
    vector<immutable::vector<int>> history;
    immutable::vector<int> state;
    for (int i : range(3)) {
        state = state.push_back(i);
        remember(history, state);
    }
    println("{} versions, the first {}, the last {}", history.size(), history[0], history[2]);
    println("{} {}", req::declares<vector<int>, family::immutable<>>,
            req::declares<immutable::map<int, int>, family::immutable<>>);
}
```

Output:

```text
3 versions, the first [0], the last [0, 1, 2]
false true
```

## See also

- [The families](README.md)
- [enumerable](enumerable.md): what it implies
- [immutable](../../immutable/README.md): the module of the immutable containers, which declare it
- [req::declares](../req/declares.md)
