[sgcl](../../README.md) › [encoding](../README.md) › [email](../email/README.md) › [part](README.md)

# sgcl::encoding::email::part::part

```cpp
part(string_view content_type, string_view text);         // (1)
part(string_view content_type, span<const byte> data);    // (2)
explicit part(string_view content_type);                  // (3)
template<size_t N>
explicit part(const char (&content_type)[N]);             // (4)
part(std::nullptr_t) = delete;                            // (5)
part(const part& other) noexcept;                         // (6)
```

1. A part of a text, of the media type given (`"text/plain"`, `"text/calendar; method=REQUEST"`); a text type without
   a charset gets `charset=utf-8`, the text's line breaks are written CRLF. The type and the text are each given as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
   literal, a `char*` or a `const char*` up to its NUL. A text of `char` is text: bytes go as a `span<const byte>`,
   (2), which a text never reaches, nor bytes (1).
2. A part of bytes, as they are.
3. An empty part of the type; a multipart (`"multipart/mixed"`) whose parts [add](add.md) gives. The type is given as
   a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`,
   a `char*` or a `const char*` up to its NUL.
4. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (3), so
   an array never decays to a pointer read to its NUL.
5. Deleted: `email::part(nullptr)` does not compile, nor does `email::part(0)`, which would otherwise reach the type's
   view.
6. The handle of `other`'s part.

## Parameters

| Parameter | Description |
|---|---|
| `content_type` | the media type with its parameters |
| `text` | the text |
| `data` | the bytes |
| `other` | the part whose handle is copied |

## Complexity

(1–4) Linear in the size of the content; (6) constant.

## Exceptions

- (1–4) `invalid_argument` when `content_type` is not a media type (`type/subtype`, each an RFC 2045 token),
  holds a control character (any C0 control but tab, CR and LF among them, and DEL), or has a parameter whose name
  is not a token.
- (6) None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;


int main() {
    encoding::email::part t("text/plain", "hello\n");
    println("{} {} {}", t.content_type(), t.charset(), t.content().size());
    encoding::email::part mixed("multipart/mixed");
    mixed.add(t);
    println("{} {}", mixed.is_multipart(), mixed.parts().size());
    try {
        encoding::email::part bad("nonsense", "x");
    } catch (const invalid_argument&) {
        println("invalid_argument");
    }
    try {
        encoding::email::part bad("text/plain\r\nBcc: c@example.com", "x");
    } catch (const invalid_argument& e) {
        println(e.what());
    }
}
```

Output:

```text
text/plain utf-8 7
true 1
invalid_argument
sgcl::encoding::email::part: a content type with a control character
```

## See also

- [add](add.md)
- [email::set_body](../email/set_body.md)
- [part](README.md)
