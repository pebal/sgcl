[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [recipient](README.md)

# sgcl::crypto::age::recipient::type

```cpp
kind type() const noexcept;
```

The kind of the recipient's key: [kind](../age-recipient-kind.md)`::x25519`, `ssh_ed25519` or `ssh_rsa`.

## Parameters

None.

## Return value

The kind.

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
    println("{}", crypto::age::identity::generate().to_recipient().type() == crypto::age::recipient::kind::x25519);
}
```

Output:

```text
true
```

## See also

- [kind](../age-recipient-kind.md): the kinds
- [sgcl::crypto::age::recipient](README.md)
