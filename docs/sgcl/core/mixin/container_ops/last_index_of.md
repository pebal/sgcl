[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [container_ops](README.md)

# sgcl::mixin::container_ops\<D, T\>::last_index_of

```cpp
constexpr size_t last_index_of(const auto& value) const noexcept(/* see below */);
```

Finds the position of the last element equal to `value`. On a contiguous range (a `vector`, an `array`, a
`slice`, a `flat_set`) of more than 64 elements whose element type and `value` are both scalar (an arithmetic
type, an enumeration, a pointer: `vector<int>`, `vector<char>`, `vector<T*>`), the range is walked from the
back in blocks of 64: a block is first asked whether it holds an equal element (one pass the compiler
vectorizes, with no early exit); inside the first block from the back that does, its sub-blocks of 16 are
asked the same from the back, and the one that holds an equal element is walked backward to it, so the walk
ends at the last match. A contiguous range of at most 64 elements, and a contiguous range of class elements
or with a class `value` whatever its length (a `vector<string>` with a literal or a `string`, a vector of a
struct with `==`), is walked forward once, the last match kept: a class's `==` is a call that no pass
vectorizes, and inlined at the call a literal's compare folds into the walk. Where the iterator walks
backwards over memory that is not contiguous (a `list`, a `deque`, a `sorted_set`, the
[runes](../../runes/README.md) of a text), the range is walked from the back element by element and the walk
stops at the first element found; where it walks one way (a `forward_list`), the whole range is walked forward
and the last match is kept, so no bidirectional iterator is needed. Takes part only when the elements are
`req::equatable`; `value` may be of any type the elements compare with.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to look for |

## Return value

The position of the last element equal to `value`, `npos` when there is none.

## Complexity

Linear in the size of the range. On a contiguous range of scalar elements with a scalar `value`, one
vectorized pass over every block past the last match, at most two over its block and at most 16 comparisons
inside its sub-block: for a `vector<int>` of 65 elements about 0.75 of the forward walk's time with the value
at position 1, 0.52 in the middle and 0.33 at the back; of 1024 elements 0.38 with the value at the front,
0.2 in the middle and 0.035 at the back; for a `vector<int*>` of 1024 elements 0.065 with the value at the
back; a range of at most 64 elements costs the forward walk (a `vector<int*>` of 64 1.02, the walk and the
length test). On a contiguous range of class elements, or with a class `value`, one comparison per element,
the whole range walked forward: the forward walk's time whatever the position (a `vector<string>` of 70 with
a literal 1.00 with the value at the front, at the back and absent, with a `string` 1.00). On a range whose
iterator walks backwards over non-contiguous memory, one comparison per element from the back to the last
match: one comparison when the last element is the one, n when none is; on a forward range exactly one
comparison per element, the whole range walked.

## Exceptions

None when the `==` of an element with `value` is noexcept; otherwise what it throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector v = {5, 3, 9, 3};
    println("{} {}", v.index_of(3), v.last_index_of(3));

    forward_list<string> words = {"to", "be", "or", "not", "to", "be"};
    println("{}", words.last_index_of("to"));
    println("{}", words.last_index_of("is") == npos);
}
```

Output:

```text
1 3
4
true
```

## See also

- [index_of](index_of.md): the position of the first element equal to a value
- [contains](contains.md): checks whether an element is equal to a value
- [ranges::find_last](../../ranges/find_last.md): the last match of any forward range, as a `subrange`
- [sgcl::mixin::container_ops\<D, T\>](README.md)
