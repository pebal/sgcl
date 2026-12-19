[sgcl](../../README.md) › [hash](../README.md)

# sgcl::hash::crc

```cpp
#include <sgcl/hash/crc.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    // a CRC of any model of the Rocksoft parameters
    class crc
    : public mixin::hasher<crc> {
    public:
        using families = sgcl::families<hash::family::hasher>;
    };
}
```

`sgcl::hash::crc` is a CRC of any [model](../crc_model.md): a width of 1 to 64 bits, a polynomial, a start, whether the
bytes go in and the register comes out reflected, and a final XOR, the parameters of the Rocksoft model and of the
[CRC catalogue](https://reveng.sourceforge.io/crc-catalogue/). The catalogue's models are named constants of
`crc_model` — `crc16_modbus` for Modbus RTU, `crc16_xmodem`, `crc16_ibm_3740` (CCITT-FALSE), `crc32_mpeg_2` for MPEG
transport streams, `crc8_autosar`, `crc24_openpgp` and 46 more — and a model of a protocol's own is written as six
numbers. Go has `crc32.MakeTable` and `crc64.MakeTable` for reflected polynomials of those widths; this is every width
and both bit orders. [crc32](../crc32/README.md), [crc32c](../crc32c/README.md), [crc64](../crc64/README.md) and
[crc64_iso](../crc64_iso/README.md) stay the types of the CRCs that formats name, with `combine` and `resume`.

## Rules

- **The value** is the CRC in the low `width` bits of a `uint64_t`; [digest](digest.md) is it in eight bytes, the
  most significant first, so a CRC of w bits is the last (w + 7) / 8 of them.
- **A model out of its range** (a width of 0 or past 64, a polynomial, a start or a final XOR wider than the width, an
  even polynomial) is the program's mistake: the constructor throws `std::invalid_argument`. Hashing never fails.
- **The paths.** A named model has a table of 256 entries made by the compiler, one lookup a byte, and on arm64 and
  x86-64 folding by carry-less multiplication from 8 bytes up, every width and both bit orders: 16 bytes a step,
  four independent lanes from 64 bytes. Its reflected models of 32 and 64 bits go through the engine of crc32 and
  crc64, slicing by eight below 32 bytes and folding from there. A model of the program's own has a table of 16
  entries made by the constructor, two lookups a byte. Nothing is allocated: the hasher is a plain value of some 200
  bytes, and a copy is a branch.
- **`value()` ends nothing**; **`reset()`** starts again from the model's start.

## Member objects

| Constant | Value | Description |
|---|---|---|
| `digest_size` | `8` | the size of [digest](digest.md) in bytes; `static constexpr size_t` |
| `block_size` | `1` | the bytes the algorithm takes at a time; `static constexpr size_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](crc.md) | a hasher of a model, of no bytes yet |

#### Modifiers

| Function | Description |
|---|---|
| [update](update.md) | hashes bytes |
| [reset](reset.md) | puts the hasher back at the model's start |

#### Observers

| Function | Description |
|---|---|
| [value](value.md) | the CRC of the bytes so far, in the low `width` bits |
| [digest](digest.md) | the value as eight bytes, the most significant first |
| [model](model.md) | the model the hasher computes |

#### From hash::mixin::hasher

The rest of the shape every hasher shares ([mixin::hasher](../mixin/hasher/README.md)).

| Function | Description |
|---|---|
| [update](../mixin/hasher/update.md) | hashes a text, a digest or a std::span of bytes |
| [copy_from, async_copy_from](../mixin/hasher/copy_from.md) | hashes a stream to its end |
| [of](../mixin/hasher/of.md) | the CRC of bytes or a text in one call, of a model (static) |

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a Modbus RTU frame: the CRC goes after it, its low byte first
    unsigned char frame[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0A};
    uint64_t c = hash::crc::of(span<const byte>(reinterpret_cast<const byte*>(frame), 6),
                               hash::crc_model::crc16_modbus);
    println("{:02x} {:02x}", c & 0xFF, c >> 8);

    // the catalogue's check, the CRC of "123456789"
    println("{:04x}", hash::crc::of("123456789", hash::crc_model::crc16_xmodem));
    println("{:08x}", hash::crc::of("123456789", hash::crc_model::crc32_mpeg_2));

    // a model of one's own: CRC-16/ARC written as its six parameters
    hash::crc_model arc{.width = 16, .poly = 0x8005, .init = 0, .refin = true, .refout = true,
                        .xorout = 0};
    println("{:04x}", hash::crc::of("123456789", arc));
}
```

Output:

```text
c5 cd
31c3
0376e6e7
bb3d
```

## See also

- [family::hasher](../family/hasher.md): the family it declares
- [crc_model](../crc_model.md): the parameters and the named models
- [crc32](../crc32/README.md), [crc64](../crc64/README.md): the CRCs formats name, with `combine`
- [sgcl::hash](../README.md)
