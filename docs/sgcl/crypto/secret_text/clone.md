[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::clone

```cpp
secret_text clone() const noexcept;
```

Returns a second secret of the same text, in its own inline bytes or its own block of plain memory: one more place
the text lies, zeroed when that secret goes in turn. The copy constructor is explicit, so the secret alone is copied
by name — `clone()`, `secret_text(s)`, an assignment — and never by being passed: `clone()` is the form that hands a
copy on, `f(s.clone())`, `return s.clone();`, where `f(s)` with an lvalue and `return s;` of a reference do not
compile. A struct that holds a secret needs none: it copies the secret with itself.

## Parameters

None.

## Return value

A secret of the same text.

## Complexity

Linear in [size](size.md).

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

size_t taken(crypto::secret_text s) {
    return s.size();
}

int main() {
    crypto::secret_text password = "hunter2";
    println("{}", taken(password.clone()));  // taken(password) does not compile
    crypto::secret_text copy = password.clone();
    println("{} {}", copy == password, copy.as_span().data() != password.as_span().data());
}
```

Output:

```text
7
true true
```

## See also

- [(constructor)](secret_text.md): the explicit copy, and the move
- [sgcl::crypto::secret_text](README.md)
