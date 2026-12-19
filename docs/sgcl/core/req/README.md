[sgcl](../../README.md) › [core](../README.md) › req

# sgcl::req

```cpp
#include <sgcl/core/req.h>   // namespace sgcl::req; or <sgcl/core.h>

namespace sgcl::req {
    template<class T, class F> concept declares;  // sgcl/core/family.h
    template<class T> concept equatable;
    template<class T> concept comparable;
    template<class H> concept handle;             // sgcl/core/atomic.h
}
```

The requirements (`namespace sgcl::req`) are the concepts of the library that are not families: what a parameter
of a library function asks of its argument, written in the abbreviated form so that it reads in the parameter as
the word says. One of them, [declares](declares.md), asks for a family:
`const req::declares<family::enumerable<>> auto& r` takes any range of the library,
`req::declares<family::sequence<>> auto& r` any range written in place ([the families](../family/README.md)). The others ask a value or a handle what it can do:
[equatable](equatable.md) for `==`, [comparable](comparable.md) for an order, [handle](handle.md) for a public
type of one tracked word. There are no requirements per family: a family's name stands in `req::declares`, and
its page is its tag's, in [the families](../family/README.md). No module but core has requirements of its own.

## The rules

- **A family is nominal.** `req::declares<T, F>` holds when `T` lists `F` in its `families` line (or in a
  specialization of `family_traits`), directly or by implication, and meets `F`'s contract. It does not ask
  whether `T` happens to have `begin()` and `end()`, so `std::vector<int>` is not
  `req::declares<std::vector<int>, family::enumerable<>>`, however much it iterates, and a function that takes
  `const req::declares<family::enumerable<>> auto&` refuses it in one line at the call. What lets a standard
  container in is the explicit adapter: [range(v.begin(), v.end())](../range/README.md), which declares by its
  iterator's category, or [slice(v)](../slice/README.md) for contiguous memory.
- **A requirement of a value is structural.** `req::equatable<T>` is "T has `==`"; `req::comparable<T>` "T has
  `<=>`, or `<` alone" — exactly what the standard containers ask of their elements (an `==` for `==`, a `<` for
  the synth-three-way `<=>`), no more: `std::equality_comparable` would also ask for a `!=` that a type with a
  converting `==` cannot always form. An `int`, a `std::pair`, a `std::string`, a class with `<=>` of its own all
  pass, and so does a container of the library whose elements do: deriving `mixin::comparable` does not make
  `vector<T>` equatable when `T` has no `==`, since the provider gives the operator only for elements that
  compare. Comparison is never a family.
- **A protocol is structural too.** `req::handle<H>` asks for the shape of a handle, one tracked word to the
  object inside it, over which `atomic<H>` and `atomic_ref<H>` are specialized; it is no family, since a handle
  shares no operations with another, only its shape.
- **A function's constraint names everything its body uses.** C++ does not check that a constrained template's
  body uses only what its constraints promise (Rust does). A body that calls `r.max()` is constrained by
  `req::declares<family::ordered<>>`, not by `req::declares<family::enumerable<>>`, so that the error, if any, is
  at the call and not inside; a body that sorts asks for `family::sequence<>` and `family::random_access<>`
  besides, as a conjunction.

## Requirements

| Requirement | Header | Description |
|---|---|---|
| [comparable](comparable.md) | `req.h` | A value with an order: `<=>`, or `<` alone |
| [declares](declares.md) | `family.h` | A member of a family: `T` lists `F`, directly or by implication, and meets its contract |
| [equatable](equatable.md) | `req.h` | A value with `==` |
| [handle](handle.md) | `atomic.h` | A public type of one tracked word to the object inside it |

## See also

- [The families](../family/README.md): the tags `declares` asks for, each with its contract and its provider
- [The mixins](../mixin/README.md), [range](../range/README.md), [slice](../slice/README.md)
- `tests/core/mixin.cpp`, `tests/core/families_errors.cpp`, `tests/containers/families.cpp`
