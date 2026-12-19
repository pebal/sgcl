[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::data_url

```cpp
#include <sgcl/encoding/mime.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class data_url;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::data_url` is a `data:` URL of [RFC 2397](https://www.rfc-editor.org/rfc/rfc2397), the bytes of a
file inside the URL itself, `data:image/png;base64,iVBORw0KGgo=`: its media type, a [mime](../mime/README.md), and
its bytes. Immutable, one word shared by copying. It is read as browsers read one, by the data: URL processor of
[WHATWG Fetch](https://fetch.spec.whatwg.org/#data-urls); Go's standard library has none.

## Rules

- **Read leniently, as Fetch reads**: the scheme in any case, the fragment dropped, white space around trimmed; the
  bytes percent-decoded (a `%` without two hexadecimal digits is itself), and after `;base64` decoded by the forgiving
  base64 (white space ignored, the padding optional, the bits past the last byte ignored).
- **The type**: a URL that names none (`data:,x`, `data:;charset=x,y` takes `text/plain`), or one
  [mime::parse](../mime/parse.md) refuses, is `text/plain;charset=US-ASCII`.
- **Written** with its type without white space, a value that is not a token percent-encoded, and the bytes in
  base64.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](data_url.md) | a URL of a type and bytes, or read from text |
| [parse](parse.md) | a data: URL (static) |
| [to_string](to_string.md) | the URL |

#### Observers

| Function | Description |
|---|---|
| [type, bytes, text](type.md) | the media type, the bytes, the bytes as text |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto url = encoding::data_url::parse("data:text/plain;charset=utf-8,Hello%2C%20world").value();
    println("{} [{}]", url.type().to_string(), url.text());
    println(url.to_string());
}
```

Output:

```text
text/plain; charset=utf-8 [Hello, world]
data:text/plain;charset=utf-8;base64,SGVsbG8sIHdvcmxk
```

## See also

- [mime](../mime/README.md): the media type
- [base64](../base64/README.md): the bytes of a URL in base64
- [sgcl::encoding](../README.md)
