[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [problem](README.md)

# sgcl::net::http::problem::parse

```cpp
static expected<problem, encoding::error> parse(string_view text) noexcept;
```

Reads a problem from the JSON text of `application/problem+json`, what a client of an API received (RFC 9457 §3): the
standard members into their fields, every other member into `extensions`. A standard member of the wrong type (a
`title` that is a number, a `status` that is not an integer from 100 to 999) is ignored, as §3.1 says, and the field
keeps its default.

The text is read where it lies and not kept: it is taken as a [string_view](../../../core/aliases.md), which every text
converts to, so a literal or a `std::string` is not made a `string` at the call. A text built per call, a document's
node, gives its `.as_string()` at the call.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the body |

## Return value

The problem, or the [error](../../../encoding/error/README.md) of a text that is not JSON;
`encoding::errc::type_mismatch` for JSON that is not an object.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    auto p = net::http::problem::parse(R"({"type": "https://example.com/probs/out-of-credit",
                                           "title": 7, "status": 403, "balance": 30})").value();
    println("{} | {} | {} | {}", p.type, p.title.empty(), p.status,
            p.extensions["balance"].as_int(0));
    println("{}", net::http::problem::parse("[1, 2]").has_value());
}
```

Output:

```text
https://example.com/probs/out-of-credit | true | 403 | 30
false
```

## See also

- [to_json](to_json.md): the text written
- [sgcl::net::http::problem](README.md)
