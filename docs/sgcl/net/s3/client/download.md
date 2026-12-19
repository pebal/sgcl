[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::download, async_download

```cpp
expected<uint64_t, error> download(const string& bucket, const string& key, const string& path,    // (1)
                                   const get_options& o = {}) const;
async::task<expected<uint64_t, error>> async_download(string bucket, string key, string path,      // (2)
                                                      get_options o = {}) const noexcept;
```

An object saved to a file as its body comes, through `path + ".part"` renamed at its end: no half-written file is
left. With [get_options](../get_options.md)`::verify_checksum`, the body is checked against the object's
[checksum](../checksum.md) before the rename: bytes that differ leave no file.

`download` waits on the calling thread; a task awaits `async_download`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `path` | the file |
| `o` | as [get](get.md) takes them |

## Return value

The bytes written; the [error](../error/README.md), the file's among them.

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request; linear in the object.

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
    println("{}", s3.download("photos", "a.txt", "a.txt").value());
}
```

Output:

```text
5
```

## See also

- [get](get.md), [upload](upload.md)
- [client](README.md)
