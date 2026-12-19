[sgcl](../../README.md) › [crypto](../README.md) › [aes_ccm](README.md)

# sgcl::crypto::aes_ccm::from_key

```cpp
static expected<aes_ccm, error> from_key(span<const byte> key, size_t tag_size = 16);
```

Sets up a key that came with data, a file or a message, whose length the program cannot vouch for: a key of the
wrong length is an error, where the [constructor](aes_ccm.md) throws. The tag's length is the program's, as the
protocol names it, and a wrong one still throws.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key's bytes: 16, 24 or 32 of them make a key |
| `tag_size` | the tag's length: 4, 6, 8, 10, 12, 14 or 16 bytes |

## Return value

The object, or an [error](../error/README.md) of [errc::invalid_key](../errc.md) whose message names the length.

## Complexity

Constant.

## Exceptions

`invalid_argument` when `tag_size` is not an even number of 4 to 16.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto broken = crypto::aes_ccm::from_key(vector<byte>(15), 4);
    println("{}", broken.error().message());
    auto ccm = crypto::aes_ccm::from_key(vector<byte>(16), 4);
    println("{} {}", ccm->key_size(), ccm->tag_size());
}
```

Output:

```text
aes_ccm: a key of 15 bytes
16 4
```

## See also

- [(constructor)](aes_ccm.md): a key whose length the program fixes
- [error](../error/README.md): the error of the module
- [sgcl::crypto::aes_ccm](README.md)
