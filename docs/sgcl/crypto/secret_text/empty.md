[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::empty

```cpp
bool empty() const noexcept;
```

Checks whether the secret has no text: one constructed empty, moved from, or cleared.

## Parameters

None.

## Return value

`true` when [size](size.md) is 0.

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
    println("{}", password.empty());
    crypto::secret_text taken = std::move(password);
    println("{} {}", password.empty(), taken.empty());
    taken.clear();
    println("{}", taken.empty());
}
```

Output:

```text
false
true false
true
```

## See also

- [size](size.md): the number of bytes
- [clear](clear.md): zeroes the text
- [sgcl::crypto::secret_text](README.md)
