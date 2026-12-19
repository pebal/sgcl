[sgcl](../../README.md) › [crypto](../README.md) › [aes_ocb](README.md)

# sgcl::crypto::aes_ocb::tag_size

```cpp
size_t tag_size() const noexcept;
```

The tag's length in bytes, set by the [constructor](aes_ocb.md): what `seal` adds to a plaintext and what `open`
takes off the end of the sealed data and checks.

## Parameters

None.

## Return value

16, 12 or 8.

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
    crypto::aes_ocb ocb(vector<byte>(16), 8);
    vector<byte> nonce(15);
    println("{} {}", ocb.tag_size(), ocb.seal(nonce, string("hello").as_span()).size());
}
```

Output:

```text
8 13
```

## See also

- [(constructor)](aes_ocb.md): the tag's length chosen
- [sgcl::crypto::aes_ocb](README.md)
