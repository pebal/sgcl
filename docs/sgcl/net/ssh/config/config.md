[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [config](README.md)

# sgcl::net::ssh::config::config

```cpp
config();                       // (1)
config(const config& other);    // (2)
```

1. A configuration of no lines: every host resolves to itself, on port 22, as the local user.
2. The same configuration: a copy shares the lines read.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the configuration to share |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::config none;
    auto h = none.resolve("example.com");
    println("{}:{} {}", h->host_name, h->port, h->proxy_jump.size());
}
```

Output:

```text
example.com:22 0
```

## See also

- [load](load.md)
- [parse](parse.md)
- [config](README.md)
