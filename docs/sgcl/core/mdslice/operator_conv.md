[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::operator mdslice\<const T, Rank\>

```cpp
operator mdslice<const T, Rank>() const noexcept;
```

The same view over `const T`: a function that only reads takes it.

## Parameters

None.

## Return value

The view of const elements.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3, 4, 5, 6};
    mdslice<int> m(v, {2, 3});
    auto sum = [](mdslice<const int> s) {
        int n = 0;
        for (size_t i = 0; i < s.extent(0); ++i) {
            for (size_t j = 0; j < s.extent(1); ++j) {
                n += s(i, j);
            }
        }
        return n;
    };
    println("{}", sum(m));
}
```

Output:

```text
21
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
