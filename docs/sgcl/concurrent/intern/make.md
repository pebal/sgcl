[sgcl](../../README.md) › [concurrent](../README.md) › [intern](README.md)

# sgcl::concurrent::intern\<T, Hash, KeyEqual\>::make

```cpp
static handle make(const T& value) noexcept(std::is_nothrow_constructible_v<T, const T&>);    // (1)
template<class K> static handle make(const K& value)                                          // (2)
    noexcept(std::is_nothrow_constructible_v<T, const K&>);
```

Returns the canonical object of `value` in the default pool of the type: `pool().of(value)`, Go's `unique.Make`.

1. Interns `value`.
2. Interns a value of another type, with no `T` built for the search: a `string_view` or a literal for strings.
   Takes part only when `Hash` and `KeyEqual` both have `is_transparent`.

## How it works

The default pool is made by the first call that reaches it, once for the program, and every call is
[of](of.md#how-it-works) on it: one walk of the value's hash, each entry of that hash locked once into the handle
handed back and its object compared, nothing allocated for a known value but a bucket's first dummy node; for a new
value its object (a `string` passed in is its own), its weak cell and its node made and the entry inserted.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to intern |

## Return value

The canonical object: a `tracked_ptr<const T>`, or the string itself for strings.

## Complexity

As [of](of.md): constant on average.

## Exceptions

What the construction of `T` from `value` throws; none when it is noexcept.

## Notes

Lock-free, as `of` is. Every thread that makes a value gets the one object, alive while anyone holds it: the values
the whole program shares need no pool of their own. One object for one value holds as the pool's
[Rules](README.md#rules) say: after a cycle found the object unreachable, its value made again is a new object, even
when a weak pointer of the program brought the old one back.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Point {
    int x, y;
    bool operator==(const Point&) const = default;
};

struct PointHash {
    size_t operator()(const Point& p) const noexcept {
        return size_t(p.x) * 1000003 + size_t(p.y);
    }
};

using Points = concurrent::intern<Point, PointHash>;

int main() {
    tracked_ptr<const Point> a = Points::make({1, 2});
    tracked_ptr<const Point> b = Points::pool().of({1, 2});
    println("{} {}", a == b, a->y);

    string host = concurrent::intern<string>::make("alpha.example");
    println("{}", host);
}
```

Output:

```text
true 2
alpha.example
```

## See also

- [of](of.md): the canonical object in a pool of one's own
- [pool](pool.md): the default pool
- [intern_string](../intern_string.md): `make` for strings, under a name that reads
- [sgcl::concurrent::intern\<T, Hash, KeyEqual\>](README.md)
