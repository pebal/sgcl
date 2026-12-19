[sgcl](../README.md) › [hash](README.md)

# sgcl::hash::crc_model

```cpp
#include <sgcl/hash/crc.h>   // or <sgcl/hash.h>

namespace sgcl::hash {
    struct crc_model {
        unsigned width = 32;
        uint64_t poly = 0x04C11DB7;
        uint64_t init = 0xFFFFFFFF;
        bool refin = true;
        bool refout = true;
        uint64_t xorout = 0xFFFFFFFF;
        uint8_t catalogue = 0;

        friend constexpr bool operator==(const crc_model& a, const crc_model& b) noexcept;

        static const crc_model crc8_smbus, crc16_modbus, crc32_mpeg_2, crc64_ecma_182 /* ... */;
    };
}
```

`sgcl::hash::crc_model` is a CRC as the Rocksoft model describes one (Ross Williams, "A Painless Guide to CRC Error
Detection Algorithms") and as the [CRC catalogue](https://reveng.sourceforge.io/crc-catalogue/) lists hundreds: what
a [crc](crc/README.md) computes. Its named constants are the catalogue's models under the catalogue's names in
snake_case, and the aliases protocols use for some of them; a model a document gives as numbers is written as an
aggregate, `{.width = 16, .poly = 0x8005, .init = 0xFFFF, .refin = true, .refout = true, .xorout = 0}`.

## Rules

- `poly` is the polynomial's normal form without its top term (0x1021 for x^16 + x^12 + x^5 + 1), as the
  catalogue writes it, whatever the bit order; `init` is the register's start unreflected, as the catalogue writes
  it too.
- `catalogue` is set by the named models: the index of the table the compiler made for them. A model of one's own
  leaves it 0; a wrong index is ignored, the six parameters checked against it. Two models are equal when their six
  parameters are.
- The default is CRC-32/ISO-HDLC's parameters, without its table: `crc_model::crc32_iso_hdlc` is the fast one.

## Member objects

| Member | Description |
|---|---|
| `width` | the CRC's bits, 1 to 64; 32 by default |
| `poly` | the polynomial, its normal form without x^width |
| `init` | the register's start |
| `refin` | the bytes go in least significant bit first |
| `refout` | the register comes out reflected |
| `xorout` | what the result is XORed with |
| `catalogue` | the table of a named model; 0 for one's own |

The named models, static constants of `crc_model`; the CRC of the nine bytes `123456789` is the catalogue's check of a
model.

| Constant | Catalogue name | Width | Poly | Init | Refin | Refout | Xorout | Check |
|---|---|---|---|---|---|---|---|---|
| `crc4_g_704` | CRC-4/G-704 | 4 | `0x3` | `0x0` | true | true | `0x0` | `0x7` |
| `crc5_usb` | CRC-5/USB | 5 | `0x05` | `0x1f` | true | true | `0x1f` | `0x19` |
| `crc7_mmc` | CRC-7/MMC | 7 | `0x09` | `0x00` | false | false | `0x00` | `0x75` |
| `crc8_smbus` | CRC-8/SMBUS | 8 | `0x07` | `0x00` | false | false | `0x00` | `0xf4` |
| `crc8` | CRC-8 (CRC-8/SMBUS) | 8 | `0x07` | `0x00` | false | false | `0x00` | `0xf4` |
| `crc8_maxim_dow` | CRC-8/MAXIM-DOW (1-Wire) | 8 | `0x31` | `0x00` | true | true | `0x00` | `0xa1` |
| `crc8_autosar` | CRC-8/AUTOSAR | 8 | `0x2f` | `0xff` | false | false | `0xff` | `0xdf` |
| `crc8_bluetooth` | CRC-8/BLUETOOTH | 8 | `0xa7` | `0x00` | true | true | `0x00` | `0x26` |
| `crc8_cdma2000` | CRC-8/CDMA2000 | 8 | `0x9b` | `0xff` | false | false | `0x00` | `0xda` |
| `crc8_i_432_1` | CRC-8/I-432-1 (ITU) | 8 | `0x07` | `0x00` | false | false | `0x55` | `0xa1` |
| `crc8_sae_j1850` | CRC-8/SAE-J1850 | 8 | `0x1d` | `0xff` | false | false | `0xff` | `0x4b` |
| `crc8_wcdma` | CRC-8/WCDMA | 8 | `0x9b` | `0x00` | true | true | `0x00` | `0x25` |
| `crc8_rohc` | CRC-8/ROHC | 8 | `0x07` | `0xff` | true | true | `0x00` | `0xd0` |
| `crc8_dvb_s2` | CRC-8/DVB-S2 | 8 | `0xd5` | `0x00` | false | false | `0x00` | `0xbc` |
| `crc10_atm` | CRC-10/ATM | 10 | `0x233` | `0x000` | false | false | `0x000` | `0x199` |
| `crc11_flexray` | CRC-11/FLEXRAY | 11 | `0x385` | `0x01a` | false | false | `0x000` | `0x5a3` |
| `crc15_can` | CRC-15/CAN | 15 | `0x4599` | `0x0000` | false | false | `0x0000` | `0x059e` |
| `crc16_arc` | CRC-16/ARC | 16 | `0x8005` | `0x0000` | true | true | `0x0000` | `0xbb3d` |
| `crc16_modbus` | CRC-16/MODBUS | 16 | `0x8005` | `0xffff` | true | true | `0x0000` | `0x4b37` |
| `crc16_xmodem` | CRC-16/XMODEM | 16 | `0x1021` | `0x0000` | false | false | `0x0000` | `0x31c3` |
| `crc16_ibm_3740` | CRC-16/IBM-3740 | 16 | `0x1021` | `0xffff` | false | false | `0x0000` | `0x29b1` |
| `crc16_ccitt_false` | CRC-16/CCITT-FALSE (CRC-16/IBM-3740) | 16 | `0x1021` | `0xffff` | false | false | `0x0000` | `0x29b1` |
| `crc16_kermit` | CRC-16/KERMIT | 16 | `0x1021` | `0x0000` | true | true | `0x0000` | `0x2189` |
| `crc16_ccitt` | CRC-16/CCITT (CRC-16/KERMIT) | 16 | `0x1021` | `0x0000` | true | true | `0x0000` | `0x2189` |
| `crc16_ibm_sdlc` | CRC-16/IBM-SDLC | 16 | `0x1021` | `0xffff` | true | true | `0xffff` | `0x906e` |
| `crc16_x_25` | CRC-16/X-25 (CRC-16/IBM-SDLC) | 16 | `0x1021` | `0xffff` | true | true | `0xffff` | `0x906e` |
| `crc16_usb` | CRC-16/USB | 16 | `0x8005` | `0xffff` | true | true | `0xffff` | `0xb4c8` |
| `crc16_dnp` | CRC-16/DNP | 16 | `0x3d65` | `0x0000` | true | true | `0xffff` | `0xea82` |
| `crc16_maxim_dow` | CRC-16/MAXIM-DOW | 16 | `0x8005` | `0x0000` | true | true | `0xffff` | `0x44c2` |
| `crc16_genibus` | CRC-16/GENIBUS | 16 | `0x1021` | `0xffff` | false | false | `0xffff` | `0xd64e` |
| `crc16_mcrf4xx` | CRC-16/MCRF4XX | 16 | `0x1021` | `0xffff` | true | true | `0x0000` | `0x6f91` |
| `crc16_spi_fujitsu` | CRC-16/SPI-FUJITSU | 16 | `0x1021` | `0x1d0f` | false | false | `0x0000` | `0xe5cc` |
| `crc16_umts` | CRC-16/UMTS | 16 | `0x8005` | `0x0000` | false | false | `0x0000` | `0xfee8` |
| `crc16_dect_r` | CRC-16/DECT-R | 16 | `0x0589` | `0x0000` | false | false | `0x0001` | `0x007e` |
| `crc16_t10_dif` | CRC-16/T10-DIF | 16 | `0x8bb7` | `0x0000` | false | false | `0x0000` | `0xd0db` |
| `crc16_en_13757` | CRC-16/EN-13757 (M-Bus) | 16 | `0x3d65` | `0x0000` | false | false | `0xffff` | `0xc2b7` |
| `crc16_profibus` | CRC-16/PROFIBUS | 16 | `0x1dcf` | `0xffff` | false | false | `0xffff` | `0xa819` |
| `crc24_openpgp` | CRC-24/OPENPGP | 24 | `0x864cfb` | `0xb704ce` | false | false | `0x000000` | `0x21cf02` |
| `crc24_ble` | CRC-24/BLE | 24 | `0x00065b` | `0x555555` | true | true | `0x000000` | `0xc25a56` |
| `crc32_iso_hdlc` | CRC-32/ISO-HDLC (zlib, gzip, zip, PNG) | 32 | `0x04c11db7` | `0xffffffff` | true | true | `0xffffffff` | `0xcbf43926` |
| `crc32_iscsi` | CRC-32/ISCSI (Castagnoli) | 32 | `0x1edc6f41` | `0xffffffff` | true | true | `0xffffffff` | `0xe3069283` |
| `crc32_bzip2` | CRC-32/BZIP2 | 32 | `0x04c11db7` | `0xffffffff` | false | false | `0xffffffff` | `0xfc891918` |
| `crc32_mpeg_2` | CRC-32/MPEG-2 | 32 | `0x04c11db7` | `0xffffffff` | false | false | `0x00000000` | `0x0376e6e7` |
| `crc32_cksum` | CRC-32/CKSUM (POSIX cksum) | 32 | `0x04c11db7` | `0x00000000` | false | false | `0xffffffff` | `0x765e7680` |
| `crc32_jamcrc` | CRC-32/JAMCRC | 32 | `0x04c11db7` | `0xffffffff` | true | true | `0x00000000` | `0x340bc6d9` |
| `crc32_autosar` | CRC-32/AUTOSAR | 32 | `0xf4acfb13` | `0xffffffff` | true | true | `0xffffffff` | `0x1697d06a` |
| `crc32_base91_d` | CRC-32/BASE91-D | 32 | `0xa833982b` | `0xffffffff` | true | true | `0xffffffff` | `0x87315576` |
| `crc32_aixm` | CRC-32/AIXM | 32 | `0x814141ab` | `0x00000000` | false | false | `0x00000000` | `0x3010bf7f` |
| `crc32_xfer` | CRC-32/XFER | 32 | `0x000000af` | `0x00000000` | false | false | `0x00000000` | `0xbd0be338` |
| `crc32_cd_rom_edc` | CRC-32/CD-ROM-EDC | 32 | `0x8001801b` | `0x00000000` | true | true | `0x00000000` | `0x6ec2edc4` |
| `crc64_xz` | CRC-64/XZ | 64 | `0x42f0e1eba9ea3693` | `0xffffffffffffffff` | true | true | `0xffffffffffffffff` | `0x995dc9bbdf1939fa` |
| `crc64_ecma_182` | CRC-64/ECMA-182 | 64 | `0x42f0e1eba9ea3693` | `0x0` | false | false | `0x0` | `0x6c40df5f0b497347` |
| `crc64_go_iso` | CRC-64/GO-ISO | 64 | `0x000000000000001b` | `0xffffffffffffffff` | true | true | `0xffffffffffffffff` | `0xb90956c775a41001` |
| `crc64_we` | CRC-64/WE | 64 | `0x42f0e1eba9ea3693` | `0xffffffffffffffff` | false | false | `0xffffffffffffffff` | `0x62ec59e3f1a4f00a` |
| `crc64_redis` | CRC-64/REDIS | 64 | `0xad93d23594c935a9` | `0x0` | true | true | `0x0` | `0xe9c6d914c4b8d9ca` |
| `crc64_nvme` | CRC-64/NVME | 64 | `0xad93d23594c93659` | `0xffffffffffffffff` | true | true | `0xffffffffffffffff` | `0xae8b14860a799888` |

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", hash::crc_model::crc16_ccitt_false == hash::crc_model::crc16_ibm_3740);
    hash::crc_model modbus{.width = 16, .poly = 0x8005, .init = 0xFFFF, .refin = true, .refout = true, .xorout = 0};
    println("{}", modbus == hash::crc_model::crc16_modbus);
    println("{:04x}", hash::crc::of("123456789", modbus));
}
```

Output:

```text
true
true
4b37
```

## See also

- [crc](crc/README.md): the hasher of a model
- [sgcl::hash](README.md)
