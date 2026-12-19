[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::get, async_get

```cpp
expected<object, error> get(const string& bucket, const string& key,                  // (1)
                            const get_options& o = {}) const;
async::task<expected<object, error>> async_get(string bucket, string key,             // (2)
                                               get_options o = {}) const noexcept;
```

An object read (GetObject): what describes it and its body as a stream, of a range its bytes alone, under conditions, of a version, with the SSE-C key.

`get` waits on the calling thread; a task awaits `async_get`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `o` | the range, the conditions, the version, the SSE-C key ([get_options](../get_options.md)) |

## Return value

The [object](../object/README.md); `NoSuchKey`, `NoSuchBucket`, `NotModified` (304), `PreconditionFailed`, `InvalidRange`, `AccessDenied`, the [error](../error/README.md).

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request; the body as it is read.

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
    s3.put("photos", "a.txt", "Hello, S3!").value();
    auto o = s3.get("photos", "a.txt", {.range = net::s3::byte_range{0, 4}}).value();
    println("{}", o.text().value());
}
```

Output:

```text
Hello
```

## See also

- [object](../object/README.md), [head](head.md), [download](download.md)
- [client](README.md)
