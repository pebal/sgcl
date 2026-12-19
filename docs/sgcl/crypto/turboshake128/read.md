[sgcl](../../README.md) › [crypto](../README.md) › [turboshake128](README.md)

# sgcl::crypto::turboshake128::read

```cpp
secret_bytes read(size_t n) noexcept;
```

The next `n` bytes of the output. The first read closes the input; every read goes on where the last one stopped, so
two reads of 16 bytes give what one read of 32 gives. The bytes are taken as a secret, since an XOF derives keys as
often as not: a [secret_bytes](../secret_bytes/README.md), up to 64 bytes in the object itself, past that in plain memory
zeroed when it goes. [read_to](read_to.md) writes into a buffer of the caller's instead.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of bytes to read, any |

## Return value

The `n` bytes.

## Complexity

Linear in `n`: one permutation a block of the rate.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::turboshake128 x;
    x.update(string("seed").as_span());
    auto first = x.read(16);
    auto next = x.read(16);
    println("{}", encoding::hex::encode(first) + encoding::hex::encode(next) ==
                      encoding::hex::encode(
                          crypto::turboshake128::of(string("seed").as_span(), 32).as_span()));
}
```

Output:

```text
true
```

## See also

- [read_to](read_to.md): into a buffer
- [secret_bytes](../secret_bytes/README.md): what it gives
- [sgcl::crypto::turboshake128](README.md)
