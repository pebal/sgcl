[sgcl](../../README.md) › [math](../README.md) › mixin

# sgcl::math::mixin

```cpp
#include <sgcl/math/mixin/mat.h>         // namespace sgcl::math::mixin; or <sgcl/math.h>
#include <sgcl/math/mixin/rectangle.h>   // namespace sgcl::math::mixin; or <sgcl/math.h>
#include <sgcl/math/mixin/vec.h>         // namespace sgcl::math::mixin; or <sgcl/math.h>
```

The types of math that do one thing with one meaning form families ([the families of math](../family/README.md)):
the vectors, the small matrices, the rectangles and five more. A **mixin** of math is a **provider**: a base class
a member names itself as the argument of (`struct vec2 : public mixin::vec<vec2>`), which carries what the members
of a family share beside their own primitives, once — the lengths of a vector over its `dot`, `-` and `/`, the
identity and the floats of a matrix over its columns, the two questions one rectangle asks of another over its
edges. It is the pattern of the [mixins of core](../../core/mixin/README.md), of [io](../../io/mixin/README.md), of
[hash](../../hash/mixin/README.md) and of [crypto](../../crypto/mixin/README.md): a flat CRTP base, no virtual
method, no state.

A provider declares nothing: the class lists its family in its own line,
`using families = sgcl::families<family::vec>;`, and that line, with the contract, is what a function asks for
([req::declares](../../core/req/declares.md)). The other five families — the distributions, the Bézier curves, the
eigenproblems, the factorizations and the streaming statistics — have no provider: every body follows the member
(the formulas of a distribution, the degree of a curve, the results of a decomposition), and the members share the
shape of a call and not a body.

## The rules

- A provider is a base of the class it names, `D`, reaches the class through `self()`, a cast of itself to `D`, and
  calls `D`'s members by name: [vec](vec/README.md) the class's `dot`, `-` and `/`, [mat](mat/README.md) its
  `columns` and its default constructor, [rectangle](rectangle/README.md) its `x`, `y`, `right`, `bottom` and
  `is_empty`.
- **The class's own method wins.** A class whose own form is better hides the provider's with a member of the same
  name, as C++ hides a base's name; a class with a `contains` of its own, of a point, names the provider's beside it
  with `using rectangle::contains;`, so the two are one overload set.
- **The forms are inline over the class's own work** and compile to the code the class would write itself: a call
  through a provider is a static call, with no allocation.
- **An empty base.** A member keeps its size, its layout and its manners: a vector, a matrix and a rectangle stay
  trivially copyable and of standard layout (`vec3` twelve bytes, `mat4` sixty-four, `rect` sixteen).
- **Nothing taken by value.** The provider's default constructor is public and its copy constructor and assignment
  protected, so that a provider is never copied apart from its class.
- **It compares only itself.** The provider holds nothing, and its `==` and `<=>` are templates chosen only for two
  provider subobjects of one class, what the class's defaulted `==` and `<=>` ask of their base: equal. So the
  members' own `==` compares their numbers, a class of the program that defaults `<=>` beside the provider keeps
  it, a class derived from a member compares as the member does, and a member compared with a provider does not
  compile; nor does `vec2 == vec3`, `mat3 == mat4` or `rect == int_rect`.
- **One class at a time.** What a provider takes is of the class it is called on: `vec2(1, 0).distance(vec3())` and
  `rect().contains(int_rect())` do not compile.
- **The arithmetic is no family.** The operators of a value (`+`, `*` by a number) stay with each class; what a
  value can do with them is a structural requirement of values, as `req::equatable` is in core.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [mat](mat/README.md) | `sgcl/math/mixin/mat.h` | `identity`, `data` of a small matrix of floats, column-major, over its columns; the provider of [family::mat](../family/mat.md) |
| [rectangle](rectangle/README.md) | `sgcl/math/mixin/rectangle.h` | `contains` of a rectangle and `intersects`, over its edges; the provider of [family::rectangle](../family/rectangle.md) |
| [vec](vec/README.md) | `sgcl/math/mixin/vec.h` | `length_squared`, `length`, `distance`, `normalized` of a vector of floats, over its `dot`, `-` and `/`; the provider of [family::vec](../family/vec.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [mat3](../mat3.md), [mat4](../mat4.md) | mat | `identity`, `data` |
| [rect](../rect.md), [int_rect](../int_rect.md) | rectangle | `contains` of a rectangle, `intersects` |
| [vec2](../vec2.md), [vec3](../vec3.md), [vec4](../vec4.md) | vec | `length_squared`, `length`, `distance`, `normalized` |

## See also

- [the families of math](../family/README.md): the contracts, and what each class declares
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [sgcl::math](../README.md)
- `tests/math/families.cpp`: every member, the providers' form, the comparisons, the forms on a class of the test's
  own
