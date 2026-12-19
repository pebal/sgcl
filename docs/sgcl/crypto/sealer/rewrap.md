[sgcl](../../README.md) › [crypto](../README.md) › [sealer](README.md)

# sgcl::crypto::sealer::rewrap

```cpp
[[nodiscard]] expected<vector<byte>, error> rewrap(span<const byte> header) const;
```

Returns a stream's header with its data key unwrapped by the key of its id and wrapped again under the primary: the
same 77 bytes, to be written back over the old header, the data untouched. After a [rotate](rotate.md), the objects
sealed under the old key move to the new one by their first 77 bytes each, and the old key can be
[retired](retire.md). `header` may be the whole stream or its start: only its first `stream_header_size` bytes are
read.

## Parameters

| Parameter | Description |
|---|---|
| `header` | the first 77 bytes of a sealed stream, or more |

## Return value

The new header, 77 bytes, or an [error](../error/README.md): [errc::malformed](../errc.md) for fewer than 77 bytes or
another version, [errc::authentication](../errc.md) when the data key does not open under this set,
[errc::closed](../errc.md) after [close](close.md).

## Complexity

Constant: one AEAD open and one seal of 32 bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto old_keys = crypto::sealer::generate();
    io::buffer plain;
    plain.write("a large object");
    io::buffer sealed;
    old_keys.seal_stream(plain, sealed, "blob");
    vector<byte> object(from_range, sealed.data());

    // rotated, the header rewrapped and written back, the old key retired
    auto keys = old_keys.rotate();
    auto header = keys.rewrap(object).value();
    for (size_t i : range(header.size())) {
        object[i] = header[i];
    }
    auto only_new = keys.retire(old_keys.keys()[0].id);

    io::buffer in;
    in.write(object);
    io::buffer out;
    println("{}", only_new.open_stream(in, out, "blob").has_value());
    println("{}", string(out.data()));
}
```

Output:

```text
true
a large object
```

## See also

- [rotate](rotate.md): the new primary
- [seal_stream](seal_stream.md): the header's stream
- [sgcl::crypto::sealer](README.md)
