[sgcl](../../README.md) › [concurrent](../README.md) › [intern](README.md)

# sgcl::concurrent::intern\<T, Hash, KeyEqual\>::of

```cpp
handle of(const T& value) noexcept(std::is_nothrow_constructible_v<T, const T&>);    // (1)
template<class K> handle of(const K& value)                                          // (2)
    noexcept(std::is_nothrow_constructible_v<T, const K&>);
```

Returns the canonical object of `value`: the pool's when one is alive, or a new one made from the value and
entered. The name says what a value maps to: `get` would only read, and `of` enters.

1. Interns `value`.
2. Interns a value of another type, with no `T` built for the search: a `string_view` or a literal for a pool of
   strings. Takes part only when `Hash` and `KeyEqual` both have `is_transparent`.

For a pool of strings a `string` passed in enters the pool as it is when its value is new, a view becomes a string
first, and the empty string is handed back as it is, never entered.

## How it works

The value's hash is computed once, for the lookup and, when the value is new, for its entry, which keeps it. One walk
goes from the dummy node of the hash's bucket over the entries of that hash: each entry met is locked once, into the
handle `of` hands back, and the object it locked to is compared with `value`. The first live object equal to it is
the answer, with no second lock, no copy and nothing allocated, but for the bucket's dummy node when the bucket has
none yet; an entry whose object has died locks to nothing and is passed over. A known value costs its hash, the
walk and a comparison of the contents for each live entry of that hash; for a string, the hash and the comparison
of its characters, linear in its length.

When no live object equals the value, the insertion searches the bucket again and, finding the value absent, makes
its object (a `string` passed in is its own object), the weak cell of its entry and the entry's node, and links the
entry with the table's compare-exchange. When another thread's entry for the value got in first, found by the
insertion's search or by winning the compare-exchange, that thread's object is handed back, and an object made here,
if any, is left to the collector. When that entry's object has died before it could be locked, the next try enters
a new entry: with the object already made, or with a new one if none was made. A new value costs the lookup's walk,
the insertion's search and three allocations (the object, its weak cell and the node), plus a weak cell and a node
for each such retry.

A value the program does not hold between two calls may be collected in between, and the next `of` makes it again
then; [find](find.md) answers whether a value is known without making it.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to intern |

## Return value

The canonical object: a `tracked_ptr<const T>`, or the string itself for a pool of strings.

## Complexity

Constant on average: a search of the hash set, and for a new value the object made and the insertion, which searches
the bucket again. One insertion in as many as the pool has entries, or half its buckets in use when that is more
(16 at least), also runs a sweep, linear in the number of entries and the buckets in use.

## Exceptions

What the construction of `T` from `value` throws; none when it is noexcept.

If an exception is thrown, nothing is entered and the pool is as it was.

## Notes

Lock-free, and linearizable at the table's compare-exchange that links the entry: two threads interning the same new
value at once both get the object of the one whose entry won, the other object being garbage. The insertion that
brings the count of insertions since the last sweep to the threshold runs the sweep on its thread, unless another
thread's sweep is under way, in which case it goes on without waiting.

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

int main() {
    concurrent::intern<Point, PointHash> points;
    tracked_ptr<const Point> a = points.of({1, 2});
    tracked_ptr<const Point> b = points.of({1, 2});
    tracked_ptr<const Point> c = points.of({2, 1});
    println("{} {} {}", a == b, a == c, points.size());

    concurrent::intern<string> words;
    string mine = "gamma";
    string interned = words.of(mine);  // new: the string itself enters the pool
    println("{}", interned.object() == mine.object());
}
```

Output:

```text
true false 2
true
```

## See also

- [find](find.md): the canonical object when one is alive, never made
- [make](make.md): `of` on the default pool
- [sgcl::concurrent::intern\<T, Hash, KeyEqual\>](README.md)
