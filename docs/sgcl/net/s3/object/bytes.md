[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [object](README.md)

# sgcl::net::s3::object::bytes, async_bytes

```cpp
expected<vector<byte>, error> bytes() const;                                // (1), from net::mixin::message_body
async::task<expected<vector<byte>, error>> async_bytes() const noexcept;    // (2)
```

The body read whole as bytes. `bytes` waits on the calling thread; a task awaits `async_bytes`.

(1) comes from [net::mixin::message_body](../../mixin/message_body/bytes.md), the form for a thread: (2) waited for.

## Parameters

None.

## Return value

The bytes; the transport's [error](../error/README.md) when the body breaks off.

## Complexity

Linear in the body.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    s3.put("photos", "a.txt", "hello").value();
    println("{}", s3.get("photos", "a.txt")->bytes()->size());
}
```

Output:

```text
5
```

## See also

- [object](README.md)
