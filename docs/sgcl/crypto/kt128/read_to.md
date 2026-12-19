[sgcl](../../README.md) › [crypto](../README.md) › [kt128](README.md)

# sgcl::crypto::kt128::read_to

```cpp
void read_to(span<byte> out) noexcept;
```

The next `out.size()` bytes of the output into `out`, nothing allocated: what [read](read.md) gives, into a buffer of
the caller's. The first read closes the input; reads go on where the last one stopped.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the buffer to fill |

## Return value

None.

## Complexity

Linear in `out.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::kt128 x;
    x.update(string("seed").as_span());
    array<byte, 8> key;
    x.read_to(key);
    println(encoding::hex::encode(key));
}
```

Output:

```text
b379d0ecb675dcb3
```

## See also

- [read](read.md): into a `secret_bytes`
- [sgcl::crypto::kt128](README.md)
