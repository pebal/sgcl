[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [private_key](README.md)

# sgcl::net::ssh::private_key::with_comment

```cpp
private_key with_comment(string_view comment) const;
```

The same key with another comment: a new handle, the key's bytes copied into its own unmanaged block, zeroed by the
new handle's [close](close.md): closing one of the two keys leaves the other open.

## Parameters

| Parameter | Description |
|---|---|
| `comment` | the new comment |

## Return value

The key with the comment.

## Complexity

Constant (an RSA key's words copied: linear in its size).

## Exceptions

`std::logic_error` when the handle is empty (default-constructed), and after [close](close.md).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::private_key key = net::ssh::private_key::generate().with_comment("deploy@ci");
    println("{}", key.public_key().comment());
}
```

Output:

```text
deploy@ci
```

## See also

- [comment](comment.md)
- [sgcl::net::ssh::private_key](README.md)
