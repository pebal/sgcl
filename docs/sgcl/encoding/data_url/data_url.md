[sgcl](../../README.md) › [encoding](../README.md) › [data_url](README.md)

# sgcl::encoding::data_url::data_url

```cpp
data_url() noexcept;                                            // (1)
data_url(const mime& type, span<const byte> bytes) noexcept;    // (2)
data_url(const mime& type, string_view text) noexcept;          // (3)
explicit data_url(string_view text);                            // (4)
template<size_t N>
explicit data_url(const char (&text)[N]);                       // (5)
data_url(std::nullptr_t) = delete;                              // (6)
```

1. `text/plain;charset=US-ASCII` and no bytes, the URL `data:,`.
2. The type and a copy of the bytes.
3. The type and the characters of the text as the bytes, read where they lie with no string made. The text is given as
   a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`,
   a literal, a `char*` or a `const char*` up to its NUL. A text never reaches (2), nor bytes (3).
4. The URL [parse](parse.md) reads of the text: for a text the program itself writes; one from outside is parsed. The
   text is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one,
   a `std::string`, a `char*` or a `const char*` up to its NUL.
5. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (4), so
   an array never decays to a pointer read to its NUL.
6. Deleted: `encoding::data_url(nullptr)` does not compile, nor does `encoding::data_url(0)`, which would otherwise
   reach the text's view.

The copy and the move are the implicit ones and copy the handle.

## Parameters

| Parameter | Description |
|---|---|
| `type` | the media type |
| `bytes` | the bytes |
| `text` | (3) the characters, (4–5) a data: URL |

## Complexity

- (1) Constant.
- (2–3) Linear in the bytes.
- (4–5) Linear in the size of the text.

## Exceptions

- (4–5) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` when the text is not a data:
  URL.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::data_url url(encoding::mime("image/gif"), "GIF89a");
    println(url.to_string());
    encoding::data_url note("data:,a%20note");
    println(note.text());
}
```

Output:

```text
data:image/gif;base64,R0lGODlh
a note
```

## See also

- [parse](parse.md)
- [sgcl::encoding::data_url](README.md)
