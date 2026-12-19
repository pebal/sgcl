[sgcl](../README.md) › [codec](README.md)

# sgcl::codec::structured_append

```cpp
#include <sgcl/codec/structured_append.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    struct structured_append {
        uint32_t index = 0;
        uint32_t count = 0;
        string id;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::codec::structured_append` is a symbol's place in a structured append: a message too long for one symbol,
spread over several that a reader joins — QR's structured append, Data Matrix's and Aztec's, Macro PDF417's control
block. [qr::part](qr/part.md) and [barcode::part](barcode/part.md) give it of a symbol read; the writers write none.
A program joins a sequence: the symbols of one `id`, in the order of `index`, their data one after another.

## Member objects

| Member | Description |
|---|---|
| `index` | the symbol's position in the sequence, from 0 |
| `count` | the symbols of the sequence; 0 when the symbol does not say (a Macro PDF417 symbol without its segment count, before the last) |
| `id` | what ties the sequence's symbols together: QR's parity byte and Data Matrix's file id in decimal, Aztec's message id (empty when it has none), Macro PDF417's file id as its codewords' digits |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::structured_append p = {.index = 1, .count = 3, .id = "42"};
    println("{} of {}, sequence {}", p.index + 1, p.count, p.id);
}
```

Output:

```text
2 of 3, sequence 42
```

## See also

- [qr::part](qr/part.md), [barcode::part](barcode/part.md)
- [sgcl::codec](README.md)
