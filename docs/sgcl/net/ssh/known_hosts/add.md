[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [known_hosts](README.md)

# sgcl::net::ssh::known_hosts::add

```cpp
expected<void, io::error> add(string_view address, const ssh::public_key& key,
                              bool hashed = false) const noexcept;
```

A line for the host at `address` and its key added to the set, and appended to the file the set was loaded from (made,
with mode 0600, when it is not there): what ssh does when the user accepts a new host. The name is written in lower
case, as ssh looks a host up; hashed, as `ssh-keygen -H` writes it (`|1|salt|HMAC-SHA1` of the name in lower case),
so that the file does not list the hosts.

## Parameters

| Parameter | Description |
|---|---|
| `address` | the host, `"host:port"` or `"host"` |
| `key` | its key |
| `hashed` | the name written hashed |

## Return value

Nothing; or the [io::error](../../../io/error/README.md) of the file, `net::errc::invalid_address` for an address
that is neither form. The host is added to the set only once its line is written. A file whose write waits on the
reactor (a device; on macOS a socket opened by its `/dev/fd/N`; elsewhere a FIFO) where the reactor's thread cannot
be made is the error of the write, op `write`, with the code of that refusal, the file closed.

## Complexity

Linear in the line.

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
    net::ssh::known_hosts hosts = net::ssh::known_hosts::load("known_hosts");
    hosts.add("example.com", key);
    hosts.add("secret.example.com", other, true);
    print("{}", io::read_text("known_hosts")->substr(0, 12));
    net::ssh::known_hosts reread = net::ssh::known_hosts::load("known_hosts");
    println("{}", reread.check("secret.example.com", other).has_value());
}
```

Output:

```text
example.com true
```

## See also

- [check](check.md)
- [to_string](to_string.md)
- [sgcl::net::ssh::known_hosts](README.md)
