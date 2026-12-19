[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::part

```cpp
optional<structured_append> part() const;
```

The symbol's place in a structured append: Data Matrix's and Aztec's, and Macro PDF417's control block. The
[structured_append](../structured_append.md) says the symbol's position from 0, the count of the sequence when the
symbol says it, and what ties the sequence together (Data Matrix's file id in decimal, Aztec's message id, Macro
PDF417's file id). A program joins a sequence itself: the symbols of one id in the order of their index. The
writers write no structured append.

## Parameters

None.

## Return value

The structured append, or `nullopt` for a symbol not in a sequence.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::barcode code = codec::barcode::read(codec::barcode::aztec("one symbol")->to_image(3));
    println("{}", code.part().has_value());
}
```

Output:

```text
false
```

## See also

- [structured_append](../structured_append.md)
- [qr::part](../qr/part.md)
- [sgcl::codec::barcode](README.md)
