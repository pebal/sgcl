[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::generate

```cpp
static identity generate() noexcept;
```

A new X25519 identity of 32 random bytes from [random](../random/README.md): what `age-keygen` makes.

## Parameters

None.

## Return value

The identity.

## Complexity

Constant: one X25519 multiplication for its public key.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    println("{}", id.to_recipient().to_string().size());
}
```

Output:

```text
62
```

## See also

- [to_secret_text](to_secret_text.md): its text, for a key file
- [sgcl::crypto::age::identity](README.md)
