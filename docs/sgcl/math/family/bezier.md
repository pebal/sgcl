[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::bezier

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct bezier;  // at(t) -> point, derivative(t) -> point, split(t) -> pair<B, B>,
                    // bounds() -> rect, flatten() -> vector<point>, each const
}
```

The family of the Bézier curves of the plane: whatever gives its point and its derivative at a parameter from 0 to
1, splits into two curves of its class, has a tight bounding box and makes a polyline of itself, and declares the
family in one line. Its members are [quadratic_bezier](../quadratic_bezier.md), the `Q` of an SVG path, and
[cubic_bezier](../cubic_bezier.md), its `C`. The family is static: a function over it takes the full class and calls
its operations through its own type.

## Contract

What a function over `const req::declares<math::family::bezier> auto&` may call; each member is `const`, and `t` a
`float`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `at(t)` | `at(float) const`, exactly [point](../point.md) | the point at `t`: the start at 0, the end at 1 | required | linear in the degree |
| `derivative(t)` | `derivative(float) const`, exactly `point` | the derivative at `t`: the tangent's direction and the speed | required | linear in the degree |
| `split(t)` | `split(float) const`, exactly `pair<B, B>` of the class | the two halves at `t`, the first from the start to `at(t)` | required | linear in the degree |
| `bounds()` | `bounds() const`, exactly [rect](../rect.md) | the smallest rectangle holding the curve, from its ends and its extremes | required | constant |
| `flatten()` | `flatten() const`, exactly `vector<point>` | a polyline within the member's default tolerance, 0.25, from the start to the end | required | linear in the segments, which Wang's formula counts first |

The contract asks for no `noexcept`; every member of the library declares each `noexcept` but `flatten`, which
allocates its polyline.

`segments`, `length`, the form of `flatten` that appends to a path and takes a tolerance, and `to_cubic` of a
quadratic are each class's own and outside the contract. The control points are the class's fields, `p0` … `p2` or
`p0` … `p3`, as many as its degree asks.

## Implications

`bezier` implies nothing and is implied by nothing.

## Provider

None. Every body follows the degree of the curve, and the members share the shape of a call, not a body.

## Value

None. A curve is asked per point and per segment of a path, and nothing in the library keeps a curve whose degree it
does not know.

## The form of a function

- A function over any curve takes the full class, `const req::declares<math::family::bezier> auto& curve`, and calls
  `curve.at(t)` and the other members: the class's own runs, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, math::family::bezier>)`, and its negation for a type
  outside the family: [easing](../easing.md), whose `bezier` is CSS's timing function, a class of the program with the
  members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::bezier>;`, and the five members of the
contract's shape, `split` giving a pair of its own class; every function of the form above takes it then.

## Satisfied by

- [quadratic_bezier](../quadratic_bezier.md), [cubic_bezier](../cubic_bezier.md);
- a class with the line and the five members.

Not by [easing](../easing.md); nor by a class derived from a curve, whose halves are of the base's class; nor by a
class with the members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// Any curve: its middle, its bounds and its polyline
void describe(const req::declares<math::family::bezier> auto& curve) {
    math::point middle = curve.at(0.5f);
    math::rect box = curve.bounds();
    println("middle {} {}, {} by {}, {} points", middle.x, middle.y, box.width, box.height,
            curve.flatten().size());
}

int main() {
    describe(math::quadratic_bezier{{0, 0}, {50, 100}, {100, 0}});
    describe(math::cubic_bezier{.p0 = {0, 0}, .p1 = {0, 100}, .p2 = {100, 100}, .p3 = {100, 0}});
    println("{} {}", req::declares<math::cubic_bezier, math::family::bezier>,
            req::declares<math::easing, math::family::bezier>);
}
```

Output:

```text
middle 50 50, 100 by 50, 16 points
middle 50 75, 100 by 75, 22 points
true false
```

## See also

- [The families of math](README.md)
- [quadratic_bezier](../quadratic_bezier.md), [cubic_bezier](../cubic_bezier.md): the members
- [point](../point.md), [rect](../rect.md): what a curve is made of and its bounds
- [req::declares](../../core/req/declares.md)
