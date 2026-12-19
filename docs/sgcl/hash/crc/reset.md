[sgcl](../../README.md) › [hash](../README.md) › [crc](README.md)

# sgcl::hash::crc::reset

```cpp
void reset() noexcept;
```

Puts the hasher back at the start of its model: no bytes hashed, the same model.

## Parameters

None.

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::crc h(hash::crc_model::crc16_kermit);
    h.update("noise");
    h.reset();
    h.update("123456789");
    println("{:04x}", h.value());
}
```

Output:

```text
2189
```

## See also

- [(constructor)](crc.md)
- [sgcl::hash::crc](README.md)
