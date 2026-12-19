[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [config](README.md)

# sgcl::net::ssh::config::parse

```cpp
static expected<config, io::error> parse(string_view text, string_view name = "config");
```

A configuration of a text in ssh_config(5)'s form: a keyword (any case) and its arguments on each line, the two
parted by blanks or `=`, an argument in double quotes with its blanks, `#` at the start of a word the end of the
line. The files of `Include` lines are read now. A keyword ssh does not know is kept as it is.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the lines |
| `name` | what an error points at, before the line's number |

## Return value

The configuration. Or `net::errc::invalid_ssh_config`, its message naming the line (`config:3: Port is not a
port`): a quote left open, a `Host` or `Match` without its argument, a criterion `Match` does not know, a keyword
without a value, a `Port` that is not 1 to 65535, an `Include` nested past 16 files.

## Complexity

Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    auto good =
        net::ssh::config::parse("Host \"my host\" *.internal\n  User = alice  # a comment\n");
    println("{}", good->resolve("db.internal")->user);
    auto bad = net::ssh::config::parse("Host a\n  Port 99999\n");
    println("{}", bad.error().message());
}
```

Output:

```text
alice
ssh config config:2: Port is not a port: invalid ssh_config
```

## See also

- [load](load.md)
- [resolve](resolve.md)
- [config](README.md)
