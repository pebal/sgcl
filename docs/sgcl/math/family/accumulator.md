[sgcl](../../README.md) › [math](../README.md) › [family](README.md)

# sgcl::math::family::accumulator

```cpp
#include <sgcl/math/family.h>   // or <sgcl/math.h>

namespace sgcl::math::family {
    struct accumulator;  // merge(other) of the class, count() const -> uint64_t
}
```

The family of the statistics of numbers added one at a time: whatever takes in another of its class as if the
other's values had been added to it, says how many were added, and declares the family in one line. Its members are
[summary](../summary.md), the moments, [paired_summary](../paired_summary.md), the moments of pairs,
[t_digest](../t_digest.md), the quantiles in bounded memory, and [histogram](../histogram.md), counts over fixed
buckets. Each is a value, a copy a snapshot, so each thread keeps its own and a reader merges them. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<math::family::accumulator> auto&` may call: `merge` on an object it may change,
`count` on a `const` one.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `merge(other)` | `merge(const A&)` of the class | the other's values taken in, as if added one at a time; a histogram of other bounds is `invalid_argument` | required | the member's: constant for the two summaries, a pass over both for a t-digest, over the buckets for a histogram |
| `count()` | `count() const`, exactly `uint64_t` | how many values (or pairs) were added | required | constant |

The contract asks for no `noexcept`; every member of the library declares both `noexcept` but the `merge` of a
histogram, which refuses other bounds.

`add` is each class's own and outside the contract: a value of a `summary`, a `t_digest` and a `histogram`, a pair
of values of a `paired_summary`. So are the answers each gives (the mean, a quantile, a bucket's count).

## Implications

`accumulator` implies nothing and is implied by nothing.

## Provider

None. Each member keeps and merges its own state.

## Value

None. A statistic takes a value per observation, and nothing in the library keeps a statistic whose kind it does not
know.

## The form of a function

- A function that merges into a statistic takes the full class, `req::declares<math::family::accumulator> auto& a`,
  and calls `a.merge(other)`; one that only reads takes `const req::declares<math::family::accumulator> auto&`. The
  class's own member runs, a static call, and nothing is made at the call. Where two arguments are of one class, the
  parameter is named, `template<class A> requires req::declares<A, math::family::accumulator>`.
- A test checks membership with `static_assert(req::declares<T, math::family::accumulator>)`, and its negation for
  a type outside the family: a distribution ([normal](../normal.md)), a class of the program with `merge` and
  `count` and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<math::family::accumulator>;`, `merge` of its own class
and `count`; every function of the form above takes it then.

## Satisfied by

- [summary](../summary.md), [paired_summary](../paired_summary.md), [t_digest](../t_digest.md),
  [histogram](../histogram.md);
- a class derived from one of them, which finds its line;
- a class with the line, `merge` and `count`.

Not by a distribution, whose moments are of its parameters, nor by a class with `merge` and `count` and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

// Any statistic: a part of the work merged into the whole
template<class A>
    requires req::declares<A, math::family::accumulator>
void merge_into(A& whole, const A& part) {
    uint64_t before = whole.count();
    whole.merge(part);
    println("{} + {} = {}", before, part.count(), whole.count());
}

int main() {
    math::summary a, b;
    math::t_digest c, d;
    for (int i : {1, 2, 3}) {
        a.add(i);
        c.add(i);
    }
    for (int i : {4, 5}) {
        b.add(i);
        d.add(i);
    }
    merge_into(a, b);
    merge_into(c, d);
    println("{} {}", a.mean(), c.quantile(0.5));
    println("{} {}", req::declares<math::histogram, math::family::accumulator>,
            req::declares<math::normal, math::family::accumulator>);
}
```

Output:

```text
3 + 2 = 5
3 + 2 = 5
3 3
true false
```

## See also

- [The families of math](README.md)
- [summary](../summary.md), [paired_summary](../paired_summary.md), [t_digest](../t_digest.md),
  [histogram](../histogram.md): the members
- [mean](../mean.md), [median](../median.md), [quantile](../quantile.md): the statistics of a whole sequence
- [req::declares](../../core/req/declares.md)
