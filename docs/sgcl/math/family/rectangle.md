[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::rectangle

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct rectangle;  // public x, y; is_empty() -> bool, right(), bottom(), contains(r) -> bool,
                       // intersects(r) -> bool, each const
}
```

The family of the rectangles along the axes, half-open: whatever has its corner in the public fields `x` and `y`,
its right and bottom edges, says whether it is empty, and answers whether it holds another of its class wholly and
whether the two share a point, and declares the family in one line. Its members are [rect](../rect.md), in floats,
and [int_rect](../int_rect.md), in whole pixels. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `const req::declares<math::family::rectangle> auto&` may call; each member is `const`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `x`, `y` | public fields | the left and the top edge | required | constant |
| `is_empty()` | `is_empty() const`, exactly `bool` | whether it covers nothing: a width or a height of zero or below | required | constant |
| `right()`, `bottom()` | `right() const`, `bottom() const`, of the class's own type | the edges past the last point: a `float` of a `rect`, an `int64_t` of an `int_rect`, so that no edge overflows | required | constant |
| `contains(r)` | `contains(r) const` of another of the class, exactly `bool` | whether `r` lies wholly inside; an empty one lies inside none, and none inside an empty one | required | constant |
| `intersects(r)` | `intersects(r) const` of another of the class, exactly `bool` | whether the two share a point; an empty one shares none | required | constant |

The contract asks for no `noexcept`; every member of the library declares each `noexcept`.

The width and the height, `contains` of a point, `intersection`, `united`, `translated`, `inflated` and
`from_points` are each class's own and outside the contract: they follow the numbers — an `int_rect` saturates and
wraps where a `rect` rounds.

## Implications

`rectangle` implies nothing and is implied by nothing. [size](../size.md) and [int_size](../int_size.md), an extent
without a place, are of no family.

## Provider

[mixin::rectangle\<D\>](../mixin/rectangle/README.md) gives a member [contains](../mixin/rectangle/contains.md) and
[intersects](../mixin/rectangle/intersects.md) of another of its class over the class's own `x`, `y`, `right`,
`bottom` and `is_empty`, inline, one expression for floats and for pixels. Every member derives it. It looks at no
family and declares nothing.

## Value

None. A rectangle is asked per value, and nothing in the library keeps a rectangle whose class it does not know.

## The form of a function

- A function over any rectangle takes the full class, `const req::declares<math::family::rectangle> auto& r`, and
  calls `r.contains(other)` and the other members: the class's own or its provider's run, a static call, and
  nothing is made at the call. Where two arguments are of one class, the parameter is named,
  `template<class R> requires req::declares<R, math::family::rectangle>`: an operand in braces is then of the
  other's class.
- A test checks membership with `static_assert(req::declares<T, math::family::rectangle>)`, and its negation for a
  type outside the family: [int_size](../int_size.md), a class of the program with the members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::rectangle>;`, its `x`, `y`, `is_empty`,
`right` and `bottom`, and `contains` and `intersects` of its own or from
[mixin::rectangle](../mixin/rectangle/README.md); every function of the form above takes it then.

## Satisfied by

- [rect](../rect.md), [int_rect](../int_rect.md);
- a class derived from one of them, which finds its line and meets the contract through its base;
- a class with the line and the seven members, with or without the provider.

Not by [size](../size.md) or [int_size](../int_size.md), nor by a class with the members and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// Any rectangle: whether a window covers an item, touches it, and where it ends
template<class R>
    requires req::declares<R, math::family::rectangle>
void report(const R& window, const R& item) {
    println("covers {}, touches {}, right edge {}", window.contains(item), window.intersects(item),
            window.right());
}

int main() {
    report(math::int_rect(0, 0, 800, 600), {700, 500, 200, 200});
    report(math::rect(0, 0, 1, 1), {0.25f, 0.25f, 0.5f, 0.5f});
    println("{} {}", req::declares<math::int_rect, math::family::rectangle>,
            req::declares<math::int_size, math::family::rectangle>);
}
```

Output:

```text
covers false, touches true, right edge 800
covers true, touches true, right edge 1
true false
```

## See also

- [The families of math](README.md)
- [mixin::rectangle](../mixin/rectangle/README.md): the provider, the two questions and the comparison
- [rect](../rect.md), [int_rect](../int_rect.md): the members
- [req::declares](../../core/req/declares.md)
