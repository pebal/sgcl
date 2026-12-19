[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::data

```cpp
vector<byte> data() const;
```

The bytes the symbol carries: Code 128's control characters and its bytes past 127 (FNC4), a 2D symbol's binary
data, GS1's element strings with GS (0x1D) after each of a variable length, Codabar's start and stop letters, an ECI's
designator left out. [text](text.md) is what a reader shows; `data` is what was encoded. Of a symbol made, the data
it was made of.

## Parameters

None.

## Return value

The bytes.

## Complexity

Linear in the data.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::read(codec::barcode::code128("A\tB")->to_image());
    println("[{}]", code.text());
    for (byte b : code.data()) {
        print("{:02x} ", int(b));
    }
    println("");
}
```

Output:

```text
[A B]
41 09 42 
```

## See also

- [text](text.md)
- [sgcl::codec::barcode](README.md)
