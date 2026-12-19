[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [comparable](README.md)

# sgcl::mixin::operator==, operator\<=\> (sgcl::mixin::comparable)

```cpp
friend bool operator==(const D& a, const D& b);     // (1)
friend auto operator<=>(const D& a, const D& b);    // (2)
```

Compare two values of `D` by their elements, what the operators are on every standard sequence and on the
sorted associative containers.

1. `true` when `a` and `b` hold as many elements, equal in the same order. Takes part only when the elements are
   `req::equatable`. `a != b` has no declaration of its own: the compiler rewrites it as `!(a == b)`.
2. Orders `a` against `b` lexicographically: the first pair of elements that are not equivalent decides, and
   when one value runs out first, the shorter is less. The elements are compared by their `<=>`, or, for elements
   that have only `<`, by a weak ordering built from it, as the standard containers do (synth-three-way: `a < b`
   less, `b < a` greater, neither equivalent); two `char`s as `unsigned char`. Takes part only when the elements
   are `req::comparable`. `a < b`, `a <= b`, `a > b` and `a >= b` have no declarations of their own: the compiler
   rewrites them through `<=>` (`a < b` as `(a <=> b) < 0`).

- (1–2) Each is a hidden friend of the base, a template of the class's own type deduced from both arguments and
  required to be `D` itself: an operator the class defines wins by overload resolution, and a class derived from
  `D` compares through neither ([the rules](README.md#rules)).

## How it works

(1) compares the sizes first where the class knows its size and its iterator is not random access (a `list`, a
`sorted_set`), so that two values of different sizes cost no element comparison; then, as on a random-access range,
where the algorithm reads the distance itself, element by element to the first difference. (2) makes one
three-way comparison per position, to the first pair that is not equivalent or the end of the shorter value.
Neither allocates.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values to compare |

## Return value

1. `true` when `a` and `b` have the same number of elements and each is equal to the one at its position in the
   other, `false` otherwise.
2. The ordering of `a` against `b`, in the category of the elements: `std::strong_ordering` for `int` and for
   `char`, `std::partial_ordering` for `double` (`unordered` when a NaN is met), `std::weak_ordering` for
   elements ordered by `<` alone, what a type of the program declares for its own ([the category
   table](README.md#rules)).

## Complexity

Linear in the size of the shorter value: at most one comparison of elements per position; (1) is constant when
the sizes differ and the container knows its size (a `vector`, a `deque`, a `list`; not a `forward_list`, which
is walked).

## Exceptions

What the comparison of the elements throws, their `==`, their `<=>` or their `<`.

## Notes

Neither operator is noexcept, even for elements whose comparison is, as the operators of the standard containers
are not: a value whose defaulted `==` compares a container of itself (a tree whose node holds a `vector` of nodes)
would need its own exception specification to compute this one's, and would not compile.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <cmath>
#include <compare>
#include <type_traits>

using namespace sgcl;

struct less_only {
    int v;
    bool operator<(less_only o) const { return v < o.v; }
};

struct point {
    int x, y;  // no ==, no <
};

int main() {
    vector a = {1, 2}, b = {1, 3};
    println("{} {} {}", a == b, a < b, (a <=> b) < 0);

    list<int> l = {1, 2}, m = {1, 2};
    println("{}", l == m);

    // the category is the element's: strong for int, partial for double, weak by < alone
    vector<double> x = {1.0, std::nan("")}, y = {1.0, 2.0};
    println("{} {} {}", std::is_same_v<decltype(a <=> b), std::strong_ordering>,
            (x <=> y) == std::partial_ordering::unordered,
            std::is_same_v<decltype(vector<less_only>{} <=> vector<less_only>{}), std::weak_ordering>);

    // a char as an unsigned char: 0x80 is above 0x7F on every platform
    vector<char> c = {'\x7f'}, d = {'\x80'};
    println("{} {}", c < d, std::is_same_v<decltype(c <=> d), std::strong_ordering>);

    // a vector of points has neither operator; the vector itself exists
    println("{} {}", req::equatable<vector<point>>, req::comparable<vector<point>>);
}
```

Output:

```text
false true true
true
true true true
true true
false false
```

## See also

- [req::equatable](../../req/equatable.md), [req::comparable](../../req/comparable.md): a value with `==`, a value
  with an order
- [sgcl::less](../../less/README.md): the order of a `char`
- [sgcl::mixin::comparable\<D, T\>](README.md)
