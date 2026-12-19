[sgcl](../../README.md) › [core](../README.md) › [function](README.md)

# sgcl::function\<R(Args...)\>::target

```cpp
template<class T> T* target() noexcept;                // (1)
template<class T> const T* target() const noexcept;    // (2)
```

A pointer to the callable held, when its type is `T` (compared by `typeid`, as [target_type](target_type.md) gives
it, and in a program linked with the shared library by the names of the types too: Notes); null when it is of
another type or the `function` is empty.

## Parameters

None.

## Return value

A pointer to the callable, into the `function` or into the node that holds it, or `nullptr`.

## Complexity

Constant. In a program linked with the shared library, a type that does not match calls into the library and compares
the names, linear in their length: about 4 ns where the static build takes under 1 ns.

## Exceptions

None.

## Notes

The pointer is valid while the `function` holds that callable: an assignment destroys it.

In a program linked with the shared library, the library and the program each have a `std::type_info` of a type of the
library, and a `function` records the one of the code that stored the callable: `target_type() == typeid(T)` written
in the program may be `false` for a callable the library stored as a `T`. `target` then compares the names of the
types and answers as in the static build, except for a name the comparison takes for one of internal linkage without
being one (an identifier ending in `L` before the length of the next, an enumerator as a template's argument): such a
type keeps the answer by address. A type of internal linkage (in an anonymous namespace, a class local to a `static`
function, a lambda outside an inline function, a GCC type local to its file) is never taken for another by its name:
it is compared as `==` compares it.
In a shared library built with a libc++ that does not define `_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION` (older
ones), the library compares no names of its own: `target` answers as `==` does, and may give `nullptr` for a
callable the library stored as a `T`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int twice(int x) {
    return x * 2;
}

int main() {
    function<int(int)> f = twice;
    auto p = f.target<int (*)(int)>();
    println("{} {}", p != nullptr, (*p)(4));
    println("{}", f.target<int (*)(long)>() == nullptr);
}
```

Output:

```text
true 8
true
```

## See also

- [target_type](target_type.md): the type of the callable
- [sgcl::function\<R(Args...)\>](README.md)
