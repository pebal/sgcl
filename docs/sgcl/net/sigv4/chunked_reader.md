[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::chunked_reader

```cpp
io::reader chunked_reader(const io::reader& body, const verified& seed,
                          const crypto::secret_text& secret_key,
                          const function<void(const string&, const string&)>& on_trailer = {});
```

An aws-chunked body read back, a server's side, in the encoding the request's payload names
([verified](verified.md)'s `payload_hash`):

- `STREAMING-AWS4-HMAC-SHA256-PAYLOAD`: `<hex size>;chunk-signature=<sig>` chunks, each signature checked in the
  chain that starts at the request's own (`seed.signature`) under the secret of its key, the final empty chunk's
  too;
- `STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER`: the same, then the trailer's fields and their
  `x-amz-trailer-signature` (`AWS4-HMAC-SHA256-TRAILER` over the SHA-256 of the fields as `name:value\n`, chained
  to the last chunk's signature);
- `STREAMING-UNSIGNED-PAYLOAD-TRAILER`: `<hex size>[;extensions]` chunks without signatures and the trailer (what
  the AWS SDKs send over HTTPS with a checksum); the secret is not used.

A chunk's signature is checked at its end. The trailer's fields, once their signature holds, go to `on_trailer`
(the name in lower case, the value trimmed) before the end of the body is reported, so that a checksum they carry
can be compared when the read gives 0.

## How it works

A read of the decoded body gives the data of every chunk already in the reader's buffer of 16 KiB, across their
boundaries, up to the read's size, and reads the source only while it has given nothing: a read that holds bytes
returns them instead of waiting. A chunk's last bytes are given only after its CRLF and its signature are checked, so a
chunk whose CRLF has not come yet ends the read before it; an error met after a read gave bytes is the next read's
answer. The read runs in one coroutine frame, the reader's own, however many chunks it covers; the trailers' frame is
made once, at the end of the body. A chunk's header and the CRLF after its data are scanned in that buffer, and the
source is awaited from that frame, so a piece of the source costs nothing of the reader's: the source's own read is the
source's. A read still ends where the source's bytes end, so a source that gives its bytes in small pieces costs a read
for each piece that brings bytes to give, while a body of many small chunks given whole costs a read of the read's size, not
one a chunk. A line is at most 8 KB, 8192 bytes before its CRLF, however its bytes come; the buffer grows only for a
line longer than it.
A read on the calling thread runs the read's frame over the caller's memory, lent to it until the read ends, and
waits for it: the data is copied from the reader's own buffer into that memory, with no block made for the read
beyond that buffer and nothing of that memory kept.

The day's signing key is derived once, when the reader is made, from `secret_key` and the day, the region and the
service of `seed` (the secret is read there, once, and kept nowhere), and kept in the reader's state as a
[crypto::secret\<32\>](../../crypto/secret/README.md), under which every chunk's signature and the trailer's are
checked; in `STREAMING-UNSIGNED-PAYLOAD-TRAILER` none is derived. Its bytes are zeroed when the body ends (the final
chunk and the trailer's signature checked) and at the body's first error (a signature that does not match, a body
that breaks the format, an error of the source), not left to the collector; a reader dropped before the body's end
keeps the key until the collector finds it dead.

## Parameters

| Parameter | Description |
|---|---|
| `body` | the request's body |
| `seed` | what [verify](verify.md) gave |
| `secret_key` | the secret of its access key, a [crypto::secret_text](../../crypto/secret_text/README.md) (a literal converts) |
| `on_trailer` | each trailer field; none: passed over |

## Return value

The reader of the decoded body. Its reads' error: `net::errc::sigv4_rejected` for a chunk's or the trailer's
signature that does not match, or a trailer that should be signed and is not; an `io::error` of `EBADMSG` for a
body that breaks the format (a chunk size that is no hex number, data not followed by CRLF, a line past 8 KB,
more than 64 trailer fields, the body ending inside a chunk).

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
    net::http::request r("PUT", "https://examplebucket.s3.amazonaws.com/note.txt");
    r.set_header("X-Amz-Content-Sha256", string(net::sigv4::streaming_trailer_payload_hash));
    net::sigv4::sign(r, c, o);
    // the client's side: chunks of 4 bytes and a trailer, all signed
    io::write_file("note.txt", "hello, trailer").value();
    auto trailer = [] {
        return vector<pair<string, string>>{{"x-amz-checksum-crc32", "7Nfrzw=="}};
    };
    io::reader body = net::sigv4::chunked_writer(io::open("note.txt").value(),
                                                 net::sigv4::signature_of(r), c, o, 4, trailer);
    io::write_file("wire.bin", body.read_all().value()).value();
    // the server's side: what verify gives, the body read back
    net::sigv4::verified seed;
    seed.region = "us-east-1";
    seed.service = "s3";
    seed.payload_hash = string(net::sigv4::streaming_trailer_payload_hash);
    seed.amz_date = "20130524T000000Z";
    seed.scope = "20130524/us-east-1/s3/aws4_request";
    seed.signature = net::sigv4::signature_of(r);
    auto on_trailer = [](const string& name, const string& value) {
        println("{} = {}", name, value);
    };
    io::reader decoded = net::sigv4::chunked_reader(io::open("wire.bin").value(), seed,
                                                    c.secret_key, on_trailer);
    println("{}", decoded.read_all_text().value());
}
```

Output:

```text
x-amz-checksum-crc32 = 7Nfrzw==
hello, trailer
```

## See also

- [chunked_writer](chunked_writer.md), [verify](verify.md)
- [sigv4](README.md)
