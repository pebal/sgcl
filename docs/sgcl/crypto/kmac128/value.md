[sgcl](../../README.md) › [crypto](../README.md) › [kmac128](README.md)

# sgcl::crypto::kmac128::value

```cpp
vector<byte> value() const;
```

The tag of the message so far, [tag_size](tag_size.md) bytes: the length bound in and the sponge padded on a copy,
so the MAC goes on. A tag is no secret; it is a managed vector as any data.

## Parameters

None.

## Return value

The tag.

## Complexity

Linear in the tag's length.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> key = encoding::hex::decode(
        "404142434445464748494a4b4c4d4e4f505152535455565758595a5b5c5d5e5f").value();
    crypto::kmac128 mac(key);
    mac.update(encoding::hex::decode("00010203").value());
    println(encoding::hex::encode(mac.value()));  // SP 800-185's KMAC sample #1
}
```

Output:

```text
e5780b0d3ea6f7d3a429c5706aa43a00fadbd7d49628839e3187243f456ee14e
```

## See also

- [verify](verify.md): checks a received tag
- [digest](digest.md): the same bytes
- [sgcl::crypto::kmac128](README.md)
