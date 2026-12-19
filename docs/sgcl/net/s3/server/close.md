[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::close

```cpp
void close() const;
```

The lifecycle's timer stopped and the events' queue closed: what is queued is still delivered, then the events' task
ends. The server's work with its keys ends too: the secrets of its copies of the [keys](../key.md) are zeroed (those
of the program's [server_options](../server_options.md) are the program's) and the server knows no key. Requests are
still answered: a signed one is refused 403 InvalidAccessKeyId, whatever secret signed it, the empty one included; an
unsigned one is answered as before (served when `allow_anonymous` lets it). The master key of SSE-S3 is zeroed too,
at once or by the last wrap or unwrap of a data key running beside the call, as it ends: an SSE-S3 write or read that
still reaches the server (an unsigned one that `allow_anonymous` lets in) is answered 403 AccessDenied, "The server is
closed: its SSE-S3 master key is zeroed.", which a client does not retry.

## Parameters

None.

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server store(net::s3::storage::memory(), {});
    auto events = store.events();
    store.close();
    println("{}", events.receive().wait().has_value());
}
```

Output:

```text
false
```

## See also

- [events](events.md)
- [server](README.md)
