[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::max_size

```cpp
constexpr size_type max_size() const noexcept;
```

Returns the largest number of elements a vector may hold: 2⁴⁷ − 1, 140737488355327, whatever `T` is. It is what
the count beside a child of a relaxed branch holds, 47 bits: a vector made by joins and cuts reads its positions
through those counts, so a vector past it would read the wrong elements.

Memory alone never reaches it, but sharing does: a vector joined with itself has twice the elements at the cost of
the two edges of the join, so a few dozen joins of a vector with itself reach 2⁴⁷ elements on a few kilobytes of
nodes. Every operation that adds elements checks its result against the bound once, before it builds the result,
and throws `length_error` past it: [push_back](push_back.md), [emplace_back](emplace_back.md),
[push_front](push_front.md), [insert](insert.md) and [concat](concat.md); [merge3](../merge3.md), which joins the
parts of three vectors, through `concat`. The vector they were called on is unchanged.

## Parameters

None.

## Return value

2⁴⁷ − 1.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {7};
    println("{}", v.max_size());

    int joins = 0;
    try {
        for (;;) {
            v = v.concat(v);  // twice the elements, the two halves one shared trie
            ++joins;
        }
    } catch (const length_error& e) {
        println("{} joins, {} elements, the last {}", joins, v.size(), v[v.size() - 1]);
        println("length error: {}", e.what());
    }
}
```

Output:

```text
140737488355327
46 joins, 70368744177664 elements, the last 7
length error: sgcl::immutable::vector: more than max_size() elements
```

## See also

- [size](size.md): the number of elements
- [concat](concat.md): two vectors joined
- [sgcl::immutable::vector\<T\>](README.md)
