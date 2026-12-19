[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::message

```cpp
string message() const;
```

The error as one text: the code, the message and the status, `"NoSuchKey: The specified key does not exist. (404)"`; the transport's own message for a failure of the transport.

The code and the message, the server's text, go in escaped: valid UTF-8 is kept as it is, and what a terminal or a
log would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text —
and bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the length of the code and the message, or of the transport's message.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::error e("NoSuchKey", "The specified key does not exist.", 404);
    println("{}", e.message());
}
```

Output:

```text
NoSuchKey: The specified key does not exist. (404)
```

## See also

- [error](README.md)
