[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::checksum

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    enum class checksum : uint8_t { none, crc32, crc32c, crc64nvme, sha1, sha256 };

    string to_string(checksum c);
}
```

The checksums of S3's flexible checksums: what a write sends in an `x-amz-checksum-<name>` field or in
aws-chunked's trailer (`x-amz-trailer`), base64 of the checksum's bytes (a CRC's big-endian), what the
[server](server/README.md) checks against the body (`BadDigest` when it differs, nothing written), keeps with the
object or the part, and gives back to a read that sends `x-amz-checksum-mode: ENABLED`
([get_options](get_options.md)`::verify_checksum`). A multipart upload's is COMPOSITE — the checksum of its parts'
checksums, `<base64>-<parts>` — or, for the CRCs when the upload asks (`x-amz-checksum-type: FULL_OBJECT`;
CRC64NVME always), the whole object's, made from the parts' CRCs.

A write that sends none still gets one: the server computes a CRC64NVME of the body (of a multipart upload of no
algorithm, of each part, and the whole object's from them), as S3 does since 2025. A read of one part
([get_options](get_options.md)`::part_number`) gets that part's checksum.

`to_string` gives S3's name: `"CRC32"`, `"CRC32C"`, `"CRC64NVME"`, `"SHA1"`, `"SHA256"`; `""` for `none`.

| Value | Description |
|---|---|
| `none` | no checksum |
| `crc32` | CRC-32 (ISO-HDLC, zlib's); the client's default, as the AWS SDKs' |
| `crc32c` | CRC-32C (Castagnoli) |
| `crc64nvme` | CRC-64/NVME; a multipart upload's is always of the whole object |
| `sha1` | SHA-1 |
| `sha256` | SHA-256 |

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
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}, .checksum = net::s3::checksum::sha256});
    s3.create_bucket("notes").value();
    s3.put("notes", "a.txt", "hello").value();
    auto info = s3.head("notes", "a.txt", {.verify_checksum = true}).value();
    println("{} {}", net::s3::to_string(info.checksum_algorithm), info.checksum);
}
```

Output:

```text
SHA256 LPJNul+wow4m6DsqxbninhsWHlwfp0JecwQzYpOLmCQ=
```

## See also

- [options](options.md), [get_options](get_options.md), [object_info](object_info.md)
- [s3](README.md)
