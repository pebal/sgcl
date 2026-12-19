[sgcl](../../README.md) › [crypto](../README.md) › [md5](README.md)

# sgcl::crypto::md5::reset

```cpp
void reset() noexcept;
```

Puts the hasher back to what the constructor made: the initial values, an empty buffer, a length of zero. One hasher
then serves message after message. The bytes of the message dropped are overwritten as the next ones come in, not
zeroed at once.

## Parameters

None.

## Return value

None.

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
    crypto::md5 h;
    h.update("something else");
    h.reset();
    h.update("abc");
    println(encoding::hex::encode(h.value()));
}
```

Output:

```text
900150983cd24fb0d6963f7d28e17f72
```

## See also

- [(constructor)](md5.md): a hasher of nothing yet
- [sgcl::crypto::md5](README.md)
