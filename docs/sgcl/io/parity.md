[sgcl](../README.md) › [io](README.md)

# sgcl::io::parity

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class parity { none, odd, even, mark, space };
}
```

The parity bit of a character of a serial port ([serial_options](serial_options.md)), checked on the input when there is
one.

| Value | Description |
|---|---|
| `none` | no parity bit |
| `odd` | the bit making the count of ones odd |
| `even` | the bit making it even |
| `mark` | the bit always 1 (Linux's `CMSPAR`; `ENOTSUP` on macOS) |
| `space` | the bit always 0 (likewise) |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::serial_options o = {.parity = io::parity::odd};
    println("{}", o.parity == io::parity::odd);
}
```

Output:

```text
true
```

## See also

- [serial_options](serial_options.md)
