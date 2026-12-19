[sgcl](../../README.md) › [core](../README.md) › [any](README.md)

# sgcl::any_cast

```cpp
#include <sgcl/core/any.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T, class U = std::remove_cvref_t<T>>
    requires std::is_constructible_v<T, const U&>
    T any_cast(const any& a);                                      // (1)
    template<class T, class U = std::remove_cvref_t<T>>
    requires std::is_constructible_v<T, U&>
    T any_cast(any& a);                                            // (2)
    template<class T, class U = std::remove_cvref_t<T>>
    requires std::is_constructible_v<T, U>
    T any_cast(any&& a);                                           // (3)
    template<class T> const T* any_cast(const any* a) noexcept;    // (4)
    template<class T> T* any_cast(any* a) noexcept;                // (5)
}
```

The value of an `any` as the type it holds, compared by `typeid` as `std::any_cast` compares it, and in a program
linked with the shared library by the names of the types too (Notes).

- (1–3) `U` is `T` without its reference and `const`: when `a` holds a `U`, the value as a `T` — a copy for a `T`
  that is not a reference, a reference into the `any` (or into its node) for `U&` or `const U&`, the value moved
  out for `U&&` and for a `U` from (3). Otherwise `bad_any_cast`.
- (4–5) A pointer to the value when `a` is not null and holds a `T`, null otherwise. `T` may not be `void`.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the `any`, or a pointer to it |

## Return value

- (1–3) The value as a `T`.
- (4–5) A pointer to the value, or `nullptr`.

## Complexity

Constant: a comparison of the types, and the copy or the move of the value for a `T` that is not a reference.

In a program linked with the shared library, a type that does not match calls into the library and compares the names,
linear in their length: about 4 ns where the static build takes under 1 ns.

## Exceptions

- (1–3) `bad_any_cast` when `a` holds no `U`, and what the copy or the move constructor of `U` throws.
- (4–5) None.

## Notes

A reference from (1–2) and a pointer from (4–5) into a value in a node are valid while the `any` holds that value:
an assignment, an `emplace` or a `reset` destroys it, as `std::any` destroys its own.

`bad_any_cast` is `std::bad_any_cast`: `catch (const std::bad_any_cast&)` catches it.

In a program linked with the shared library, the library and the program each have a `std::type_info` of a type of the
library, and an `any` records the one of the code that put the value in: `type() == typeid(T)` written in the program
may be `false` for a value the library put in as a `T`. `any_cast` then compares the names of the types and answers as
in the static build, except for a name the comparison takes for one of internal linkage without being one (an
identifier ending in `L` before the length of the next, an enumerator as a template's argument): such a type keeps the
answer by address. A type of internal linkage (in an anonymous namespace, a class local to a `static` function, a
lambda outside an inline function, a GCC type local to its file) is never taken for another by its name: it is
compared as `==` compares it.
In a shared library built with a libc++ that does not define `_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION` (older
ones), the library compares no names of its own: `any_cast` answers as `==` does, and may refuse a value the
library put in as a `T`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int value;
};

int main() {
    tracked_ptr node = make_tracked<Node>(1);
    any a = node;
    any b = 3;

    any_cast<tracked_ptr<Node>&>(a)->value = 2;  // a reference into a
    println("{} {}", node->value, any_cast<int>(b));

    int* p = any_cast<int>(&b);
    double* d = any_cast<double>(&b);
    println("{} {}", *p, d == nullptr);

    try {
        any_cast<string>(b);
    } catch (const bad_any_cast&) {
        println("not a string");
    }
}
```

Output:

```text
2 3
3 true
not a string
```

## See also

- [type](type.md): the type of the value held
- [has_value](has_value.md): checks whether the `any` holds a value
- [sgcl::any](README.md)
