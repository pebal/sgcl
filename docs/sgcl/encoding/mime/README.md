[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::mime

```cpp
#include <sgcl/encoding/mime.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class mime;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::mime` is a media type, the value of a Content-Type, `text/html; charset=utf-8`: its type, its
subtype and its parameters, read and written as [RFC 2045](https://www.rfc-editor.org/rfc/rfc2045) §5.1 and
[RFC 2231](https://www.rfc-editor.org/rfc/rfc2231) have them. Immutable, one word shared by copying. Its static
members are what Go's package `mime` and `http.DetectContentType` do: the type of a file by its extension and the
extensions of a type, the type of bytes by their first bytes ([WHATWG MIME
Sniffing](https://mimesniff.spec.whatwg.org/) §7.1), and the type of a header compared without its parameters.
A [data_url](../data_url/README.md) holds one.

## Rules

- **Names in lower case.** The type, the subtype and the names of the parameters are compared in any case and kept
  lower-cased; the values are kept as they were decoded, and compared exactly.
- **Parameters in their order**, as the text gives them; [to_string](to_string.md) writes them so. Go's map has no
  order and its FormatMediaType sorts them.
- **Read strictly**: a type is `type/subtype`, both tokens; a value is a token or a quoted string. Go's
  ParseMediaType also takes a type without `/`, since it reads Content-Disposition with it; a mime does not.
  [essence_of](essence_of.md) compares a header's type without reading the rest.
- **The table of extensions is built in**: Go's built-in types and the common types of the web, the same on every
  machine (Go reads the machine's `mime.types` over its own and may answer otherwise).

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `parameter` | a parameter's name and value: [mime::parameter](../mime-parameter.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mime.md) | the empty type, or one read from text |
| [parse](parse.md) | a media type of RFC 2045 and RFC 2231 (static) |
| [essence_of](essence_of.md) | the `type/subtype` of a header, nothing else read (static) |
| [type_by_extension, extensions_by_type](type_by_extension.md) | the type of a file's extension, the extensions of a type (static) |
| [sniff](sniff.md) | the type of bytes by their first 512 (static) |
| [to_string](to_string.md) | the text of the type |

#### Observers

| Function | Description |
|---|---|
| [type, subtype, essence](type.md) | the parts of the type |
| [params, param](param.md) | the parameters, one parameter's value |
| [empty](empty.md) | whether there is no type |

#### New versions

| Function | Description |
|---|---|
| [with_param, without_param](with_param.md) | with a parameter set, without one |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | the same type and the same parameters in any order |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto type = encoding::mime::parse("Text/HTML; Charset=\"UTF-8\"").value();
    println("{} {}", type.essence(), *type.param("charset"));
    println(type.with_param("charset", "us-ascii").to_string());
    println(encoding::mime::type_by_extension("photo.JPG"));
    println(encoding::mime::sniff(string("\x89PNG\r\n\x1a\n")));
}
```

Output:

```text
text/html UTF-8
text/html; charset=us-ascii
image/jpeg
image/png
```

## See also

- [data_url](../data_url/README.md): a data: URL, its type and its bytes
- [email](../email/README.md): a mail's parts and their types
- [sgcl::encoding](../README.md)
