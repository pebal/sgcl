[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [error](README.md)

# sgcl::net::grpc::error::error

```cpp
error() noexcept;                                                                        // (1)
error(grpc::code c, const string& description) noexcept;                                 // (2)
error(grpc::code c, const string& description, const vector<byte>& details) noexcept;    // (3)
```

1. An error of the code `unknown`, with no text.
2. An error of the code `c` and the text `description`: what a handler returns to end its call with them. The text
   goes as `grpc-message`, percent-encoded on the wire where it is not printable ASCII, and comes back as it was.
3. The same with details: the bytes of a `google.rpc.Status` (its code, its message and its `Any` details, Google's
   error model), sent as `grpc-status-details-bin`.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the code; `ok` is not an error's |
| `description` | the text |
| `details` | the bytes of the details |

## Complexity

Linear in the text and the details.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::error none;
    net::grpc::error busy(net::grpc::code::unavailable, "try again in 2 s");
    println("{}", none.message());
    println("{}", busy.message());
}
```

Output:

```text
UNKNOWN
UNAVAILABLE: try again in 2 s
```

## See also

- [code](code.md), [description](description.md), [details](details.md)
- [sgcl::net::grpc::error](README.md)
