[sgcl](../../README.md) › [codec](../README.md) › [gif](README.md)

# sgcl::codec::gif::frames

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

Opens a GIF as an animation: reads the header, the logical screen with its color table and the extensions before
the first image, and returns the [frames](../frames/README.md), whose [next](../frames/next.md) decodes the frames one by
one as the program asks for them. Each [frame](../frame.md) is the whole canvas as it is shown.

1. Reads the file in memory, in place: the bytes of an object of the [bytes](../../core/family/bytes.md) family — a
   `vector<byte>`, a `dynamic_array<byte>`, a `string`, a piece of one, a `slice<const byte>`, a class of the program
   that declares it — kept with their owner while the frames live. The template takes a class whose `families` line
   lists the family, directly or through one that implies it (a text).
2. Reads an [expected](../../core/expected/README.md) of such an object, passed whole
   (`gif::frames(io::read_file(p))`), as its value: kept as the object of (1) is, with no `*` at the call;
   without a value, `bad_expected_access<E>` with the error's message.
3. Reads the file in memory given as a [span](../../core/aliases.md): bytes without an owner (a
   `std::vector<std::byte>`, a `std::array`, a buffer on the stack) or a `slice<byte>`, which is writable and not of
   the family, copied once into a buffer the frames keep, then read in place; after the call the caller's bytes may
   change or go.
   An `expected` of bytes outside the family (a `std::vector<std::byte>`, a `slice<byte>`) converts to this span
   and is copied.
4. Reads the file from a stream as `next` asks: the memory is the canvas and a block of the stream, never the whole
   file.

- (1–3) A file is bytes, so there is no form of text without an owner: a `string_view`, a literal, a `std::string`
  and a `std::vector<char>` do not compile, and a `string` passes as a member of the family.

## How it works

(1) keeps the object's own `as_slice()`: no copy, the frames holding the object the bytes lie in, so a piece keeps
its whole owner alive for as long as the frames live, and a `vector<byte>` is shared, not a snapshot. A member
without an `as_slice()` of its own (an `array<byte, N>`, an `inplace_vector<byte, N>`, whose bytes lie inside it) is
copied once, as a span is. (2) is (1) on the value: `gif::frames(io::read_file(p))` makes one large allocation,
the read, and no copy. (3) copies the bytes once into a managed buffer of their size, one allocation, which the
frames keep, before anything is read: a file that is not a GIF is copied, then refused. On an animation of 1 MiB, a
call of (1), the header and the frames' state, took about 0.3 µs, and the copy of (3) about 30 µs.

The canvas is made when the first image's data has come, not at the header, and the indices of a frame only once
the data left can hold them (an LZW code of 12 bits gives 4096 at most): first 8 bytes for each byte there to read
(the rest of a file in memory, a stream's block), 16 KB at least and all of them when that covers the frame; then,
filled, four times what the data made, or the whole frame when that is within six times. A claim whose data ends
early costs what the data made; a flat image of 2000 x 2000 from 30 KB of data takes two growths (1.2 MB copied).
The buffer is not zeroed: only what the data writes is touched. Both are let go of when `next` reports the end or an
error (the `errc::io` that follows a read of the stream that threw too), not when the frames are collected; until then
they and the decoder's tables are plain memory the collector's trigger counts, so frames let go of before their end
bring the cycle that collects them. The canvas's size is the header's, bounded by `o.limits.max_pixels`.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of the file |
| `in` | the stream the file is read from |
| `o` | the pixel format wanted and the limits; the default is `rgba8` and 100 million pixels |

## Return value

The frames, or the error of what was read: `errc::invalid_argument` for a `want` outside the list, `errc::corrupt`
for a file that is not a GIF, `errc::unexpected_end` for one that ends before its first image, `errc::too_large` for a
logical screen past `o.limits.max_pixels`, and (4) `errc::io` when the stream fails. An error in a frame comes from
`next`, where it is found, and so does `errc::corrupt` for a file of no image, at its trailer.

## Complexity

Linear in the bytes of the header, the color table and the extensions before the first image; (3), and (1–2) for a
member without an `as_slice()` of its own, also linear in the size of the file, its copy. Each frame is decoded by
`next`, linear in its bytes and in the pixels of the canvas.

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

The loop count comes from NETSCAPE2.0 (or ANIMEXTS1.0) and counts how many times the animation plays:
[loop_count](../frames/loop_count.md) is 0 for forever, `n + 1` for the file's `n` (the first play and `n` more), 1
for a file that says nothing. The extensions before the first frame are read here, so `loop_count()` is known at
once for the files that put it there.

The delay of a frame is what the file says, in hundredths of a second, 0 as often as not. Browsers show 0 and 10 ms
as 100 ms; the module leaves that to the program.

`o.limits.max_total_pixels` does not bound the frames: [next](../frames/next.md) gives them one at a time, and the
program decides how many it keeps.

(4) asks a stream with only `async_read` at most 32 KB a read, since each read of it takes a managed block of the
request's size ([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KB at most for each piece the stream
gives, about 8 bytes of block a byte of a stream that gives 4 KB a read, so the blocks grow with the file and not with
the file times what is read ahead.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

#include <chrono>

using namespace sgcl;

int main() {
    vector<byte> file = io::read_file("tests/codec/fuzz/seeds/gif_decode/fire.gif");
    codec::frames clip = codec::gif::frames(file);
    println("{}x{}, plays {} (0: forever)", clip.width(), clip.height(), clip.loop_count());
    int count = 0;
    std::chrono::milliseconds total{0};
    while (optional<codec::frame> shown = clip.next()) {
        total += std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::nanoseconds(shown->delay));
        ++count;
    }
    println("{} frames, {} ms for one play", count, total.count());
}
```

Output:

```text
30x60, plays 0 (0: forever)
33 frames, 1650 ms for one play
```

## See also

- [decode](decode.md): the first frame alone
- [codec::decode_frames](../decode_frames.md): GIF, WebP or APNG, told by its signature
- [frames](../frames/README.md), [frame](../frame.md)
- [sgcl::codec::gif](README.md)
