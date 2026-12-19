[sgcl](../../../README.md) › [net](../../README.md) › [oauth2](../README.md) › [error](README.md)

# sgcl::net::oauth2::error::message

```cpp
string message() const noexcept;
```

The error as one line: `code: description`, the code alone when there is no description, the
[io::error](../../../io/error/README.md)'s message for a failure of the exchange.

The code and the description, the server's text, go in escaped: valid UTF-8 is kept as it is, and what a terminal or
a log would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text —
and bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The line.

## Complexity

Linear in the length of the code and the description, or of the transport's message.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/oauth2.h>

using namespace sgcl;

int main() {
    println("{}", net::oauth2::error("access_denied", "the user said no").message());
    println("{}", net::oauth2::error("slow_down", "").message());
}
```

Output:

```text
access_denied: the user said no
slow_down
```

## See also

- [error](README.md)
