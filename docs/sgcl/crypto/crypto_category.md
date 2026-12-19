[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::crypto_category

```cpp
#include <sgcl/crypto/error.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto {
    const std::error_category& crypto_category() noexcept;
}
```

Returns the `std::error_category` of the module's codes, one object for the whole program: its `name()` is
`"crypto"`, and its `message(c)` the words of the code [errc](errc.md) `c` — `"message authentication failed"`,
`"invalid key"`, `"invalid signature"`, `"malformed data"`, `"unsupported algorithm or parameter"`,
`"verification failed"`, `"expired"`, `"not yet valid"`, `"not found"`, `"the system's keyring is unavailable"`,
`"the key was closed"`, and `"unknown crypto error"` for a value outside the list. It is what
[make_error_code](make_error_code.md) puts in a `std::error_code`, and what an [error](error/README.md)'s
[message](error/message.md) says when the error has no text of its own.

## Parameters

None.

## Return value

The category, a reference to an object that lives as long as the program.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    const std::error_category& category = crypto::crypto_category();
    println("{}", category.name());
    for (int c : range(1, 13)) {
        println("{}: {}", c, category.message(c));
    }
}
```

Output:

```text
crypto
1: message authentication failed
2: invalid key
3: invalid signature
4: malformed data
5: unsupported algorithm or parameter
6: verification failed
7: expired
8: not yet valid
9: not found
10: the system's keyring is unavailable
11: the key was closed
12: unknown crypto error
```

## See also

- [make_error_code](make_error_code.md): a code in this category
- [errc](errc.md): the codes
- [error](error/README.md): the error of the module
