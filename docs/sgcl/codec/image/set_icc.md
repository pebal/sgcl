[sgcl](../../README.md) › [codec](../README.md) › [image](README.md)

# sgcl::codec::image::set_icc

```cpp
void set_icc(span<const byte> bytes) noexcept;
```

Sets the ICC profile of the image to a copy of `bytes`, which [icc](icc.md) then gives: the profile that says what
colors the pixels mean. Empty bytes remove it. The module does not check the profile: it is the program's, and
[png::encode](../png/encode.md), [jpeg::encode](../jpeg/encode.md), [webp::encode](../webp/encode.md) and
[tiff::encode](../tiff/encode.md) write it into the file with the pixels as they are. The one thing they read is the
color space its header names (bytes 16 to 19, `RGB `, `GRAY`, `CMYK`, …): a profile of a color space other than the
pixels written is left out (a CMYK profile of a `cmyk8` image written as RGB, a gray one over a palette of RGB), and
a profile without a header they can read is written as it is. [heif::encode](../heif/encode.md) keeps only a profile
the system reads as one of the image's own color model.

The image is a handle: every copy of the handle sees the new profile.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the ICC profile, or empty for none |

## Return value

None.

## Complexity

Linear in the size of the profile.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    codec::image photo(9, 7, codec::pixel_format::rgb8);
    vector<byte> profile(300, byte('p'));  // bytes no ICC color space names
    photo.set_icc(profile);
    codec::image kept = codec::png::decode(codec::png::encode(photo));
    println("{} bytes, {} through PNG", photo.icc().size(), kept.icc().size());
    photo.set_icc({});
    println("{} bytes", photo.icc().size());
}
```

Output:

```text
300 bytes, 300 through PNG
0 bytes
```

## See also

- [icc](icc.md): the ICC profile
- [set_exif](set_exif.md): sets the EXIF block
- [sgcl::codec::image](README.md)
