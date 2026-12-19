[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::is_lenient

```cpp
constexpr bool is_lenient() const noexcept;
```

Whether the codec's decoding is lenient: `false` for the constants and a codec made by the constructor, `true`
for one made by [lenient](lenient.md). The form is a radix codec's, base64's and base32's.

## Parameters

None.

## Return value

`true` when the decoding skips line endings and takes bits past the data.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto mime = encoding::base64::standard.lenient();
    println("{} {}", encoding::base64::standard.is_lenient(), mime.is_lenient());
    println("{}", encoding::base32::hex.lenient().is_lenient());
}
```

Output:

```text
false true
true
```

## See also

- [lenient](lenient.md): the same codec, its decoding lenient
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
