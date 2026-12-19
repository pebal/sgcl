[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [known_hosts](README.md)

# sgcl::net::ssh::known_hosts::parse

```cpp
static expected<known_hosts, io::error> parse(string_view text, string_view name = "known_hosts") noexcept;
```

The set of a text in the file's format, of no file: [add](add.md) adds to the set alone. A line marked `@revoked` or
`@cert-authority` that does not read, or a line of another marker, refuses the text, as [load](load.md) refuses a
file; an unmarked line that does not read is passed over.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the lines |
| `name` | what an error points at, `"known_hosts"` by default (`known_hosts:3: …`) |

## Return value

The set. Or the [io::error](../../../io/error/README.md) `net::errc::invalid_known_hosts` of the first line that
refuses the text, as [load](load.md) gives it, `name` in place of the file's path.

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
    net::ssh::public_key key =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519.pub"));
    net::ssh::public_key other =
        net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519_enc.pub"));
    net::ssh::known_hosts hosts =
        net::ssh::known_hosts::parse("# a comment\nbroken line\nexample.com " + key.to_string());
    println("{} {}", hosts.size(), hosts.path().empty());
    auto refused = net::ssh::known_hosts::parse("example.com " + key.to_string() + "\n@revoke example.com " +
                                                other.to_string(), "hosts");
    println("{}", refused.error().message());
}
```

Output:

```text
1 true
ssh known_hosts hosts:2: a marker that is neither @revoked nor @cert-authority: invalid known_hosts
```

## See also

- [load](load.md)
- [sgcl::net::ssh::known_hosts](README.md)
