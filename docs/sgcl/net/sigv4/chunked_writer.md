[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::chunked_writer

```cpp
io::reader chunked_writer(const io::reader& body, string_view seed_signature,
                          const credentials& c, const options& o, size_t chunk = 64 * 1024,
                          const function<vector<pair<string, string>>()>& trailers = {});
```

A body made aws-chunked, a client's side: read in chunks of `chunk` bytes, each put out as
`<hex size>;chunk-signature=<sig>\r\n<data>\r\n` with its signature in the chain from the request's own, then the
final empty chunk. The request is signed first with `X-Amz-Content-Sha256: STREAMING-AWS4-HMAC-SHA256-PAYLOAD`,
`Content-Encoding: aws-chunked`, `X-Amz-Decoded-Content-Length` and the Content-Length of
[chunked_length](chunked_length.md), at the same time and scope as `o`.

With `trailers`, the fields it gives when the body has ended (a checksum the program computed as the body went
by) follow the last chunk as `name:value\r\n` lines and an `x-amz-trailer-signature`; the request is signed with
`STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER` and names the field in `x-amz-trailer`. An empty `seed_signature`
writes the chunks without signatures, `<hex size>\r\n<data>\r\n`, and the trailer unsigned
(`STREAMING-UNSIGNED-PAYLOAD-TRAILER`, for HTTPS; the credentials are not used).

## How it works

The day's signing key is derived once, when the writer is made, from the secret of `c` and the day, the region and
the service of `o`, and kept in the writer's state as a [crypto::secret\<32\>](../../crypto/secret/README.md), which
signs every chunk and, with `trailers`, the trailer; with an empty `seed_signature` none is derived. Its bytes are
zeroed once the final chunk is signed (and the trailer after it) and at the source's first error, not left to the
collector; a writer dropped before the body's end keeps the key until the collector finds it dead.

The source's first error ends the body: the read that meets it returns it and gives none of the chunk it
interrupted, and every later read returns the same error without reading the source.

The writer reads its source through the source's form for a task, into a buffer of its own of one chunk, and a read
of the encoded body copies what was made into the reader's memory. A read on the calling thread runs the writer's
coroutine over the caller's memory, lent to it until the read ends, and waits for it: no block made for the read
beyond the writer's one chunk buffer, nothing of that memory kept.

## Parameters

| Parameter | Description |
|---|---|
| `body` | the body |
| `seed_signature` | the request's signature ([signature_of](signature_of.md)) |
| `c` | the credentials; only their secret is read, once, when the writer is made, and nothing of them is kept |
| `o` | the region, the service, the time of the request's signature |
| `chunk` | the chunk's size; 64 KB by default |
| `trailers` | the trailer's fields, asked for at the body's end; none: no trailer |

## Return value

The reader of the encoded body.

## Complexity

Linear in the body.

## Exceptions

`std::invalid_argument` when `body` is an empty reader (default-constructed, or made of an empty stream or a null
pointer); nothing is made.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::sigv4::credentials c;
    c.access_key = "AKIAIOSFODNN7EXAMPLE";
    c.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
    net::sigv4::options o;
    o.time = time::datetime::from_unix(1369353600, time::zone::utc());
    net::http::request r("PUT", "https://examplebucket.s3.amazonaws.com/chunkObject.txt");
    r.set_header("X-Amz-Content-Sha256", string(net::sigv4::streaming_payload_hash));
    net::sigv4::sign(r, c, o);
    io::write_file("body.txt", "aaaa").value();
    io::reader file = io::open("body.txt").value();
    io::reader body = net::sigv4::chunked_writer(file, net::sigv4::signature_of(r), c, o);
    println("{} {}", body.read_all()->size(), net::sigv4::chunked_length(4));
}
```

Output:

```text
176 176
```

## See also

- [chunked_reader](chunked_reader.md) (an example with a trailer), [chunked_length](chunked_length.md)
- [sigv4](README.md)
