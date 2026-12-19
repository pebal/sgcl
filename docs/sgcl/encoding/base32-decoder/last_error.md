[sgcl](../../README.md) › [encoding](../README.md) › [base32](../base32/README.md) › [decoder](README.md)

# sgcl::encoding::base32::decoder::last_error

```cpp
const optional<error>& last_error() const;
```

Why the decoder's reads fail: the [error](../error/README.md) of the text, with its code and its offset in the text, or,
when the reader under it failed, an error of the code `io` whose `io_error()` is that reader's. Empty while
nothing failed. The failed read itself carries only an `io::error`, whose code is the [errc](../errc.md) code in
the `encoding` category; this is the place.

## Parameters

None.

## Return value

The error, or `nullopt`.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer text;
    text.write("NBSW\nY3DP");
    encoding::base32::decoder plain = encoding::base32::standard.decoder_from(text);
    println("{}", plain.last_error().has_value());
    auto all = plain.read_all();
    println("{}", plain.last_error()->message());
    println("{}", plain.last_error()->offset());
}
```

Output:

```text
false
offset 4: invalid character 0x0A
4
```

## See also

- [read, async_read](read.md): the reads that fail
- [lenient](../mixin/binary_text/lenient.md): a codec that takes the line ending
- [sgcl::encoding::base32::decoder](README.md)
