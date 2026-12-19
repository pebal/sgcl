[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::to_recipient

```cpp
recipient to_recipient() const;
```

The recipient files for this identity are encrypted to: the X25519 public key, or the SSH public key of an SSH
identity.

## Parameters

None.

## Return value

The recipient.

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
    auto id = crypto::age::identity::generate();
    println("{}", id.to_recipient().to_string().starts_with("age1"));
}
```

Output:

```text
true
```

## See also

- [age::recipient](../age-recipient/README.md): what it gives
- [sgcl::crypto::age::identity](README.md)
