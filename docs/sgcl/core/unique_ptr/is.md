[sgcl](../../README.md) › [core](../README.md) › [unique_ptr](README.md)

# sgcl::unique_ptr\<T\>::is

```cpp
template<class U>
bool is() const noexcept;
```

Checks whether the owner holds an object created as a `U`: its [type](type.md) is `U`, for an owner that is not empty.
An exact match, not an "is derived from" test. An empty owner holds no object, so it is no `U` for any `U`, `T`
included, although its [type](type.md) is `typeid(T)`.

## Parameters

None.

## Return value

`true` when the owner is not empty and the object's type is `U`, `false` otherwise.

## Complexity

Constant. In a program linked with the shared library, a type that does not match calls into the library and compares
the names, linear in their length: about 4 ns where the static build takes under 1 ns.

## Exceptions

None.

## Notes

In a program linked with the shared library, the library and the program each have a `std::type_info` of a type of the
library, and an object records the one of the code that created it: `type() == typeid(U)` written in the program may
be `false` for an object the library created as a `U`. `is<U>()` then compares the names of the types and answers as
in the static build, except for a name the comparison takes for one of internal linkage without being one (an
identifier ending in `L` before the length of the next, an enumerator as a template's argument): such a type keeps the
answer by address. A type of internal linkage (in an anonymous namespace, a class local to a `static` function, a
lambda outside an inline function, a GCC type local to its file) is never taken for another by its name: it is
compared as `==` compares it.
In a shared library built with a libc++ that does not define `_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION` (older
ones), the library compares no names of its own: `is<U>()` answers as `==` does, and may be `false` for an object
the library created as a `U`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Shape {
    virtual ~Shape() = default;
};

struct Circle : Shape {
    double r = 1;
};

int main() {
    unique_ptr<Shape> shape = make_tracked<Circle>();
    println("{} {}", shape.is<Circle>(), shape.is<Shape>());
    shape.reset();
    println("{}", shape.is<Shape>());
}
```

Output:

```text
true false
false
```

## See also

- [type](type.md): the type the object was created with
- [as](as.md): moves the object into an owner of a given type
- [sgcl::unique_ptr\<T\>](README.md)
