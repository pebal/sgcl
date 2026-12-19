[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a signer: false for a default-constructed one, on which every other operation but `==`
throws `std::logic_error`.

## Parameters

None.

## Return value

`true` for a signer.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::dkim::signer s;
    println("{}", bool(s));
    s = net::dkim::signer::generate({.domain = "example.com", .selector = "s1"},
                                    net::dkim::algorithm::ed25519_sha256);
    println("{} {}", bool(s), s.domain());
}
```

Output:

```text
false
true example.com
```

## See also

- [(constructor)](signer.md)
- [signer](README.md)
