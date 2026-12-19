[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md)

# sgcl::math::mixin::vec\<D\>

```cpp
#include <sgcl/math/mixin/vec.h>   // or <sgcl/math.h>

namespace sgcl::math::mixin {
    template<class D>
    class vec;
}
```

`sgcl::math::mixin::vec<D>` is the provider of [family::vec](../../family/vec.md), the part of a vector of floats
that is the same in every dimension: [length_squared](length_squared.md), [length](length.md),
[distance](distance.md) and [normalized](normalized.md), written once over what the class gives itself, its `dot`,
the difference of two and the quotient by a float. [vec2](../../vec2.md), [vec3](../../vec3.md) and
[vec4](../../vec4.md) derive it, and so may a vector of the program. Each declares the family in its own `families`
line, and [the family's page](../../family/vec.md) says how a function takes any of them, as [lerp](../../lerp.md)
does; the provider declares nothing.

A flat CRTP base, as the [mixins of core](../../../core/mixin/README.md) are: no virtual method, no state. What stays
with the classes is what differs between the dimensions or is arithmetic: `dot`, `cross`, `xyz`, the components and
the operators.

## Rules

- **What the class gives**, by name: `dot(const D&)`, `a - b` of two and `a / k` by a float, each of its own class.
  The class declares [family::vec](../../family/vec.md) in its own line, with its public components `x`, `y` (`z`,
  `w`) and a constructor of them, which the family asks for and the provider does not read. The [Example](#example)
  is one, `velocity`, in full.
- **One class on both sides.** `distance` takes a vector of the class it is called on, and `normalized` returns
  one: `vec2(1, 0).distance(vec3())` does not compile, and a vector in braces, `v.distance({1, 2})`, is of `v`'s
  class.
- **An empty base.** The class keeps its size, its layout and its own copy. The provider's default constructor is
  public, its copy constructor and assignment protected: it is copied only with its class, never taken by value apart
  from it.
- **It compares only itself.** The provider holds nothing; its `==` and `<=>` are templates chosen only for two
  provider subobjects of one class, what the class's defaulted `==` and `<=>` ask of their base, and answer equal.
  So the classes' own `==` is their components', a class that defaults `<=>` beside the provider keeps it, a class
  derived from `vec2` compares as `vec2` does, and `vec2() == mixin::vec<vec2>()`, a member against the provider,
  does not compile, nor does `vec2 == vec3`.
- **The family is the module's.** [point](../../point.md) and [quaternion](../../quaternion.md) are not of it: a
  point is a place, not a quantity (it converts to and from `vec2` explicitly), and a quaternion is a rotation, whose
  `normalized` of zero is the identity, not zero.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a vector keeps its size and layout, the floats one after another (`vec3` twelve bytes), and stays
trivially copyable and of standard layout. The methods are inline in the header and call the class's own `dot`,
`-` and `/` directly, with no virtual call and no allocation; they compile to the code the classes' own bodies did.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The vector that derives the provider and names itself as the argument (`struct vec2 : public mixin::vec<vec2>`). It declares [family::vec](../../family/vec.md) in its own line and gives `dot(const D&)`, the difference of two and the quotient by a float. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Lengths

| Function | Description |
|---|---|
| [length_squared](length_squared.md) | the square of the length, no root |
| [length](length.md) | the Euclidean length |
| [distance](distance.md) | the length of the difference of two vectors |
| [normalized](normalized.md) | of length one in the same direction; a zero vector stays zero |

## Non-member functions

| Function | Description |
|---|---|
| `operator==`, `operator<=>` | of two provider subobjects of one class, equal: what a class's defaulted comparison asks of its base |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// A vector of the program: the line, the components, dot, - and /; the lengths from the provider,
// the order from its own defaulted <=>
struct velocity : math::mixin::vec<velocity> {
    using families = sgcl::families<math::family::vec>;

    float x = 0;
    float y = 0;

    velocity() = default;
    velocity(float x, float y) : x(x), y(y) {}

    float dot(const velocity& v) const { return x * v.x + y * v.y; }
    velocity operator-(const velocity& v) const { return {x - v.x, y - v.y}; }
    velocity operator/(float k) const { return {x / k, y / k}; }
    auto operator<=>(const velocity&) const = default;
};

int main() {
    velocity fast(30, 40);
    velocity v = fast / (fast.length() / 5);  // no longer than 5
    velocity unit = v.normalized();
    println("{} {} {} {} {}", v.x, v.y, unit.x, unit.y, v.distance(velocity(3, 0)));
    println("{} {}", velocity(1, 2) < velocity(1, 3), velocity(1, 2) == velocity(1, 2));
}
```

Output:

```text
3 4 0.6 0.8 4
true true
```

## See also

- [family::vec](../../family/vec.md): the contract, and what a function asks for to take any vector
- [vec2](../../vec2.md), [vec3](../../vec3.md), [vec4](../../vec4.md): the vectors that derive it
- [lerp](../../lerp.md): one form for every vector
- [req::declares](../../../core/req/declares.md): the concept that asks for a family
- [the mixins of math](../README.md)
