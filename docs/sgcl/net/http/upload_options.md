[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::upload_options

```cpp
#include <sgcl/net/http/uploads.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct upload_options {
        string prefix = "/uploads/";
        uint64_t max_size = uint64_t(16) << 30;
        duration expire = std::chrono::hours(24);
        size_t max_uploads = 10000;
        bool tus = true;
        bool ietf = true;
        function<decision<void>(const request&, uint64_t declared_size)> admit_upload;
        function<void(const string& id, const string& name_in_storage, uint64_t size)> on_complete;
        bool sync = true;
        size_t max_uploads_per_client = 1000;
        duration expire_empty = std::chrono::minutes(10);
        function<void(const string&)> on_error;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::upload_options` is how an [uploads](uploads/README.md) server takes resumable uploads: its URLs, its
bounds, the protocols, the program's two hooks, and where its storage's exceptions are told. A plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `prefix` | the URL path of the creations; an upload's URL is the prefix and its id. `/uploads/` by default |
| `max_size` | the most an upload may declare or reach, `Tus-Max-Size` and `Upload-Limit`'s `max-size`; past it, 413. 16 GiB by default |
| `expire` | an unfinished upload is removed after this long without an append (`Upload-Expires`, `Upload-Limit`'s `max-age`), one that has received no byte after `expire_empty`; 24 hours by default |
| `max_uploads` | the unfinished uploads at once (a further creation is 503), and as many complete ones kept for their HEAD and the replay of their final answer, the oldest given up past it, whoever made them; 10 000 by default. A client's own share is `max_uploads_per_client` |
| `tus` | tus 1.0 taken; `true` by default |
| `ietf` | the IETF draft taken (interop version 10, and 6 for tusd's clients); `true` by default |
| `admit_upload` | whether an upload may be made, of the request and its declared size (0 when deferred): authentication, quotas. A deny answers its code, 403 when it gives none; none, the default: every upload |
| `on_complete` | a whole upload: its id, its file's name in the storage and its size. It runs in the request of the last append, before its answer; the program takes the file here (renaming it away is safe: no DELETE or eviction removes it while this runs) or copies it. What is left in the storage is removed at the expiry, or sooner when `max_uploads` later uploads, any client's, have completed. A throw goes on to the server's recovery (a 500); the upload stays complete and usable |
| `sync` | an acknowledged offset is durable: each append's data and its record are synced before its answer (one drive flush an append). `false`: written, not waited for, so a crash may lose acknowledged bytes; tusd's way, about twice the throughput on macOS. `true` by default |
| `max_uploads_per_client` | the unfinished uploads of one client at once, so that one client cannot fill the table: past it that client's creation is 503 with `Retry-After: 60`, as past `max_uploads`, while other clients go on creating. The client is [request::authenticated_user](request/authenticated_user.md) where an authentication middleware set one, else the remote address as the request carries it, after [real_ip](real_ip/README.md) where the program uses it: behind a proxy without `real_ip` every client is the proxy, one share. 0 counts as 1; a share at or past `max_uploads` leaves the refusal to that bound. 1000 by default, a tenth of `max_uploads`' default |
| `expire_empty` | an unfinished upload that has received no byte is removed after this long instead of `expire`, its slot and its client's share given back; its first acknowledged byte gives it the full `expire`, and a zero-length upload, whole at its creation, is kept the full `expire`. `Upload-Expires` and `Upload-Limit`'s `max-age` of an empty upload say the shorter time. Zero, or a time at or past `expire`: `expire`. 10 minutes by default: a tus client continues a cut first append within seconds, and one that comes back later gets 404 and creates the upload again, losing no byte |
| `on_error` | a removal of an upload's files that the storage (a file system of the program's) threw on, in the expiry's sweep or a request, told with the upload's id and the exception's `what()` (a constant text for an exception that is no `std::exception`); the sweep and the request go on. Empty by default: a line on stderr |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    auto admit = [](const net::http::request& req, uint64_t) {
        return req.header("Authorization").empty() ? decision<void>::deny("sign in first", 401)
                                                   : decision<void>::allow();
    };
    net::http::uploads up(io::memory_fs(), {.max_size = 1000, .admit_upload = admit});
    net::http::server srv;
    srv.route("/uploads/", up.serve());
    for (const char* ask : {"10 signed in", "5000 signed in", "10"}) {
        string a = ask;
        auto req = net::http::test_request("POST", "/uploads/");
        req.set_header("Tus-Resumable", "1.0.0");
        req.set_header("Upload-Length", a.substr(0, a.find(" ")));
        if (a.contains("signed in")) {
            req.set_header("Authorization", "Bearer t");
        }
        net::http::response_recorder rec;
        rec.serve(srv, req);
        println("{}: {}", ask, rec.status());
    }
}
```

Output:

```text
10 signed in: 201
5000 signed in: 413
10: 401
```

## See also

- [uploads](uploads/README.md)
- [sgcl::net::http](README.md)
