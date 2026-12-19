[sgcl](../../README.md) › [encoding](../README.md) › [data_url](README.md)

# sgcl::encoding::data_url::parse

```cpp
static expected<data_url, error> parse(string_view text) noexcept;
```

A data: URL by the [rules](README.md#rules): `data:` in any case, the type up to the first `,`, then the bytes,
percent-decoded and, after `;base64`, decoded by the forgiving base64.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the URL |

## Return value

The URL, or the [error](../error/README.md) with its offset: `syntax` for a text that is not `data:` or has no
`,`; `invalid_character` for base64 with a character outside its alphabet, a `=` that is no padding, or a length
no bytes have.

## Complexity

Linear in the size of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto url = encoding::data_url::parse("DATA:;base64, SGVs bG8 ").value();
    println("{} [{}]", url.type().to_string(), url.text());
    for (const char* bad : {"data:text/plain", "http://example.com/", "data:;base64,a"}) {
        println(encoding::data_url::parse(bad).error().message());
    }
}
```

Output:

```text
text/plain; charset=US-ASCII [Hello]
offset 15: a data: URL without ','
offset 0: not a data: URL
offset 13: base64 of a length no bytes have
```

## See also

- [to_string](to_string.md)
- [mime::parse](../mime/parse.md)
- [sgcl::encoding::data_url](README.md)
