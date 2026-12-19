[sgcl](../../../README.md) › [net](../../README.md) › [acme](../README.md) › [client](README.md)

# sgcl::net::acme::client::close

```cpp
void close() const noexcept;
```

Ends the client's work, for this handle and every copy:

- its copy of the [credentials](../../http/credentials.md) of `options::http` is zeroed, at once or by the request
  using them on another thread as that request ends, and the protection spaces the client's pool kept for them after
  a 401 are dropped;
- the nonces it kept for its next requests are dropped, and a nonce the answer of a request in flight brings after
  it is not kept.

A request after it answers an `io::error` of `io::errc::closed` before anything is sent. The account key is the
program's handle, with a [close](../account_key/close.md) of its own, and stays open.

The HTTP client of `options::http` is the program's, the default one too: a program may make several clients of one
options value, and their copies share one pool. Its idle connections are closed, and it stays usable. A request in
flight through it ends with its exchange, and the program closes that client itself. A second call does nothing more.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the idle connections of the HTTP client and in its protection spaces.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/acme.h>

using namespace sgcl;

int main() {
    net::acme::client ca("http://127.0.0.1:1/directory", net::acme::account_key());
    ca.close();
    println("{}", ca.directory().error().code() == io::errc::closed);
}
```

Output:

```text
true
```

## See also

- [sgcl::net::acme::client](README.md)
