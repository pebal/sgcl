[sgcl](../../README.md) › [async](../README.md) › [pool_error](README.md)

# sgcl::async::pool_error::message

```cpp
string message() const;
```

The text of the error: `"the pool is closed"`, `"timed out"`, or `"the resource could not be made"` with the failure's
text after a colon.

The failure's text, the factory's, goes in escaped: valid UTF-8 is kept as it is, and what a terminal or a log would
act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text — and bytes
that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the failure's text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", async::pool_error(async::pool_error::reason::closed).message());
    println("{}", async::pool_error(async::pool_error::reason::failed).message());
}
```

Output:

```text
the pool is closed
the resource could not be made
```

## See also

- [why](why.md): the reason
- [sgcl::async::pool_error](README.md)
