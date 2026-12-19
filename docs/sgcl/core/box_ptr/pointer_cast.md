[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::static_pointer_cast, const_pointer_cast, dynamic_pointer_cast (sgcl::box_ptr)

```cpp
template<class T, class U>
box_ptr<T> static_pointer_cast(const box_ptr<U>& p) noexcept;     // (1)
template<class T, class U>
box_ptr<T> const_pointer_cast(const box_ptr<U>& p) noexcept;      // (2)
template<class T, class U>
box_ptr<T> dynamic_pointer_cast(const box_ptr<U>& p) noexcept;    // (3)
```

The casts of `std::shared_ptr` and of [tracked_ptr](../tracked_ptr/pointer_cast.md): a `box_ptr<T>` to the result of
the cast of the pointer.

1. `static_cast`.
2. `const_cast`.
3. `dynamic_cast`; null when it fails.

The result addresses a base or a derived subobject of the same object, an alias that keeps the whole object and
lives as long as the alias does. It decides its form where it is constructed, as every `box_ptr` does: a traced word
on a stack or in a managed object, a cell in unmanaged memory.

## Parameters

| Parameter | Description |
|---|---|
| `p` | the pointer to cast |

## Return value

The pointer cast to `T`; (3) null when the object is not a `T`.

## Complexity

Constant; in unmanaged memory a cell for the result; (3) what the `dynamic_cast` costs.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

struct Shape {
    virtual ~Shape() = default;
};

struct Circle : Shape {
    double r = 1;
};

struct Square : Shape {
    double a = 1;
};

int main() {
    std::vector<box_ptr<const Shape>> shapes;  // unmanaged memory: a cell each
    shapes.push_back(make_tracked<Circle>());
    box_ptr circle = dynamic_pointer_cast<const Circle>(shapes[0]);
    box_ptr square = dynamic_pointer_cast<const Square>(shapes[0]);
    box_ptr mutable_shape = const_pointer_cast<Shape>(shapes[0]);
    box_ptr known = static_pointer_cast<Circle>(mutable_shape);
    known->r = 3;
    println("{} {} {}", circle->r, square == nullptr, known == shapes[0]);
}
```

Output:

```text
3 true true
```

## See also

- [as](as.md): the pointer to the whole object as the type it was created with
- [is](is.md): checks the type the object was created with
- [sgcl::box_ptr\<T\>](README.md)
