[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [problem](README.md)

# sgcl::net::http::problem::to_xml

```cpp
string to_xml(int status = 0) const;
```

Returns the text of the problem as `application/problem+xml`, RFC 9457 Appendix B: a `<problem>` element in the
namespace `urn:ietf:rfc:7807` with an element for each standard member that is not empty (the same members and defaults
as [to_json](to_json.md)), then each extension as an element of its name: an object's members as elements, an array's
values as `<i>` elements, a scalar as text. A member whose name is not an ASCII NCName (letters, digits, `_`, `-`,
`.`, not beginning with a digit, `-` or `.`, nor with `xml` in any case) is left out, and so are the control characters
XML has no place for.

## How it works

The extensions are walked with a stack of their own, never by recursion: a problem may carry a peer's document of any
depth.

## Parameters

| Parameter | Description |
|---|---|
| `status` | the status the body states; 0: the problem's own |

## Return value

The XML text, its declaration first.

## Complexity

Linear in the problem's members.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::problem p{.title = "Your request parameters didn't validate.",
                         .extensions = encoding::json::parse(
                             R"({"invalid-params": [{"name": "age"}], "a:b": 1})").value()};
    println("{}", p.to_xml(400));
}
```

Output:

```text
<?xml version="1.0" encoding="UTF-8"?>
<problem xmlns="urn:ietf:rfc:7807"><type>about:blank</type><title>Your request parameters didn't validate.</title><status>400</status><invalid-params><i><name>age</name></i></invalid-params></problem>
```

## See also

- [to_json](to_json.md): the JSON form
- [sgcl::net::http::problem](README.md)
