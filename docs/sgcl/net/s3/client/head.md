[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::head, async_head

```cpp
expected<object_info, error> head(const string& bucket, const string& key,                  // (1)
                                  const get_options& o = {}) const;
async::task<expected<object_info, error>> async_head(string bucket, string key,             // (2)
                                                     get_options o = {}) const noexcept;
```

What describes an object, without its body (HeadObject).

`head` waits on the calling thread; a task awaits `async_head`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `o` | the conditions, the version, the SSE-C key |

## Return value

The [object_info](../object_info.md); `NoSuchKey`, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request.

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
    s3.put("photos", "a.txt", "hello", {.content_type = "text/x-note"}).value();
    auto i = s3.head("photos", "a.txt").value();
    println("{} {}", i.size, i.content_type);
}
```

Output:

```text
5 text/x-note
```

## See also

- [get](get.md)
- [client](README.md)
