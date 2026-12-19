[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [known_hosts](README.md)

# sgcl::net::ssh::known_hosts::load

```cpp
static expected<known_hosts, io::error> load(const string& path = default_path()) noexcept;
```

The set of a file, by default the user's `~/.ssh/known_hosts`; a file that is not there is an empty set, which
[add](add.md) creates. A line marked `@revoked` or `@cert-authority` whose host patterns, hashed name or key does not
read refuses the file, and so does a line of a marker that is neither: passed over, a broken `@revoked` line would
leave its key trusted by the file's other lines, and a misspelt `@revoked` the key it names. An unmarked line that does
not read (a key of a kind not read here, a broken line) is passed over, as OpenSSH passes it, and so is a marked line
of a well-formed key of a kind not read here (`ssh-dss`, a security key's): [check](check.md) never accepts such a
key, so its revocation or its authority decides nothing. OpenSSH passes every such line over, a debug line at most;
Go's `knownhosts` refuses the file for any line it cannot read.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |

## Return value

The set. Or `net::errc::invalid_known_hosts` for the first line that refuses the file, the error's path the file's
and the line's number with what it is (`/home/u/.ssh/known_hosts:3: a @revoked line whose key does not read`), no
byte of the line; or the [io::error](../../../io/error/README.md) of the file (`EACCES` …), but `ENOENT`: a file whose reads
wait on the reactor (a device; on macOS a socket opened by its `/dev/fd/N`; elsewhere a FIFO) where the reactor's
thread cannot be made is the error of its read, op `read`, with the code of that refusal; `file_too_large` for a file
longer than a string holds (4 GiB).

## Complexity

Linear in the file.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;

int main() {
    net::ssh::public_key key = net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519.pub"));
    net::ssh::public_key other = net::ssh::public_key::parse(io::read_text("tests/net/ssh/testdata/ed25519_enc.pub"));
    net::ssh::known_hosts hosts = net::ssh::known_hosts::load("known_hosts");  // not there yet
    hosts.add("example.com:2222", key);
    net::ssh::known_hosts again = net::ssh::known_hosts::load("known_hosts");
    println("{} {}", again.size(), again.check("example.com:2222", key).has_value());
}
```

Output:

```text
1 true
```

## See also

- [add](add.md), [default_path](default_path.md)
- [sgcl::net::ssh::known_hosts](README.md)
