[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::padded

```cpp
constexpr bool padded() const noexcept;
```

Whether the codec pads its last group to a whole one, four characters in base64, eight in base32: `true` for
`base64::standard` and `url`, `base32::standard` and `hex`, and for a codec made with a padding character; `false`
for `base64::raw_standard` and `raw_url`, and for a codec made by [without_padding](without_padding.md) or with
`nullopt`. The form is a radix codec's, base64's and base32's.

## Parameters

None.

## Return value

`true` when the codec has a padding character.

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
    println("{} {}", encoding::base64::url.padded(), encoding::base64::raw_url.padded());
    auto raw = encoding::base32::hex.without_padding();
    println("{} {}", encoding::base32::hex.padded(), raw.padded());
}
```

Output:

```text
true false
true false
```

## See also

- [without_padding](without_padding.md): the same codec without padding
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
