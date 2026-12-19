[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::chunked_length

```cpp
uint64_t chunked_length(uint64_t decoded_length, size_t chunk = 64 * 1024) noexcept;                            // (1)
uint64_t chunked_length(uint64_t decoded_length, size_t chunk, const vector<pair<string, string>>& trailers,
                        bool signed_chunks = true) noexcept;                                                    // (2)
```

The Content-Length of the aws-chunked encoding of a body of `decoded_length` bytes in chunks of `chunk` bytes:
each chunk's header and CRLFs with its data, and the final empty chunk.

1. Signed chunks without a trailer.
2. With the trailer's fields, signed (and the trailer's signature) or not; their values of the length they will
   have — a checksum's base64 has a fixed one (8 characters for CRC32, 12 for CRC64NVME, 44 for SHA-256).

## Parameters

| Parameter | Description |
|---|---|
| `decoded_length` | the body's bytes |
| `chunk` | the chunk's size; 64 KB by default |
| `trailers` | the trailer's fields |
| `signed_chunks` | the chunks signed; false: `STREAMING-UNSIGNED-PAYLOAD-TRAILER`'s |

## Return value

The encoded length.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    println("{} {}", net::sigv4::chunked_length(0), net::sigv4::chunked_length(66560));
    // "5\r\nhello\r\n0\r\nx-amz-checksum-crc32:NhCmhg==\r\n\r\n"
    vector<pair<string, string>> trailer = {{"x-amz-checksum-crc32", "NhCmhg=="}};
    println("{}", net::sigv4::chunked_length(5, 64 * 1024, trailer, false));
}
```

Output:

```text
86 66824
46
```

## See also

- [chunked_writer](chunked_writer.md)
- [sigv4](README.md)
