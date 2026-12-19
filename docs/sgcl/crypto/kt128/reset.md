[sgcl](../../README.md) › [crypto](../README.md) › [kt128](README.md)

# sgcl::crypto::kt128::reset

```cpp
void reset() noexcept;
```

Puts the hash back to what the constructor made, the customization kept: the input open again.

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
    crypto::kt128 x;
    x.update(string("something else").as_span());
    auto dropped = x.read(8);
    x.reset();
    x.update(string("seed").as_span());
    println("{}", x.read(16) == crypto::kt128::of(string("seed").as_span(), 16));
}
```

Output:

```text
true
```

## See also

- [(kt128)](kt128.md): what it goes back to
- [sgcl::crypto::kt128](README.md)
