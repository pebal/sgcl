[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::without_padding

```cpp
constexpr D without_padding() const noexcept;
```

The same codec without padding: Go's `WithPadding(base64.NoPadding)` and `WithPadding(base32.NoPadding)`. Its
encoding leaves the last group short — two or three characters for one or two bytes in base64, the 2, 4, 5 or 7
characters that carry 1 to 4 bytes in base32 — and its decoding refuses the padding a padded codec wants: `Zg` is
read and `Zg==` refused. The alphabet and the strictness stay as they are. `base64::raw_standard` and `raw_url` are
`standard.without_padding()` and `url.without_padding()`; the secret of a one-time password is base32 written so.
The form is a radix codec's, base64's and base32's.

## Parameters

None.

## Return value

The codec without padding, of the codec's own class.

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
    auto raw = encoding::base64::standard.without_padding();
    println("{} {}", encoding::base64::standard.encode("f"), raw.encode("f"));
    println("{}", raw.decode("Zg==").error().message());
    println("{}", raw.encode("f") == encoding::base64::raw_standard.encode("f"));

    auto otp = encoding::base32::standard.without_padding();
    println("{} {}", encoding::base32::standard.encode("f"), otp.encode("f"));
}
```

Output:

```text
Zg== Zg
offset 2: invalid character '='
true
MY====== MY
```

## See also

- [padded](padded.md): whether a codec pads
- [lenient](lenient.md): the other choice of a codec
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
