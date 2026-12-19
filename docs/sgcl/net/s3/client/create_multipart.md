[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::create_multipart, async_create_multipart

```cpp
expected<string, error> create_multipart(const string& bucket, const string& key,                  // (1)
                                         const put_options& o = {}) const;
async::task<expected<string, error>> async_create_multipart(string bucket, string key,             // (2)
                                                            put_options o = {}) const noexcept;
```

A multipart upload begun (CreateMultipartUpload), with the fields and the encryption of the object it will make. [put](put.md) and [upload](upload.md) do all of this by themselves; by hand, parts may come from several processes.

`create_multipart` waits on the calling thread; a task awaits `async_create_multipart`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `o` | the fields stored, the encryption |

## Return value

The upload's id; the [error](../error/README.md).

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
    auto id = s3.create_multipart("photos", "big.bin").value();
    println("{}", !id.empty());
}
```

Output:

```text
true
```

## See also

- [upload_part](upload_part.md), [complete_multipart](complete_multipart.md)
- [client](README.md)
