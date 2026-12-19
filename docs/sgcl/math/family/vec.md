[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::vec

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct vec;  // public x, y (z, w), V{x, y, …}; dot(v) -> float, v - v, v / k,
                 // length() -> float, normalized()
}
```

The family of the vectors of floats: whatever holds its components in the public fields `x` and `y`, and `z` and `w`
where it has them — the names of GLSL, Metal and glm —, is made of them, has the dot product, the difference of two
and the quotient by a number, its length and its direction, and declares the family in one line. Its members are
[vec2](../vec2.md), [vec3](../vec3.md) and [vec4](../vec4.md). It is what GLSL's `vec2`, `vec3` and `vec4` share,
asked for statically. The family is static: a function over it takes the full class and calls its operations through
its own type.

## Contract

What a function over `const req::declares<math::family::vec> auto&` may call; each member is `const`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `x`, `y` | public fields, converting to `float` | the first two components | required | constant |
| `z`, `w` | public fields, converting to `float` | the third and the fourth component; `w` only beside `z` | where the class has them | constant |
| `V{x, y}`, `V{x, y, z}`, `V{x, y, z, w}` | the class made of as many floats as it has components | the vector of these components, what [lerp](../lerp.md) builds its result with | required, in braces as written: an `explicit` constructor or an aggregate serves | constant |
| `dot(v)` | `dot(v) const` of the class, exactly `float` | the dot product | required | linear in the components |
| `a - b` | of two of the class, exactly the class | the difference | required | linear in the components |
| `a / k` | by a `float`, exactly the class | each component divided | required | linear in the components |
| `length()` | `length() const`, exactly `float` | the Euclidean length, the root of `dot` of itself | required | linear in the components |
| `normalized()` | `normalized() const`, exactly the class | of length one in the same direction; a zero vector stays zero | required | linear in the components |

The contract asks for no `noexcept`; every member of the library declares each `noexcept`.

The other operators — `+`, `*` by a number and componentwise, the compound assignments, `==` — and `cross`, `xyz`
are each class's own and outside the contract: the arithmetic of a value is what a structural requirement asks
for, not a family. So are [length_squared](../mixin/vec/length_squared.md) and [distance](../mixin/vec/distance.md),
which the provider gives beside `length` and `normalized`.

## Implications

`vec` implies nothing and is implied by nothing.

## Provider

[mixin::vec\<D\>](../mixin/vec/README.md) gives a member `length`, `normalized`, `length_squared` and `distance`
over the class's own `dot`, `-` and `/`, inline, each the code the class would write itself. Every member derives
it. It looks at no family and declares nothing.

## Value

None. A vector is asked a question per value, its normalized form in about a nanosecond, less than a call through a
table would cost, and nothing in the library keeps a vector whose class it does not know.

## The form of a function

- A function over any vector takes the full class, `const req::declares<math::family::vec> auto& v`, and calls
  `v.length()` and the other members: the class's own or its provider's run, a static call, inline where they are,
  and nothing is made at the call. Where the arguments and the result are of one class, the parameter is named,
  `template<class V> requires req::declares<V, math::family::vec> V f(const V& a, const V& b)`, as
  [lerp](../lerp.md) has it: an operand in braces is then of the other's class.
- A test checks membership with `static_assert(req::declares<T, math::family::vec>)`, and its negation for a type
  outside the family: [point](../point.md), [quaternion](../quaternion.md), a class of the program with the members
  and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::vec>;`, the public components and a
constructor of them, `explicit` or not, `dot`, `-` and `/`, and `length` and `normalized` of its own or from
[mixin::vec](../mixin/vec/README.md); [lerp](../lerp.md) takes it then, and builds its result in the form the
contract asks, `V{x, y}`. A class of three components made of two floats only does not meet the contract: `lerp`,
whose result is made of three, refuses it at the call.

## Satisfied by

- [vec2](../vec2.md), [vec3](../vec3.md), [vec4](../vec4.md);
- a class with the line, the components, their constructor and the five members, with or without the provider.

Not by [point](../point.md), a place rather than a quantity, which converts to and from `vec2` explicitly; nor by
[quaternion](../quaternion.md), a rotation, whose `normalized` of zero is the identity; nor by a class derived from a
vector, whose difference is of the base's class; nor by a class with the members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// Any vector: the cosine of the angle between two of one class
template<class V>
    requires req::declares<V, math::family::vec>
float cos_between(const V& a, const V& b) {
    return a.dot(b) / (a.length() * b.length());
}

// A vector of the program: the line, the components, dot, - and /; the lengths from the provider
struct velocity : math::mixin::vec<velocity> {
    using families = sgcl::families<math::family::vec>;

    float x = 0;
    float y = 0;

    velocity() = default;
    velocity(float x, float y) : x(x), y(y) {}

    float dot(const velocity& v) const { return x * v.x + y * v.y; }
    velocity operator-(const velocity& v) const { return {x - v.x, y - v.y}; }
    velocity operator/(float k) const { return {x / k, y / k}; }
};

int main() {
    println("{:.2f} {:.2f}", cos_between(math::vec2(3, 4), math::vec2(4, 3)),
            cos_between(math::vec3(1, 0, 0), math::vec3(0, 0, 2)));
    velocity v(3, 4);
    velocity half = math::lerp(v, velocity(0, 0), 0.5f);
    println("{} {:.2f} {} {}", v.length(), cos_between(v, velocity(4, 3)), half.x, half.y);
    println("{} {}", req::declares<velocity, math::family::vec>,
            req::declares<math::point, math::family::vec>);
}
```

Output:

```text
0.96 0.00
5 0.96 1.5 2
true false
```

## See also

- [The families of math](README.md)
- [mixin::vec](../mixin/vec/README.md): the provider, the lengths and the comparison
- [vec2](../vec2.md), [vec3](../vec3.md), [vec4](../vec4.md): the members
- [lerp](../lerp.md): one form over the family
- [req::declares](../../core/req/declares.md)
