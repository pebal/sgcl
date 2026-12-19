[sgcl](../README.md) › [codec](README.md) › [qr](qr/README.md)

# sgcl::codec::qr::read_options

```cpp
#include <sgcl/codec/qr.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    class qr {
    public:
        struct read_options {
            bool fast = false;
        };
    };
}
```

`sgcl::codec::qr::read_options` is how [read](qr/read.md) and [read_all](qr/read_all.md) look, a plain struct
written in place: `{.fast = true}`.

## Member objects

| Member | Description |
|---|---|
| `fast` | the first pass only: the luminance thresholded block by block, at full size, both polarities; for a camera's frames, most of which hold no code and the next of which comes soon. False unless told: a pass that finds nothing is followed by one threshold for the whole image, then the image at half size |

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image frame = codec::qr::encode("frame 7")->to_image(4);
    println("{}", codec::qr::read(frame, {.fast = true})->text());
}
```

Output:

```text
frame 7
```

## See also

- [read](qr/read.md), [read_all](qr/read_all.md)
- [sgcl::codec::qr](qr/README.md)
