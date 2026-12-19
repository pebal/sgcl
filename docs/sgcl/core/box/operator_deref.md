[sgcl](../../README.md) › [core](../README.md) › [box](README.md)

# sgcl::box\<T\>::operator\*, operator-\>

```cpp
T& operator*() noexcept;                 // (1)
const T& operator*() const noexcept;     // (2)
T* operator->() noexcept;                // (3)
const T* operator->() const noexcept;    // (4)
```

Access the value.

- (1–2) The value, by reference: a handle kept in a `box` is passed on as `*b`.
- (3–4) The address of the value, for a member access: `b->write(...)` on a kept handle.
- (2), (4) Through a `const box` the value is `const`.

Debug builds assert that the `box` holds a value.

## Parameters

None.

## Return value

- (1–2) `*get()`.
- (3–4) `get()`.

## Complexity

Constant: one load, the same in either place.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

void greet(const string& name) {
    println("hello, {}", name);
}

int main() {
    box<string> name(string("ada"));
    greet(*name);  // the handle itself
    println("{} characters", name->size());
}
```

Output:

```text
hello, ada
3 characters
```

## See also

- [get](get.md): the address of the value
- [sgcl::box\<T\>](README.md)
