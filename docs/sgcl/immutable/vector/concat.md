[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::concat

```cpp
vector concat(const vector& other) const;
```

Returns this vector's elements followed by the elements of `other`; both are unchanged. The two tries are joined
as RRB trees join (L'orange's concatenation): this vector's tail is hung on its trie as a leaf, the right edge of
this trie and the left edge of `other`'s are walked down to the lower of the two heights and merged level by level
on the way back up, the children of the two nodes that meet at each level spread so that a node holds at most two
more than the fewest that would hold them. A node whose children stay where they were is linked as it is, not
copied: the result shares every subtree of both vectors but the two edges, and `other`'s tail is its tail.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the vector whose elements follow; `*this` itself is allowed |

## Return value

The joined vector, of `size() + other.size()` elements; this vector itself when `other` is empty, `other` when
this one is.

## Complexity

Logarithmic in the sizes: the nodes of the two edges, at most 64 children merged a level, and the elements of the
leaves that meet when the plan merges them (a leaf of 32 at most each).

## Exceptions

- `length_error` when the two hold more than [max_size](max_size.md) elements together, checked before anything is
  made.
- What the copy constructor of `T` throws (the leaves merged).

No vector is made then, and the two are as they were.

## Notes

A vector made by joins and cuts has relaxed branches, which carry the counts of their children: a read walks
them by those counts to the first regular subtree and by five bits a level from there. A vector built by
`push_back` and `set` alone keeps the regular trie and reads as it always did.

A join shares both vectors but for its two edges, so a vector joined with itself doubles at the cost of a few
nodes: 46 joins of a vector of one element make 2⁴⁶ elements on a few kilobytes, and the 47th would pass
[max_size](max_size.md), 2⁴⁷ − 1, the most a relaxed branch counts. That is where the check stands, not in memory.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> a = {1, 2, 3};
    immutable::vector<int> b = {4, 5};
    auto c = a.concat(b);
    println("{} {} {}", a, b, c);
    println("{}", c.concat(c));
}
```

Output:

```text
[1, 2, 3] [4, 5] [1, 2, 3, 4, 5]
[1, 2, 3, 4, 5, 1, 2, 3, 4, 5]
```

## See also

- [insert](insert.md): the elements of another vector at a position
- [take](take.md), [drop](drop.md): the vector cut
- [sgcl::immutable::vector\<T\>](README.md)
