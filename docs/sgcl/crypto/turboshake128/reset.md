[sgcl](../../README.md) › [crypto](../README.md) › [turboshake128](README.md)

# sgcl::crypto::turboshake128::reset

```cpp
void reset() noexcept;
```

Puts the sponge back to what the constructor made, the domain kept: the input open again.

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
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::turboshake128 x;
    x.update(string("something else").as_span());
    auto dropped = x.read(8);
    x.reset();
    x.update(string("seed").as_span());
    println("{}", x.read(16) == crypto::turboshake128::of(string("seed").as_span(), 16));
}
```

Output:

```text
true
```

## See also

- [(turboshake128)](turboshake128.md): what it goes back to
- [sgcl::crypto::turboshake128](README.md)
