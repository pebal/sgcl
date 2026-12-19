[sgcl](../README.md) › [math](README.md)

# sgcl::math::lerp

```cpp
float lerp(float a, float b, float t) noexcept;                  // (1)
double lerp(double a, double b, double t) noexcept;              // (2)
point lerp(const point& a, const point& b, float t) noexcept;    // (3)
template<class V> requires req::declares<V, family::vec>
V lerp(const V& a, const V& b, float t) noexcept;                // (4)
```

The value a fraction `t` of the way from `a` to `b`, `a + (b − a)·t`: `a` at 0, `b` at 1, the middle at 0.5, and past
the ends for `t` outside [0, 1].

- (1–2) The numbers by `std::lerp`, which promises what the plain formula does not: exactly `a` at `t = 0` and
  exactly `b` at `t = 1`, a result monotonic in `t`, and `a` again for every `t` when `a == b`.
- (3) Each coordinate of a [point](point.md) by (1).
- (4) Each component of a vector by (1), the result made of them: any member of
  [family::vec](family/vec.md) — [vec2](vec2.md), [vec3](vec3.md), [vec4](vec4.md), and a vector of the program
  with the family's line and its contract. `a` and `b` are of one class, and so is the result: `lerp` of a `vec2`
  and a `vec3` does not compile, and an operand in braces is of the other's class, `lerp(v, {0, 0}, 0.5f)`. A class
  the program derives from a vector inherits its line but not the contract, since its difference is of the base's
  class: `lerp(a, b, t)` of two of them does not compile, and `lerp<vec2>(a, b, t)` names the class they convert
  to. The results are those of (1) bit for bit, component by component.

A rotation is interpolated by [quaternion](quaternion.md)'s `slerp`, not by its numbers.

The header is `sgcl/math/interpolation.h`, brought by `sgcl/math.h`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the value at `t = 0` |
| `b` | the value at `t = 1` |
| `t` | how far from `a` to `b` |

## Return value

The value between, or beyond.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    println("{} {} {}", math::lerp(10.0f, 20.0f, 0.25f), math::lerp(10.0, 20.0, 1.5),
            math::lerp(0.1f, 0.7f, 1.0f));
    math::point p = math::lerp(math::point(0, 100), math::point(100, 0), 0.5f);
    println("{} {}", p.x, p.y);
    math::vec3 c = math::lerp(math::vec3(0, 0, 0), math::vec3(2, 4, 8), 0.25f);
    math::vec2 d = math::lerp(math::vec2(10, 10), {0, 0}, 0.5f);
    println("{} {} {}, {} {}", c.x, c.y, c.z, d.x, d.y);
}
```

Output:

```text
12.5 25 0.7
50 50
0.5 1 2, 5 5
```

## See also

- [inverse_lerp](inverse_lerp.md): the fraction of a value
- [smoothstep](smoothstep.md): an eased fraction
- [easing](easing.md): the timing functions of animations
- [family::vec](family/vec.md): the vectors, and the contract a vector of the program meets
- [README: math](README.md)
