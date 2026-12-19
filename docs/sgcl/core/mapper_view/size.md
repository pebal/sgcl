[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::size

```cpp
size_t size() const noexcept;
```

Returns the number of the view's named entries; the value form is not one of them. For the default view, the
fields `describe` gives; for the default view of a type described object by object (one without a default
constructor), 0: its fields are known only per object.

## Parameters

None.

## Return value

The number of named entries.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    double x = 0;
    double y = 0;

    void describe(field_list& f) {
        f.add("x", x);
        f.add("y", y);
    }
};

int main() {
    println("{}", mapper_view<point>().size());
    println("{}", mapper_view<point>({{"x", &point::x}}).size());
    println("{}", mapper_view<point>([](const point& p) { return p.x; }).size());
}
```

Output:

```text
2
1
0
```

## See also

- [name](name.md), [find](find.md): an entry by its index, by its name
- [sgcl::mapper_view](README.md)
