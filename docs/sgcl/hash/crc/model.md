[sgcl](../../README.md) › [hash](../README.md) › [crc](README.md)

# sgcl::hash::crc::model

```cpp
const crc_model& model() const noexcept;
```

The [model](../crc_model.md) the hasher computes, as it was given (its `catalogue` 0 when it is not one of the named
models).

## Parameters

None.

## Return value

The model.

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
    hash::crc h(hash::crc_model::crc24_openpgp);
    println("{} {:06x}", h.model().width, h.model().poly);
    println("{}", h.model() == hash::crc_model::crc24_openpgp);
}
```

Output:

```text
24 864cfb
true
```

## See also

- [crc_model](../crc_model.md)
- [sgcl::hash::crc](README.md)
