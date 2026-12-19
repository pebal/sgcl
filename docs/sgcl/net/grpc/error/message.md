[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [error](README.md)

# sgcl::net::grpc::error::message

```cpp
string message() const;
```

Returns the error as a line: the [code's name](../to_string.md), a colon and the text, `NOT_FOUND: no such user`;
the name alone when there is no text. What the error types of the library give for a log.

The text, the peer's `grpc-message`, goes in escaped: valid UTF-8 is kept as it is, and what a terminal or a log
would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text — and
bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The line.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    println("{}", net::grpc::error(net::grpc::code::permission_denied, "admins only").message());
    println("{}", net::grpc::error(net::grpc::code::internal, "").message());
}
```

Output:

```text
PERMISSION_DENIED: admins only
INTERNAL
```

## See also

- [description](description.md): the text alone
- [sgcl::net::grpc::error](README.md)
