[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md)

# sgcl::net::grpc::code

```cpp
#include <sgcl/net/grpc/error.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    enum class code : int {
        ok = 0, cancelled = 1, unknown = 2, invalid_argument = 3, deadline_exceeded = 4,
        not_found = 5, already_exists = 6, permission_denied = 7, resource_exhausted = 8,
        failed_precondition = 9, aborted = 10, out_of_range = 11, unimplemented = 12,
        internal = 13, unavailable = 14, data_loss = 15, unauthenticated = 16
    };
}
```

`sgcl::net::grpc::code` is the code a gRPC call ends with, gRPC's status codes (Go's `codes.Code`), its numbers those
of the protocol's `grpc-status`. An [error](error/README.md) carries one; [to_string](to_string.md) gives its name.

| Value | Description |
|---|---|
| `ok` | the call ended well; never an error's code |
| `cancelled` | the call was cancelled: a stop of its own, the channel's close, the client's cancel on the server's side |
| `unknown` | an error with no better code: a status the client cannot read |
| `invalid_argument` | the request is wrong whatever the state of the system |
| `deadline_exceeded` | the deadline passed before the call ended |
| `not_found` | what the request names is not there; the health service's answer for an unknown service |
| `already_exists` | what the request would make is there already |
| `permission_denied` | the caller may not do it |
| `resource_exhausted` | a quota ran out, or a message is over its limit |
| `failed_precondition` | the system is not in the state the call needs |
| `aborted` | a conflict, as of a transaction |
| `out_of_range` | past the end of what is there |
| `unimplemented` | the method is not served; a coding or a kind of call the other side does not take |
| `internal` | the protocol broken: a message that does not decode, a response without its status; a handler's or a check's exception on the server |
| `unavailable` | the server cannot be reached, or the connection was lost: worth a retry |
| `data_loss` | data lost or corrupted for good |
| `unauthenticated` | the call has no valid credentials |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::error e(net::grpc::code::not_found, "no such user");
    println("{} {}", int(e.code()), net::grpc::to_string(e.code()));
}
```

Output:

```text
5 NOT_FOUND
```

## See also

- [error](error/README.md): a code with its text
- [to_string](to_string.md): a code's name
- [sgcl::net::grpc](README.md)
