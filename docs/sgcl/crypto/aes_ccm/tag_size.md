[sgcl](../../README.md) › [crypto](../README.md) › [aes_ccm](README.md)

# sgcl::crypto::aes_ccm::tag_size

```cpp
size_t tag_size() const noexcept;
```

The tag's length in bytes, set by the [constructor](aes_ccm.md): what `seal` adds to a plaintext and what `open`
takes off the end of the sealed data and checks.

## Parameters

None.

## Return value

4, 6, 8, 10, 12, 14 or 16.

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
    crypto::aes_ccm ble(vector<byte>(16), 4);
    vector<byte> nonce(13);
    println("{} {}", ble.tag_size(), ble.seal(nonce, string("hello").as_span()).size());
}
```

Output:

```text
4 9
```

## See also

- [(constructor)](aes_ccm.md): the tag's length chosen
- [sgcl::crypto::aes_ccm](README.md)
