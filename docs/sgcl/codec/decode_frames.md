[sgcl](../README.md) › [codec](README.md)

# sgcl::codec::decode_frames

```cpp
#include <sgcl/codec/decode.h>   // or <sgcl/codec.h>

namespace sgcl::codec {
    template<class B> requires req::declares<B, sgcl::family::bytes>
    expected<codec::frames, error> decode_frames(const B& data, const decode_options& o = {})    // (1)
        noexcept(noexcept(slice<const byte>(data)));
    template<class B, class E> requires req::declares<B, sgcl::family::bytes>
    expected<codec::frames, error> decode_frames(const expected<B, E>& data,                     // (2)
                                                 const decode_options& o = {});
    expected<codec::frames, error> decode_frames(span<const byte> data,                          // (3)
                                                 const decode_options& o = {}) noexcept;
    expected<codec::frames, error> decode_frames(const io::reader& in,                           // (4)
                                                 const decode_options& o = {});
}
```

Reads an animation, GIF, WebP or APNG, told by its signature ([sniff](sniff.md)), as [gif::frames](gif/frames.md),
[webp::frames](webp/frames.md) and [png::frames](png/frames.md) read it: the [frames](frames/README.md), each decoded when [next](frames/next.md) asks for it.
A still WebP, a PNG of no animation and a GIF of one image are one frame; a file of no image is `errc::corrupt` at the first
[next](frames/next.md), as `decode` of it is. Any other format is `errc::unsupported`, PNG and JPEG among
them; [decode](decode.md) gives the image of those, and the first frame of an animation.

1. The file in memory, the bytes of an object of the [bytes](../core/family/bytes.md) family — a `vector<byte>`, a
   `dynamic_array<byte>`, a `string`, a piece of one, a `slice<const byte>`, a class of the program that declares
   it — kept with their owner while the frames live. The template takes a class whose `families` line lists the
   family, directly or through one that implies it (a text).
2. An [expected](../core/expected/README.md) of such an object, passed whole (`decode_frames(io::read_file(p))`),
   is taken as its value: kept as the object of (1) is, with no `*` at the call; without a value,
   `bad_expected_access<E>` with the error's message.
3. The file in memory as a [span](../core/aliases.md): bytes without an owner (a `std::vector<std::byte>`, a
   `std::array`, a buffer on the stack) or a `slice<byte>`, which is writable and not of the family, copied once
   into a buffer the frames keep, once the signature is told; after the call the caller's bytes may change or go.
   An `expected` of bytes outside the family (a `std::vector<std::byte>`, a `slice<byte>`) converts to this span
   and is copied.
4. The file from a stream: the first bytes are read to tell the format, and the stream is held and read as the
   frames are asked for, not whole first.

- (1–3) A file is bytes, so there is no form of text without an owner: a `string_view`, a literal, a `std::string`
  and a `std::vector<char>` do not compile, and a `string` passes as a member of the family.

## How it works

(1) keeps the object's own `as_slice()`: no copy, the frames holding the object the bytes lie in, so a piece keeps
its whole owner alive for as long as the frames live, and a `vector<byte>` is shared, not a snapshot. A member
without an `as_slice()` of its own (an `array<byte, N>`, an `inplace_vector<byte, N>`, whose bytes lie inside it) is
copied once, as a span is. (2) is (1) on the value: `decode_frames(io::read_file(p))` makes one large allocation,
the read, and no copy. (3) tells the signature on the caller's bytes first: a file that is not GIF, WebP or PNG is
`errc::unsupported` and nothing is copied; the bytes of one that is are copied once into a managed buffer of their
size, one allocation, which the frames keep. On an animation of 1 MiB, a call of (1), the header and the frames'
state, took about 0.07 µs (APNG) to 0.3 µs (GIF), and a call of (3) about 30 µs, the copy.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format of the frames (`rgba8` when not given), the limits the canvas and the metadata may not pass, and whether the metadata is read ([decode_options](decode_options.md)) |

## Return value

The frames, with the size of the canvas and what is known of the loop count; or the [error](error/README.md) of what is
read before the first frame: `errc::unsupported` for a file that is not GIF, WebP or PNG, `errc::too_large` for a canvas
past `o.limits`, `errc::invalid_argument` for an `o.want` outside the list of pixel formats, the decoder's error for
a header the format does not allow, and (4) `errc::io` when the stream fails, with io's error inside.

## Complexity

Linear in what precedes the first frame: the header, and a GIF's global palette and the extensions before its first
image; (3) of a GIF, WebP or PNG, and (1–2) for a member without an `as_slice()` of its own, also linear in the size of
the file, its copy. The frames are decoded by [next](frames/next.md).

## Exceptions

- (1) What a class of the program throws giving its bytes (its `as_slice()`, or its `as_span()` where it has no
  `as_slice()`); none for the library's members.
- (2) What (1) throws; `bad_expected_access<E>` with the error's message when `data` holds no value, before
  anything is read.
- (3) None.
- (4) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer), at the call; nothing is made. What the read of the stream throws: an `io::reader` calls the read of
  the object it holds.

## Notes

`o.limits.max_total_pixels` does not bound the frames: [next](frames/next.md) gives them one at a time, and the
program decides how many it keeps.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

#include <vector>

using namespace sgcl;

int main() {
    for (const char* path : {"tests/codec/fuzz/seeds/gif_decode/welcome2.gif",
                             "tests/codec/fuzz/seeds/webp_decode/made_animation.webp",
                             "tests/codec/fuzz/seeds/webp_decode/lossless4.webp"}) {
        codec::frames clip = codec::decode_frames(io::read_file(path));  // kept, no copy
        int count = 0;
        while (optional<codec::frame> shown = clip.next()) {
            ++count;
        }
        println("{}x{}, frames: {}", clip.width(), clip.height(), count);
    }

    vector<byte> gif = io::read_file("tests/codec/fuzz/seeds/gif_decode/welcome2.gif");
    std::vector<std::byte> outside(gif.begin(), gif.end());
    codec::frames copied = codec::decode_frames(outside);  // a span, copied once
    outside.clear();
    optional<codec::frame> first = copied.next();
    println("from a copy: {}x{}, a first frame: {}", copied.width(), copied.height(),
            first.has_value());

    codec::image picture(8, 8, codec::pixel_format::rgb8);
    println(codec::decode_frames(codec::qoi::encode(picture)).error().message());
}
```

Output:

```text
290x48, frames: 6
16x12, frames: 4
256x256, frames: 1
from a copy: 290x48, a first frame: true
offset 0: not an animation format the module reads (GIF, WebP, PNG)
```

## See also

- [frames](frames/README.md): what it returns
- [gif::frames](gif/frames.md), [webp::frames](webp/frames.md), [png::frames](png/frames.md): the same of one format
- [decode](decode.md): a still image, or the first frame
- [codec](README.md)
