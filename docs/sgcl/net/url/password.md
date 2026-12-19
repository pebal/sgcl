[sgcl](../../README.md) › [net](../README.md) › [url](README.md)

# sgcl::net::url::password

```cpp
string password() const noexcept;
```

The password, escaped as the URL writes it. Go keeps it in `URL.User`. It is the program's text: the mail and small
clients — imap, pop3, smtp, mqtt, nats, ldap, webdav, amqp — decode a `user:password@` of a URL straight into a
[crypto::secret_text](../../crypto/secret_text/README.md) and keep no string of it in their states.

## Parameters

None.

## Return value

The password, or the empty string when there is none.

## Complexity

Linear in the length of the part.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::url u("https://joe:s3cret@example.com/");
    println("{} {}", u.username(), u.password());
}
```

Output:

```text
joe s3cret
```

## See also

- [username](username.md): the user name
- [with_password](with_password.md): another password
- [sgcl::net::url](README.md)
