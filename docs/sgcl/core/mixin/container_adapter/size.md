[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [container_adapter](README.md)

# sgcl::mixin::container_adapter\<D\>::size

```cpp
typename D::size_type size() const noexcept(noexcept(c.size()));
```

Returns the number of elements: `c.size()`, the count of the container the [queue](../../queue/README.md), the
[stack](../../stack/README.md) or the [priority_queue](../../priority_queue/README.md) keeps its elements in, as the
adapter's `size_type`.

## Parameters

None.

## Return value

The number of elements.

## Complexity

Constant for the containers of the library.

## Exceptions

None for the containers of the library, whose `size` is noexcept; what the container's `size` throws otherwise.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    stack<int, list<int>> s;
    for (int i : range(5)) {
        s.push(i);
    }
    s.pop();
    println("{}", s.size());
}
```

Output:

```text
4
```

The count after a pop, and the next on top:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    priority_queue<string> words;
    for (string w : {"pear", "apple", "fig"}) {
        words.push(w);
    }
    words.pop();
    println("{} left, {} on top", words.size(), words.top());
}
```

Output:

```text
2 left, fig on top
```

## See also

- [empty](empty.md): checks whether the adapter is empty
- [sgcl::mixin::container_adapter\<D\>](README.md)
