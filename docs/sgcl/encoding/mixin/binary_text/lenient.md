[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md) › [binary_text](README.md)

# sgcl::encoding::mixin::binary_text\<D\>::lenient

```cpp
constexpr D lenient() const noexcept;
```

The same codec with a lenient decoding: it skips `'\r'` and `'\n'` anywhere in the text, and takes any bits past
the data in the last character, which a strict decoding refuses (RFC 4648 sections 3.3 and 3.5). In base64 it reads
the text of MIME, which wraps its lines at 76 characters, and the PEM files of old encoders, and is what Go's
decoding is by default: a text Go reads, `lenient()` reads (Go's `Strict()` is the other way round, a strict codec
made from its lenient default). Go's base32 has no strict decoding and takes the bits always; the groups Go takes
and base32 refuses ([From code written for Go](../../base32/README.md#from-code-written-for-go)) are refused here
too.

Every other character outside the alphabet is still an error, and the encoding is the same: only the decoding
changes. The form is a radix codec's, base64's and base32's; quoted_printable has
[one of its own](../../quoted_printable/lenient.md).

## Parameters

None.

## Return value

The codec with the lenient decoding, of the codec's own class.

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
    println("{}", string(mime.decode("aGVs\r\nbG8=").value()));

    // QR== has bits past the data: refused, or taken
    println("{}", encoding::base64::standard.decode("QR==").error().message());
    println("{}", string(mime.decode("QR==").value()));

    auto loose = encoding::base32::standard.lenient();
    println("{}", string(loose.decode("MZXW6\r\n===").value()));
    println("{}", loose.decode("MY======M").error().message());
}
```

Output:

```text
hello
offset 1: bits past the data in the last character
A
foo
offset 8: data after the padding: 'M'
```

## See also

- [is_lenient](is_lenient.md): whether a codec's decoding is lenient
- [decode](decode.md): the bytes of a text
- [sgcl::encoding::mixin::binary_text\<D\>](README.md)
