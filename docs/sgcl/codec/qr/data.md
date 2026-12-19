[sgcl](../../README.md) › [codec](../README.md) › [qr](README.md)

# sgcl::codec::qr::data

```cpp
vector<byte> data() const;
```

The message's bytes as the symbol carries them: byte segments raw, digits and alphanumeric characters as ASCII,
Kanji as its Shift JIS pairs, FNC1 as GS (0x1D), the ECI designators left out. Binary payloads — compressed data,
signatures — come through here, not through [text](text.md). Of a symbol made: the bytes it was made of (a text's
UTF-8).

## Parameters

None.

## Return value

The bytes.

## Complexity

Linear in the message.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> payload = {byte(0x00), byte(0xFF), byte(0x10)};
    codec::qr code = codec::qr::read(codec::qr::encode(payload)->to_image());
    for (byte b : code.data()) {
        print("{:02x} ", int(b));
    }
    println("");
}
```

Output:

```text
00 ff 10 
```

## See also

- [text](text.md)
- [sgcl::codec::qr](README.md)
