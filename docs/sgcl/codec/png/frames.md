[sgcl](../../README.md) › [codec](../README.md) › [png](README.md)

# sgcl::codec::png::frames

```cpp
template<class B> requires req::declares<B, sgcl::family::bytes>
static expected<codec::frames, error> frames(const B& data, const decode_options& o = {})    // (1)
    noexcept(noexcept(slice<const byte>(data)));
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
static expected<codec::frames, error> frames(const expected<B, E>& data,                     // (2)
                                             const decode_options& o = {});
static expected<codec::frames, error> frames(span<const byte> data,                          // (3)
                                             const decode_options& o = {}) noexcept;
static expected<codec::frames, error> frames(const io::reader& in,                           // (4)
                                             const decode_options& o = {});
```

Opens a PNG as an animation: an APNG's frames, or a PNG of no animation as one frame. Reads the chunks before the
image data (IHDR, PLTE, tRNS, acTL) and returns the [frames](../frames/README.md), whose [next](../frames/next.md)
decodes the frames one by one as the program asks for them. Each [frame](../frame.md) is the whole canvas as it is
shown.

1. Reads the file in memory, in place: the bytes of an object of the [bytes](../../core/family/bytes.md) family — a
   `vector<byte>`, a `dynamic_array<byte>`, a `string`, a piece of one, a `slice<const byte>`, a class of the program
   that declares it — kept with their owner while the frames live. The template takes a class whose `families` line
   lists the family, directly or through one that implies it (a text).
2. Reads an [expected](../../core/expected/README.md) of such an object, passed whole
   (`png::frames(io::read_file(p))`), as its value: kept as the object of (1) is, with no `*` at the call;
   without a value, `bad_expected_access<E>` with the error's message.
3. Reads the file in memory given as a [span](../../core/aliases.md): bytes without an owner (a
   `std::vector<std::byte>`, a `std::array`, a buffer on the stack) or a `slice<byte>`, which is writable and not of
   the family, copied once into a buffer the frames keep, then read in place; after the call the caller's bytes may
   change or go.
   An `expected` of bytes outside the family (a `std::vector<std::byte>`, a `slice<byte>`) converts to this span
   and is copied.
4. Reads the file from a stream, to its end first: an APNG's frames are found by walking its chunks.

- (1–3) A file is bytes, so there is no form of text without an owner: a `string_view`, a literal, a `std::string`
  and a `std::vector<char>` do not compile, and a `string` passes as a member of the family.

A frame is drawn on the canvas as its fcTL says: its rectangle replacing what is there, or over it (straight alpha,
the specification's composition, to the nearest value); after it is shown its rectangle stays, is cleared to
transparent black or goes back to what it was before. The default image is the first frame when an fcTL comes before
it, and is not a frame when not. The canvas is `rgba8`, `rgba16` for a file of 16-bit samples, or the format of
`o.want`; its first state is transparent black. The delay is fcTL's fraction of a second, a denominator of 0 taken as
100.

## How it works

(1) keeps the object's own `as_slice()`: no copy, the frames holding the object the bytes lie in, so a piece keeps
its whole owner alive for as long as the frames live, and a `vector<byte>` is shared, not a snapshot. A member
without an `as_slice()` of its own (an `array<byte, N>`, an `inplace_vector<byte, N>`, whose bytes lie inside it) is
copied once, as a span is. (2) is (1) on the value: `png::frames(io::read_file(p))` makes one large allocation,
the read, and no copy. (3) copies the bytes once into a managed buffer of their size, one allocation, which the
frames keep, before anything is read: a file that is not a PNG is copied, then refused. On an animation of 1 MiB, a
call of (1), the header and the frames' state, took about 0.07 µs, and the copy of (3) about 30 µs.

The header's chunks the frames keep are managed memory, and the rectangle a frame that goes back keeps as it was is
plain memory, given back at the end or an error; the collector's trigger counts both, so frames let go of before
their end bring the cycle that collects them.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted and the limits; the default is the canvas's format and 100 million pixels |

## Return value

The frames, or the error of what was read: `errc::invalid_argument` for a `want` outside the list, `errc::corrupt`
for a file that is not a PNG or whose first chunk is not IHDR, `errc::checksum` for a chunk's CRC,
`errc::unexpected_end` for one that ends in a chunk, `errc::too_large` for a canvas past `o.limits.max_pixels`,
`errc::corrupt` for an acTL of 0 frames, and (4) `errc::io` when the stream fails. An error in a frame comes from
`next`, where it is found: an fcTL or fdAT out of its sequence, a rectangle past the canvas, a default image as a frame
of other than the canvas, a frame without its data, fewer or more frames than acTL declares (`errc::corrupt`), and the
decoder's own errors of the frame's image.

## Complexity

Linear in the bytes before the image data; (3), and (1–2) for a member without an `as_slice()` of its own, also linear
in the size of the file, its copy. Each frame is decoded by `next`, linear in its bytes and in the pixels of the
canvas.

## Exceptions

- (1) What a class of the program throws giving its bytes (its `as_slice()`, or its `as_span()` where it has no
  `as_slice()`); none for the library's members.
- (2) What (1) throws; `bad_expected_access<E>` with the error's message when `data` holds no value, before
  anything is read.
- (3) None.
- (4) What the stream's `read` throws: `in` calls the `read` of the object it is bound to.

## Notes

[loop_count](../frames/loop_count.md) is acTL's number of plays, 0 for forever, and 1 for a PNG of no animation. acTL's
number of frames must be the number of fcTL chunks, as the specification says: a file of fewer frames gives the frames
there are and then `errc::corrupt` at IEND, and one of more gives the frames declared and then `errc::corrupt` at the
next fcTL. [png::decode](decode.md) and [codec::decode](../decode.md) of an APNG give its default image, as a reader
of no APNG shows it.

`o.limits.max_total_pixels` does not bound the frames: [next](../frames/next.md) gives them one at a time, and the
program decides how many it keeps.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

#include <chrono>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    vector<codec::frame> clip;
    for (int i : range(3)) {
        codec::image canvas(8, 8, codec::pixel_format::rgba8);
        canvas.row(0)[4 * i + 3] = byte(255);
        clip.push_back({canvas, 40ms * (i + 1)});
    }
    vector<byte> file = codec::png::encode(clip, {.loop_count = 2});

    codec::frames shown = codec::decode_frames(file);
    println("{}x{}, plays {}", shown.width(), shown.height(), shown.loop_count());
    while (optional<codec::frame> f = shown.next()) {
        println("{} ms, alpha of the first row: {} {} {}", duration(f->delay).milliseconds(),
                std::to_integer<int>(f->picture.row(0)[3]), std::to_integer<int>(f->picture.row(0)[7]),
                std::to_integer<int>(f->picture.row(0)[11]));
    }
}
```

Output:

```text
8x8, plays 2
40 ms, alpha of the first row: 255 0 0
80 ms, alpha of the first row: 0 255 0
120 ms, alpha of the first row: 0 0 255
```

## See also

- [decode](decode.md): the default image alone
- [encode](encode.md): an animation written as APNG
- [codec::decode_frames](../decode_frames.md): GIF, WebP or PNG, told by its signature
- [frames](../frames/README.md), [frame](../frame.md)
- [sgcl::codec::png](README.md)
