[sgcl](../../README.md) › [core](../README.md) › [forward_list](README.md)

# sgcl::forward_list\<T\>::assign_range

```cpp
template<std::ranges::input_range R>
void assign_range(R&& r);
```

Replaces the elements with those of the range `r`, each made from what the range gives (C++23): the old elements
are assigned as far as both go, the rest of `r` added or the rest of the old ones removed. The elements of `r`
convert to `T`; `r` is not this forward_list. The end of `r` may be a sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r` and in the old size.

## Exceptions

- What the construction and the assignment of `T` from an element of `r` throw, and the iteration of `r`.

After a throw the container holds the elements assigned and added before it, each destroyed once.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    forward_list<int> c = {9, 9, 9};
    c.assign_range(views::iota(1, 6));
    println("{}", c);
    c.assign_range(vector<int>{7});
    println("{}", c);
}
```

Output:

```text
[1, 2, 3, 4, 5]
[7]
```

## See also

- [assign](assign.md): copies of a value, two iterators, a list
- [sgcl::forward_list\<T\>](README.md)
