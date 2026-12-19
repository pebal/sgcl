[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::uploads

```cpp
#include <sgcl/net/http/uploads.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class uploads;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

The server of resumable uploads: an upload that a broken connection cut is continued from the offset the server
acknowledged, not sent again from its start. Two protocols on one store: tus 1.0 (core, creation,
creation-with-upload, creation-defer-length, termination, checksum with sha1 and sha256, expiration) and the IETF's
draft-ietf-httpbis-resumable-upload-14 at interop version 10 (104 Upload Resumption Supported, `Upload-Complete`,
`Upload-Offset`, `Upload-Length`, `Upload-Limit`, appends of `application/partial-upload`, the offset by HEAD or
GET), and at version 6 too, the one tusd speaks. The client is [upload](../upload.md). What tusd is beside a Go
program; Go's standard library has none.

## Rules

- **An empty storage** (a default-constructed [io::fs](../../../io/fs/README.md)) is refused at the
  [constructor](uploads.md) with `std::invalid_argument`, before anything is kept or started.
- **The protocol is the request's**: a request with `Upload-Draft-Interop-Version` is the IETF draft's (10 or 6,
  answered in the request's version; another is 400); any other is tus's, which requires `Tus-Resumable: 1.0.0` (412
  with `Tus-Version` without it) and takes `X-HTTP-Method-Override` for PATCH, DELETE and HEAD.
- **The URLs**: a creation is a POST to the prefix (the IETF's also a PUT or PATCH of it); an upload's URL is the
  prefix and its id, 32 hex characters (any other name is 404); HEAD gives the offset, PATCH appends at the offset
  only (409 with the offset at another), DELETE cancels.
- **An acknowledged byte survives a crash**: each append is synced before its offset is answered (`sync`). A body cut
  short keeps what came, synced, and is answered so (no 2xx: the IETF's 400 with the offset), unless a tus checksum
  was asked, which needs the whole. A completing IETF append of a known length must reach it exactly; past the length
  is 400 and the upload is deactivated.
- **A restarted server continues** the uploads it finds in the storage: each upload is the file `<id>` beside
  `<id>.info`, which holds the acknowledged offset, the length and the metadata; the file is cut back to the
  acknowledged offset. An upload whole before the restart comes back complete.
- **Bounds**: `max_uploads` unfinished uploads at once (more: 503), as many complete ones kept, the oldest given up
  (its entry and its files) as later ones complete, whoever made them; `max_uploads_per_client` unfinished uploads of
  one client (more: 503 to that client alone, with `Retry-After: 60`), the client being the authenticated user where
  an authentication middleware set one, else the remote address (behind a proxy without
  [real_ip](../real_ip/README.md), the proxy's: one share); an unfinished upload that has received no byte removed
  after `expire_empty` (10 minutes), one with bytes after `expire`; an upload past `max_size` is 413; metadata past
  4 KiB is 400; one append is bounded by the route's body limit ([server](../server/README.md)'s `max_body_bytes`, 32
  MiB by default), so a client sends chunks within it.
- **A DELETE, the expiry, the IETF's deactivation or the eviction of a complete upload** takes it out at once and for
  good: a HEAD after it is 404, even while an append still holds its files; that append is answered 404 when it ends,
  counts nothing and completes nothing. An append that arrives after its upload was deleted is 404 too.
- **on_complete** runs in the request of the last append, before its answer; neither a DELETE nor an eviction removes
  the file while it runs, so taking the file there (a rename) is safe, while a program that fetches it later may find
  it gone. One that throws: the throw goes on to the server's recovery (a 500), and the upload stays complete and
  usable, a HEAD answered and a DELETE removing its files; the complete uploads its completion pushed out of the bound
  are removed all the same.
- **A storage of the program's that throws** on a removal (the expiry's sweep's, a DELETE's, an eviction's) is told
  to the options' `on_error`, with the upload's id and the exception's `what()`, and the sweep or the request goes on
  with its other removals, as when a removal fails: the files it kept stay in the storage, where a request for the
  upload or a server started again on it finds them.
- A handle of one word: copies share the store and are equal ([operator==](operator_cmp.md)), two made apart are not;
  it takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)). The store is freed by
  the collector once nothing reaches it (a long-lived store at a full cycle), an expiry still pending or not, and the
  expiry's task ends with it; the files of an upload unfinished then stay in the storage, where a server started again
  on it takes them back.

## How it works

An append is written through [io::fs_file](../../../io/fs_file/README.md)'s `async_write_at` as its bytes come, in
blocks of at most 256 KiB (one hop to the blocking pool each, a block no larger than the append's content, one block
held for each append in progress). With `sync`, the data is put on the medium before the answer: a barrier on the data
(`F_BARRIERFSYNC` on macOS, `fdatasync` on Linux), the acknowledged offset written into its fixed place in
`<id>.info`, and the record's full sync (`F_FULLFSYNC` on macOS, `fsync` elsewhere): one drive flush an append on
macOS, on the blocking pool, never on a worker. Without `sync` the bytes are written and not waited for. An upload's
state is read and written under the store's lock, and only the request that holds an upload (its append, its
`on_complete`) changes its offset; no file is removed under the lock. The expiry is a delay queue: a task that removes
the uploads idle past `expire`, or past `expire_empty` while they have no byte. Waiting for the next expiry, the task
keeps the queue, a weak pointer to the store and the id it received, nothing of the store itself, so it never keeps
the store alive; an expiry that comes locks the store for that one upload, in a plain call that holds nothing once it
returns. A creation looks its client up in a sorted map of the clients with unfinished uploads, one entry a client,
under the same lock.

What it costs: on macOS, 1 GiB in 8 MiB appends goes at about 510 MB/s with `sync` (the crash-consistent offset record
costs about 7 % of it), and at 1110-1380 MB/s without, 5-10 % ahead of tusd, which has no such option; the server's
memory stays near 30 MB. An unfinished upload costs about 3.3 KB of managed memory besides its files, its client's key
and count included (the key `u:` and the user, or `a:` and the address), the garbage of its request too.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](uploads.md) | the server of a storage and the options |
| [serve](serve.md) | the handler of the prefix |
| [unfinished](unfinished.md) | the uploads unfinished now |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same store |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs storage = io::memory_fs();
    auto done = [](const string&, const string&, uint64_t size) {
        println("complete: {} bytes", size);
    };
    net::http::uploads up(storage, {.on_complete = done});
    net::http::server srv;
    srv.route("/uploads/", up.serve());
    net::http::test_server ts(srv);

    io::fs mine = io::memory_fs();
    mine.write_file("video.mp4", string(3 << 20, 'v')).value();
    auto video = mine.open("video.mp4").value();
    auto url = net::http::upload(ts.client(), ts.url() + "/uploads/", video, 3 << 20,
                                 {.chunk = 1 << 20});
    println("{} {}", url->starts_with(ts.url() + "/uploads/"), up.unfinished());
}
```

Output:

```text
complete: 3145728 bytes
true 0
```

## See also

- [upload_options](../upload_options.md)
- [upload, async_upload](../upload.md): the client
- [sgcl::net::http](../README.md)
