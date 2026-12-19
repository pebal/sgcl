[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::seal_stream

```cpp
expected<void, io::error> seal_stream(const io::reader& in, const io::writer& out,
                                      string_view purpose) const;
```

Reads `in` to its end and writes it to `out` sealed under a fresh data key: a header of 77 bytes holding the data key
wrapped under the primary's wrap key, then the data in chunks of 64 KiB, each sealed with ChaCha20-Poly1305 under the
data key, its nonce the chunk's number and whether it is the last (age's STREAM), so that no chunk can be dropped,
moved, changed or cut off unnoticed. Envelope encryption: a backup, an upload to object storage, a file of any size;
the key set rotates without the data being sealed again ([rewrap](rewrap.md)).

## How it works

Two buffers of a chunk and its tag, 2 × (64 KiB + 16) bytes, whatever the size of the data: a chunk is sealed in place
and written once the next one shows whether it is the last. One read and one write a chunk, nothing else allocated.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the data, read to its end |
| `out` | where the sealed stream is written |
| `purpose` | what the data is for; bound into every chunk |

## Return value

Nothing, or the [io::error](../../io/error/README.md) of `in` or `out`; one of code `io::errc::closed` after
[close](close.md), nothing written.

## Complexity

Linear in the size of the data.

## Exceptions

`length_error` past 2^32 chunks (256 TiB).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto keys = crypto::sealer::generate();
    io::buffer plain;
    plain.write(vector<byte>(200000));
    io::buffer sealed;
    keys.seal_stream(plain, sealed, "backup");
    println("{} bytes", sealed.size());

    io::buffer back;
    println("{}", keys.open_stream(sealed, back, "backup").has_value());
    println("{} bytes", back.size());
}
```

Output:

```text
200141 bytes
true
200000 bytes
```

## See also

- [open_stream](open_stream.md): the reverse
- [rewrap](rewrap.md): the header under a new primary
- [sgcl::crypto::sealer](README.md)
