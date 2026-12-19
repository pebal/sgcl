[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [problem](README.md)

# sgcl::net::http::problem::to_json

```cpp
string to_json(int status = 0) const;
```

Returns the text of the problem as `application/problem+json` (RFC 9457 §3): compact JSON of `type`, `title`, `status`,
`detail` and `instance` in that order, each one that is not empty, then the members of `extensions`. The `type` is
`about:blank` when empty, and the title of `about:blank` the status's [reason](../reason.md) when empty. The `status`
member is the argument, or the problem's own `status` when the argument is 0, and none when both are 0.

## Parameters

| Parameter | Description |
|---|---|
| `status` | the status the body states; 0: the problem's own |

## Return value

The JSON text.

## Complexity

Linear in the problem's members.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::problem p{.detail = "The order 7 is not there."};
    println("{}", p.to_json(404));
    p.status = 410;
    println("{}", p.to_json());
}
```

Output:

```text
{"type":"about:blank","title":"Not Found","status":404,"detail":"The order 7 is not there."}
{"type":"about:blank","title":"Gone","status":410,"detail":"The order 7 is not there."}
```

## See also

- [to_xml](to_xml.md): the XML form
- [parse](parse.md): the text read back
- [sgcl::net::http::problem](README.md)
