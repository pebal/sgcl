[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [config](README.md)

# sgcl::net::ssh::config::load

```cpp
static expected<config, io::error> load();                    // (1)
static expected<config, io::error> load(string_view path);    // (2)
```

1. The user's configuration, `~/.ssh/config`: an empty configuration when there is none.
2. A file of the program's, an error when it cannot be read.

The files its `Include` lines name are read now, relative to `~/.ssh`. The file's lines are read as
[parse](parse.md) reads them.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |

## Return value

The configuration. Or the [io::error](../../../io/error/README.md) of the read (for (1), any but the file's absence),
or [parse](parse.md)'s `net::errc::invalid_ssh_config`.

## Complexity

Linear in the lines read.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    io::write_file("my_config", "Host db\n    HostName 10.1.0.7\n    Port 2200\n");
    net::ssh::config c = net::ssh::config::load("my_config");
    println("{}", c.resolve("db")->port);
    println("{}", net::ssh::config::load("none_here").error().message());
}
```

Output:

```text
2200
open none_here: No such file or directory
```

## See also

- [parse](parse.md)
- [config](README.md)
