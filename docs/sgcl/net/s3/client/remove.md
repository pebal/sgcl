[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::remove, async_remove

```cpp
expected<void, error> remove(const string& bucket, const string& key,                             // (1)
                             const string& version_id = {}) const;
expected<vector<error>, error> remove(const string& bucket, const vector<string>& keys) const;    // (2)
async::task<expected<void, error>> async_remove(string bucket, string key,                        // (3)
                                                string version_id = {}) const noexcept;
async::task<expected<vector<error>, error>> async_remove(string bucket,                           // (4)
                                                         vector<string> keys) const noexcept;
```

- (1), (3) An object removed (DeleteObject): in a versioned bucket a delete marker made, or a version removed when
  one is named. Removing what is not there is no error.
- (2), (4) Many removed (DeleteObjects, a thousand a request, Quiet): the errors of the keys not removed, each its
  [resource](../error/resource.md) the key.

`remove` waits on the calling thread; a task awaits `async_remove`.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `version_id` | a version to remove; empty: the current object |
| `keys` | the keys |

## Return value

- (1), (3) Nothing; the [error](../error/README.md).
- (2), (4) The keys' errors (empty when every one went); the request's error.

After [close](close.md), an [error](../error/README.md) whose transport error is `io::errc::closed`, before any
request is sent.

## Complexity

One request; (2), (4) one a thousand keys.

## Exceptions

- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3–4) None.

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
    s3.put("photos", "a.txt", "x").value();
    s3.put("photos", "b.txt", "x").value();
    println("{}", s3.remove("photos", vector<string>{"a.txt", "b.txt"})->size());
    println("{}", s3.list("photos")->objects.size());
}
```

Output:

```text
0
0
```

## See also

- [list_versions](list_versions.md)
- [client](README.md)
