[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::server_options

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct server_options {
        vector<s3::key> keys;
        function<bool(const request_info&)> authorize;
        bool allow_anonymous = false;
        string region = string("us-east-1");
        string domain;
        uint64_t max_object = uint64_t(5) << 40;
        uint64_t max_part = uint64_t(5) << 30;
        optional<crypto::secret_bytes> master_key;
        bool encrypt_all = false;
        function<async::task<>(const event&)> on_event;
        size_t event_queue = 1024;
        bool block_when_full = true;
        duration lifecycle_interval = hour;
        duration clock_skew = 15 * minute;
        vector<string> cors_origins;
        function<void(const string&)> on_error;
        size_t max_uploads = 10000;
        size_t max_uploads_per_key = 1000;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::server_options` is how a [server](server/README.md) works. A request goes through its signature
(SigV4 or a presigned URL, under the secret of one of `keys`), its key's permissions, then `authorize` when the
program sets it; an unsigned one is refused unless `allow_anonymous`, and then only what `authorize` allows. A
`master_key` moves into the options (it is a [secret_bytes](../../crypto/secret_bytes/README.md)), so the options
are moved, not copied, when they hold one.

## Member objects

| Member | Description |
|---|---|
| `keys` | the access keys and their permissions ([key](key.md)); each with a secret, an empty one refused by the [server](server/server.md) |
| `authorize` | asked after the key's permissions with a [request_info](request_info.md): `false` answers 403 AccessDenied; none: the keys alone decide |
| `allow_anonymous` | unsigned requests go to `authorize` with an empty access key; `false` by default |
| `region` | the region signatures must name; `us-east-1` by default |
| `domain` | virtual-hosted buckets: `<bucket>.<domain>` is the bucket's host (`s3.example.com`); empty by default: path style only |
| `max_object` | the largest object, 5 TB by default (`EntityTooLarge`) |
| `max_part` | the largest part, 5 GB by default |
| `master_key` | 32 bytes wrapping each SSE-S3 object's data key; none by default: SSE-S3 refused with 501 |
| `encrypt_all` | every object written with SSE-S3 (needs `master_key`) |
| `on_event` | each [event](event.md), awaited in order in the server's own task; one that throws is told to `on_error` and the next event goes on; none by default |
| `event_queue` | the events held between the writes and the program; 1024 by default |
| `block_when_full` | a full queue holds the writes back; `false`: an event past it dropped and counted ([server::events_dropped](server/events_dropped.md)) |
| `lifecycle_interval` | how often the lifecycle rules are applied; an hour by default |
| `clock_skew` | how far X-Amz-Date may be from now; 15 minutes by default |
| `cors_origins` | the origins of browsers allowed (`"https://app.example.com"`, `"*"`): CORS fields and preflights answered; empty by default: no CORS |
| `on_error` | `on_event`'s exception, told with the exception's `what()` (a constant text for an exception that is no `std::exception`); empty by default: a line on stderr |
| `max_uploads` | a bucket's unfinished multipart uploads at most: a CreateMultipartUpload past them is answered 503 SlowDown; one that completes, aborts or expires (a lifecycle's `abort_multipart_days`) gives its place back; 10000 by default; zero: none |
| `max_uploads_per_key` | one access key's unfinished uploads in a bucket at most, the anonymous callers counted as one client: past it 503 SlowDown, as past `max_uploads`, so that one key holder cannot take every place of a bucket; an upload counts for the key that began it; a key's row in its bucket's table 64 bytes while it has an upload ([server](server/README.md#how-it-works)); 1000 by default, a tenth of `max_uploads`; zero: none |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    crypto::secret_bytes master(32);
    crypto::random::fill(master);
    so.master_key = std::move(master);
    so.encrypt_all = true;
    net::s3::server store(net::s3::storage::memory(), so);
    println("{}", store.events_dropped());
}
```

Output:

```text
0
```

## See also

- [server](server/README.md), [key](key.md)
- [s3](README.md)
