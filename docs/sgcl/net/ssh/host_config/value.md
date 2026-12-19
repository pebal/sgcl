[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [host_config](README.md)

# sgcl::net::ssh::host_config::value

```cpp
optional<string> value(string_view keyword) const noexcept;
```

The first value the configuration set for `keyword` (any case), as written: for the keywords the struct has no
member of (`ServerAliveInterval`, `StrictHostKeyChecking`, `UserKnownHostsFile`…).

## Parameters

| Parameter | Description |
|---|---|
| `keyword` | the keyword, in any case |

## Return value

The value; `nullopt` when the configuration sets none for the host.

## Complexity

Linear in the keywords set.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    auto c = net::ssh::config::parse("Host *\n  StrictHostKeyChecking accept-new\n");
    auto h = c->resolve("x");
    println("{}", *h->value("StrictHostKeyChecking"));
    println("{}", h->value("ForwardAgent").has_value());
}
```

Output:

```text
accept-new
false
```

## See also

- [host_config](README.md)
