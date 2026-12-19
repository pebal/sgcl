[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::secret_text::operator=

```cpp
secret_text& operator=(secret_text&&) noexcept = default;     // (1)
secret_text& operator=(const secret_text& other) noexcept;    // (2)
```

1. Zeroes and lets go of what this secret held, and takes the text of the other over: a block is handed on, inline
   bytes are copied and zeroed in the other secret. The other secret is left empty. A literal is assigned this way,
   `o.password = "…"`: it makes a secret of its own ([the constructor](secret_text.md), (2)), taken over.
2. Copies the text of the other secret into storage of this secret's own; what this secret held is zeroed and let go.
   An assignment is written at the site, so it is a copy by name, as [clone](clone.md) is; a struct that holds a
   secret is assigned with it. Onto itself, nothing changes.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the secret whose text is taken over, or copied |

## Return value

`*this`.

## Complexity

- (1) Linear in the inline bytes of both, at most 64 each.
- (2) Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text first = "hunter2";
    crypto::secret_text second;
    second = first;  // a copy by name
    println("{} {}", second == first, second.as_span().data() != first.as_span().data());
    second = std::move(first);
    println("{} {}", first.empty(), second.equals("hunter2"));
    second = "hunter3";
    println("{}", second.equals("hunter3"));
}
```

Output:

```text
true true
true true
true
```

## See also

- [(constructor)](secret_text.md): the move and the copy by a construction
- [clone](clone.md): a copy by name
- [sgcl::crypto::secret_text](README.md)
