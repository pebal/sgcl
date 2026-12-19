[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::cbor::as_bytes

```cpp
slice<const byte> as_bytes(const slice<const byte>& fallback = {}) const noexcept;
```

The bytes of a byte string, or the data of a MessagePack [extension](extension.md), a slice of the value that
keeps it alive; `fallback` for every other value, a text string among them, empty unless one is given. Whether
there are bytes is [is_bytes](is_bytes.md): an empty byte string gives an empty slice too.

## Parameters

| Parameter | Description |
|---|---|
| `fallback` | what is given for a value that is no byte string and no extension |

## Return value

The bytes, or `fallback`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::cbor c = encoding::cbor::bytes(vector<byte>{byte(1), byte(2)});
    println(encoding::hex::encode(c.as_bytes()));
    println("{} {}", encoding::cbor("ab").as_bytes().size(), encoding::cbor("ab").is_bytes());
    encoding::cbor e = encoding::cbor::extension(5, vector<byte>{byte(9)});
    println("{} {}", encoding::hex::encode(e.as_bytes()), e.is_bytes());
}
```

Output:

```text
0102
0 false
09 true
```

## See also

- [is_bytes](is_bytes.md): whether the value has bytes
- [bytes](bytes.md): a byte string made
- [sgcl::encoding::cbor](README.md)
