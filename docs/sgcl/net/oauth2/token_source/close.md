[sgcl](../../../README.md) › [net](../../README.md) › [oauth2](../README.md) › [token_source](README.md)

# sgcl::net::oauth2::token_source::close

```cpp
void close() const noexcept;
```

Ends the source's work, for this handle and every copy. It zeroes three things: the config's
[client secret](../config/README.md), its copy of the HTTP client's [credentials](../../http/credentials.md), and the
current token, access and refresh. Each is zeroed at once, or by the refresh using it on another thread as that refresh
ends.

After it, [token](token.md) and [refresh](refresh.md) answer an `oauth2::error` whose `transport()` is
`io::errc::closed`, and nothing is sent. The requests of every [client](client.md) made from the source answer
`io::errc::closed` too: the token they would send is gone.

The config's HTTP client is the program's, its default one too, since a program may make several sources of one
config that share its pool. Its idle connections are closed, and it stays usable. A refresh in flight through it ends
with its request, and the program closes that client itself. A second call does nothing more.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the idle connections of the config's HTTP client.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/oauth2.h>

using namespace sgcl;

int main() {
    net::oauth2::config c;
    c.client_id = "app";
    c.client_secret = "s3cret";
    c.endpoints.token = "http://127.0.0.1:1/token";
    auto source = c.source();  // client credentials: nothing sent yet
    source.close();            // the secret and the tokens zeroed
    println("{}", source.token().error().transport()->code() == io::errc::closed);
}
```

Output:

```text
true
```

## See also

- [config::source](../config/source.md)
- [sgcl::net::oauth2::token_source](README.md)
