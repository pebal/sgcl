[sgcl](../../../README.md) › [math](../../README.md) › [mixin](../README.md)

# sgcl::math::mixin::rectangle\<D\>

```cpp
#include <sgcl/math/mixin/rectangle.h>   // or <sgcl/math.h>

namespace sgcl::math::mixin {
    template<class D>
    class rectangle;
}
```

`sgcl::math::mixin::rectangle<D>` is the provider of [family::rectangle](../../family/rectangle.md), the two
questions asked of another rectangle of the same class, the same for floats and for pixels: [contains](contains.md)
and [intersects](intersects.md), over what the class gives itself, its corner and its edges. [rect](../../rect.md),
in floats, and [int_rect](../../int_rect.md), in whole pixels, derive it. Each declares the family in its own
`families` line, and [the family's page](../../family/rectangle.md) says how a function takes a `rect` and an
`int_rect` alike; the provider declares nothing.

A flat CRTP base, as the [mixins of core](../../../core/mixin/README.md) are: no virtual method, no state. The rest
follows the numbers — an `int_rect` saturates and wraps where a `rect` rounds — and stays with the classes: the
edges, `is_empty`, `contains` of a point, `intersection`, `united`, `translated`, `inflated`, `from_points`.

## Rules

- **What the class gives**, by name: `x`, `y`, `right()`, `bottom()` and `is_empty()`. The class declares
  [family::rectangle](../../family/rectangle.md) in its own line.
- **Half-open and empty**, as [rect](../../rect.md) says: a rectangle holds the points with `left <= x < right`
  and `top <= y < bottom`, and one with a width or a height of zero or below covers nothing, contains nothing and
  intersects nothing.
- **Beside the class's own.** The classes keep their `contains` of a point and name the provider's with
  `using rectangle::contains;`, so `r.contains(p)` and `r.contains(other)` are one overload set.
- **An empty base.** The class keeps its size, its layout and its own copy. The provider's default constructor is
  public, its copy constructor and assignment protected: it is copied only with its class, never taken by value apart
  from it.
- **It compares only itself.** The provider holds nothing; its `==` and `<=>` are templates chosen only for two
  provider subobjects of one class, what the class's defaulted `==` and `<=>` ask of their base, and answer equal.
  So the classes' own `==` is their four numbers', and a rectangle compared with the provider,
  `rect() == mixin::rectangle<rect>()`, does not compile, nor does `rect == int_rect`.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a rectangle keeps its size and layout (four numbers, sixteen bytes), and stays trivially copyable and
of standard layout. The methods are inline in the header and read the class's own edges — an `int_rect`'s right and
bottom in 64 bits, so no edge overflows — with no virtual call and no allocation; they compile to the code the
classes' own bodies did.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The rectangle that derives the provider and names itself as the argument (`struct rect : public mixin::rectangle<rect>`). It declares [family::rectangle](../../family/rectangle.md) in its own line and gives `x`, `y`, `right()`, `bottom()` and `is_empty()`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [contains](contains.md) | whether another rectangle lies wholly inside |
| [intersects](intersects.md) | whether two rectangles share a point |

## Non-member functions

| Function | Description |
|---|---|
| `operator==`, `operator<=>` | of two provider subobjects of one class, equal: what a class's defaulted comparison asks of its base |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// A rectangle of the program: cells of a grid, its edges; contains and
// intersects come from the provider over them
struct box : math::mixin::rectangle<box> {
    using families = sgcl::families<math::family::rectangle>;

    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    box(int x, int y, int width, int height) : x(x), y(y), width(width), height(height) {}

    bool is_empty() const { return width <= 0 || height <= 0; }
    int right() const { return x + width; }
    int bottom() const { return y + height; }
};

int main() {
    box view(0, 0, 100, 100);
    println("{} {} {}", view.contains(box(10, 10, 20, 20)), view.intersects(box(90, 90, 20, 20)),
            view.contains(box(90, 90, 20, 20)));
    println("{} {}", view.intersects(box(200, 0, 5, 5)), view.contains(box(10, 10, 0, 5)));
}
```

Output:

```text
true true false
false false
```

## See also

- [family::rectangle](../../family/rectangle.md): the contract, and what a function asks for to take any rectangle
- [rect](../../rect.md), [int_rect](../../int_rect.md): the rectangles that derive it
- [req::declares](../../../core/req/declares.md): the concept that asks for a family
- [the mixins of math](../README.md)
