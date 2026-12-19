[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::presign_get

```cpp
expected<string, error> presign_get(string_view bucket, string_view key,
                                    duration expires = 15 * minute) const;
```

A URL that reads (GET) the object without credentials until it expires: the query of [sigv4::presign](../../sigv4/presign.md) under the client's credentials and region. A browser or a program without keys uses it as it is.

## Parameters

| Parameter | Description |
|---|---|
| `bucket` | the bucket |
| `key` | the key |
| `expires` | how long it is good for, 1 second to 7 days (604 800 seconds); 15 minutes by default |

## Return value

The URL; or the [error](../error/README.md) `InvalidObjectName` for a key that is not 1 to 1024 bytes or holds a
segment "." or ".." (as every other call of the client checks it), or `InvalidBucketName` for a bucket that is not
3 to 63 lower-case letters, digits, '.' and '-', a letter or a digit at both ends, without "..", not an IPv4 address
(four runs of digits between three dots), as [create_bucket](create_bucket.md) checks it: such a name would make the
URL of another object or another host; an error whose transport error is `io::errc::closed` after
[close](close.md).

## Complexity

Linear in the URL.

## Exceptions

`std::invalid_argument` ("s3::client::presign_get: expires outside 1 s .. 7 days") when `expires` is under 1 second or over
7 days, before the bucket and the key are checked.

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
    net::http::client anyone;
    println("{}", anyone.get(s3.presign_get("photos", "a.txt").value())->text().value());
    println("{}", s3.presign_get("photos", "../private/b.txt").error().code());
}
```

Output:

```text
hello
InvalidObjectName
```

## See also

- [sigv4::presign](../../sigv4/presign.md)
- [client](README.md)
