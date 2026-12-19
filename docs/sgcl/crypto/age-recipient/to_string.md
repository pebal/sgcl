[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [recipient](README.md)

# sgcl::crypto::age::recipient::to_string

```cpp
string to_string() const;
```

The recipient's text: `age1…` in lower-case Bech32 for an X25519 key, the OpenSSH line of an SSH key without a comment
(`ssh-ed25519 AAAA…`). What [parse](parse.md) reads back.

## Parameters

None.

## Return value

The text.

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
    auto r = crypto::age::identity::generate().to_recipient();
    println("{} {}", r.to_string().size(), crypto::age::recipient(r.to_string()) == r);
}
```

Output:

```text
62 true
```

## See also

- [parse](parse.md): the other way
- [sgcl::crypto::age::recipient](README.md)
