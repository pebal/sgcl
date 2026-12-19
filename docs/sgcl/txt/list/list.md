[sgcl](../../README.md) › [txt](../README.md) › [list](README.md)

# sgcl::txt::list::list

```cpp
list() noexcept;                                                                     // (1)
list(std::initializer_list<value> items) noexcept;                                   // (2)
explicit list(const req::declares<family::elements<value>> auto& items) noexcept;    // (3)
template<class B, class E> requires req::declares<B, family::elements<value>>
explicit list(const expected<B, E>& items);                                          // (4)
explicit list(span<const value> items) noexcept;                                     // (5)
```

1. An empty list, written `[]`: `txt::list{}` as well.
2. A list of `items`, in order; a nested list or mapping is written in braces of its own, `txt::list{1, {2, 3}}`.
3. A list of the elements of a container that keeps them with their owner, for a list whose length is not known
   where the program is written: a [vector](../../core/vector/README.md), a
   [dynamic_array](../../core/dynamic_array/README.md), a [slice](../../core/slice/README.md), or a class of the
   program's that declares [family::elements\<value\>](../../core/family/elements.md). An empty one makes an empty
   list, written `[]`.
4. An [expected](../../core/expected/README.md) of such a container, passed whole (an `expected<vector<value>, E>`),
   taken as its value: copied as the container of (3) is, with no `*` at the call; without a value,
   `bad_expected_access<E>` with the error's message. Explicit, as (3) is.
5. A list of any other contiguous values, an array on the stack.

- (3–5) The values are copied into the list, so the container may change afterwards.

## Parameters

| Parameter | Description |
|---|---|
| `items` | the elements |

## Complexity

- (1) Constant: one allocation, the empty list's.
- (2–5) Linear in the number of elements.

## Exceptions

- (1–3), (5) None.
- (4) `bad_expected_access<E>` with the error's message when `items` holds no value.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    vector<txt::value> rows;
    for (int i : range(3)) {
        rows.push_back(i * i);
    }
    txt::value squares = txt::list(rows);
    rows.clear();
    txt::value nested = txt::list{1, {2, 3}};
    txt::value no_elements = txt::list{};
    txt::value empty = txt::list(vector<txt::value>());
    println("{} {} {} {}", squares, nested, no_elements, empty);
    return 0;
}
```

Output:

```text
[0, 1, 4] [1, [2, 3]] [] []
```

## See also

- [sgcl::txt::list](README.md)
