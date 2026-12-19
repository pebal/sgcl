[sgcl](../../README.md) › [crypto](../README.md) › [cshake128](README.md)

# sgcl::crypto::cshake128::reset

```cpp
void reset() noexcept;
```

Puts the sponge back to what the constructor made: the state after the customization, the input open again, so that
one object serves input after input under the same customization.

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
    crypto::cshake128 x;
    x.update(string("something else").as_span());
    auto dropped = x.read(8);
    x.reset();
    x.update(string("seed").as_span());
    println("{}", x.read(16) == crypto::cshake128::of(string("seed").as_span(), 16));
}
```

Output:

```text
true
```

## See also

- [(cshake128)](cshake128.md): what it goes back to
- [sgcl::crypto::cshake128](README.md)
