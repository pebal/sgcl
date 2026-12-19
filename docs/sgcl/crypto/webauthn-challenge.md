[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::challenge

```cpp
vector<byte> challenge();
```

A challenge of 32 random bytes from [random](random/README.md), for one ceremony: given in the options, kept with the
session, compared with the answer's.

## Parameters

None.

## Return value

The bytes.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", crypto::webauthn::challenge().size());
}
```

Output:

```text
32
```

## See also

- [creation_options](webauthn-creation_options.md), [request_options](webauthn-request_options.md): where it goes
- [sgcl::crypto::webauthn](webauthn.md)
