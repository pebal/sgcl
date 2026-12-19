[sgcl](../../README.md) › [codec](../README.md) › [webp](README.md)

# sgcl::codec::webp::frames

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

Opens a WebP as an animation: reads the RIFF header and VP8X, or the simple format's image header, and returns the
[frames](../frames/README.md), whose [next](../frames/next.md) decodes the frames one by one as the program asks for them. A
still image is one frame. Each [frame](../frame.md) is the whole canvas as it is shown, `rgba8` unless `o.want` asks
for another format.

1. Reads the file in memory, in place: the bytes of an object of the [bytes](../../core/family/bytes.md) family — a
   `vector<byte>`, a `dynamic_array<byte>`, a `string`, a piece of one, a `slice<const byte>`, a class of the program
   that declares it — kept with their owner while the frames live. The template takes a class whose `families` line
   lists the family, directly or through one that implies it (a text).
2. Reads an [expected](../../core/expected/README.md) of such an object, passed whole
   (`webp::frames(io::read_file(p))`), as its value: kept as the object of (1) is, with no `*` at the call;
   without a value, `bad_expected_access<E>` with the error's message.
3. Reads the file in memory given as a [span](../../core/aliases.md): bytes without an owner (a
   `std::vector<std::byte>`, a `std::array`, a buffer on the stack) or a `slice<byte>`, which is writable and not of
   the family, copied once into a buffer the frames keep, then read in place; after the call the caller's bytes may
   change or go.
   An `expected` of bytes outside the family (a `std::vector<std::byte>`, a `slice<byte>`) converts to this span
   and is copied.
4. Reads the file from a stream as `next` asks.

- (1–3) A file is bytes, so there is no form of text without an owner: a `string_view`, a literal, a `std::string`
  and a `std::vector<char>` do not compile, and a `string` passes as a member of the family.

The canvas is drawn by RFC 9649's rules. It starts transparent; the ANIM chunk's background color is a hint RFC 9649
lets a reader leave, and libwebp's `WebPAnimDecoder` and browsers leave it too. A frame disposed of is cleared to
transparent before the next one. A frame that blends is alpha-blended by RFC 9649's formula, in integers rounded to
the nearest: A = src.A + dst.A × (255 − src.A) / 255, and each color (src.C × src.A + dst.C × dst.A × (255 − src.A) /
255) / A, 0 when A is 0. A frame that does not blend is written over its rectangle.

## How it works

(1) keeps the object's own `as_slice()`: no copy, the frames holding the object the bytes lie in, so a piece keeps
its whole owner alive for as long as the frames live, and a `vector<byte>` is shared, not a snapshot. A member
without an `as_slice()` of its own (an `array<byte, N>`, an `inplace_vector<byte, N>`, whose bytes lie inside it) is
copied once, as a span is. (2) is (1) on the value: `webp::frames(io::read_file(p))` makes one large allocation,
the read, and no copy. (3) copies the bytes once into a managed buffer of their size, one allocation, which the
frames keep, before anything is read: a file that is not a WebP is copied, then refused. The copy of 1 MiB took about
30 µs.

The canvas is made when the first frame has been decoded, not at the header; it and the frame's buffers are let go
of when `next` reports the end or an error, not when the frames are collected. Its size is the header's, bounded by
`o.limits.max_pixels`. Its pixels are managed memory, so frames let go of before their end are counted by the
collector's trigger.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted and the limits |

## Return value

The frames, or the error of what was read: `errc::invalid_argument` for a `want` outside the list, `errc::corrupt` for
a file that is not a WebP or a header the class's [rules](README.md#rules) refuse, `errc::unexpected_end` for a file
that ends before its RIFF size, `errc::too_large` for a canvas past `o.limits.max_pixels`, and (4) `errc::io` when the
stream fails. An error in a frame comes from `next`, where it is found.

## Complexity

Constant: the headers before the first image; (3), and (1–2) for a member without an `as_slice()` of its own, also
linear in the size of the file, its copy. Each frame is decoded by `next`, linear in its bytes and in the pixels of
the canvas.

## Exceptions

- (1) What a class of the program throws giving its bytes (its `as_slice()`, or its `as_span()` where it has no
  `as_slice()`); none for the library's members.
- (2) What (1) throws; `bad_expected_access<E>` with the error's message when `data` holds no value, before
  anything is read.
- (3) None.
- (4) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer), at the call; nothing is made. What the stream's `read` throws: `in` calls the `read` of the object
  it is bound to.

## Notes

The composition of the canvas is the module's. The frames' own pixels are libwebp's bit for bit, but a blended pixel
may differ from `WebPAnimDecoder`'s. libwebp blends in fixed point: one off in alpha, and off in a color by up to
about 255 / A for a pixel of alpha A. That is one or two for most pixels, and more only where the pixel is nearly
transparent: its error in the background's weight is divided by A. The tests hold a blended pixel to alpha ± 1 and
color ± (1 + 255 / A) against libwebp; matching it exactly would mean taking its approximation for the formula.

The loop count is ANIM's: [loop_count](../frames/loop_count.md) is 0 for forever, `n` plays for `n`, 1 for a still
image. ANIM comes before the first frame and is read when the frames are made, so the count is known at once; a
second ANIM chunk is passed over, as libwebp's demuxer passes it.

The delay of a frame is its duration in milliseconds, 0 left as 0. The frames carry no metadata: their images'
[exif](../image/exif.md) and [icc](../image/icc.md) are empty; [decode](decode.md) reads them.

`o.limits.max_total_pixels` does not bound the frames: [next](../frames/next.md) gives them one at a time, and the
program decides how many it keeps.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

#include <chrono>

using namespace sgcl;

int main() {
    vector<byte> file = io::read_file("tests/codec/fuzz/seeds/webp_decode/made_animation.webp");
    codec::frames clip = codec::webp::frames(file);
    int count = 0;
    std::chrono::milliseconds total{0};
    while (optional<codec::frame> shown = clip.next()) {
        total += std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::nanoseconds(shown->delay));
        ++count;
    }
    println("animation: {}x{}, {} frames, {} ms, plays {}", clip.width(), clip.height(), count,
            total.count(), clip.loop_count());

    vector<byte> still = io::read_file("tests/codec/fuzz/seeds/webp_decode/test.webp");
    codec::frames one = codec::webp::frames(still);
    optional<codec::frame> first = one.next();
    optional<codec::frame> second = one.next();
    const bool rgba = first->picture.format() == codec::pixel_format::rgba8;
    println("still: rgba8: {}, a second frame: {}", rgba, second.has_value());
}
```

Output:

```text
animation: 16x12, 4 frames, 160 ms, plays 3
still: rgba8: true, a second frame: false
```

## See also

- [decode](decode.md): a still image, or the first frame alone
- [codec::decode_frames](../decode_frames.md): GIF, WebP or APNG, told by its signature
- [frames](../frames/README.md), [frame](../frame.md)
- [sgcl::codec::webp](README.md)
