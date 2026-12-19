[sgcl](../../README.md) › [crypto](../README.md) › [aes_ocb](README.md)

# sgcl::crypto::aes_ocb::from_key

```cpp
static expected<aes_ocb, error> from_key(span<const byte> key, size_t tag_size = 16);
```

Sets up a key that came with data, a file or a message, whose length the program cannot vouch for: a key of the
wrong length is an error, where the [constructor](aes_ocb.md) throws. The tag's length is the program's, as the
protocol names it, and a wrong one still throws.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key's bytes: 16, 24 or 32 of them make a key |
| `tag_size` | the tag's length: 16, 12 or 8 bytes |

## Return value

The object, or an [error](../error/README.md) of [errc::invalid_key](../errc.md) whose message names the length.

## Complexity

Constant.

## Exceptions

`invalid_argument` when `tag_size` is not 16, 12 or 8.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto broken = crypto::aes_ocb::from_key(vector<byte>(31));
    println("{}", broken.error().message());
    auto ocb = crypto::aes_ocb::from_key(vector<byte>(32), 8);
    println("{} {}", ocb->key_size(), ocb->tag_size());
}
```

Output:

```text
aes_ocb: a key of 31 bytes
32 8
```

## See also

- [(constructor)](aes_ocb.md): a key whose length the program fixes
- [error](../error/README.md): the error of the module
- [sgcl::crypto::aes_ocb](README.md)
