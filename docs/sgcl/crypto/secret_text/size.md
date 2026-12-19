[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::size

```cpp
size_t size() const noexcept;
```

Returns the number of bytes of the text. The length of a secret is not secret: it is what `==` and
[equals](equals.md) look at first, and two texts of different lengths are unequal at once. A literal's length ends
at its first NUL.

## Parameters

None.

## Return value

The number of bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text password = "hunter2";
    crypto::secret_text none;
    crypto::secret_text cut = "ab\0cd";
    println("{} {} {}", password.size(), none.size(), cut.size());
}
```

Output:

```text
7 0 2
```

## See also

- [empty](empty.md): whether there is no text
- [sgcl::crypto::secret_text](README.md)
