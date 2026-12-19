[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::open_stream

```cpp
[[nodiscard]] expected<void, io::error> open_stream(const io::reader& in, const io::writer& out,
                                                    string_view purpose) const;
```

Reads a stream [seal_stream](seal_stream.md) made for `purpose` and writes its data to `out` chunk by chunk, each
written only after its tag is checked: what `out` has is authentic as far as it goes, and whole only when the call
succeeds. A stream cut short, chunks swapped, moved or changed, bytes after the last chunk: an error after the chunks
before them were written. A program that must not keep a partial result writes to a temporary place and moves it on
success.

## How it works

One buffer of a chunk, its tag and one byte more, about 64 KiB, whatever the size of the stream: the byte after a
chunk tells whether it is the last. One AEAD open a chunk; the data key is unwrapped once, with a scan of at most
1024 key ids.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the sealed stream, read to its end |
| `out` | where the data is written |
| `purpose` | the purpose it was sealed for |

## Return value

Nothing, or an [io::error](../../io/error/README.md): the error of `in` or `out`, or one whose code is crypto's —
[errc::malformed](../errc.md) for a header that is not a sealed stream's, [errc::authentication](../errc.md) for a data
key that does not open under this set, a chunk that does not open (changed, moved, another purpose) and a stream cut
short; `io::errc::closed` after [close](close.md), the header read and nothing written.

## Complexity

Linear in the size of the stream.

## Exceptions

None.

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

    // the last 100 bytes lost on the way
    vector<byte> cut(from_range, sealed.data().subslice(0, sealed.size() - 100));
    io::buffer in;
    in.write(cut);
    io::buffer out;
    auto r = keys.open_stream(in, out, "backup");
    println("{}", r.error().message());
    println("{} bytes written before the error", out.size());
}
```

Output:

```text
sgcl::crypto::sealer::open_stream a chunk does not open (changed, moved or cut): message authentication failed
196608 bytes written before the error
```

## See also

- [seal_stream](seal_stream.md): the reverse
- [sgcl::crypto::sealer](README.md)
