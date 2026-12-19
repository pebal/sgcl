[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::avro_options

```cpp
#include <sgcl/encoding/avro.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    struct avro_options {
        size_t max_depth = 64;
        uint64_t max_items = uint64_t(1) << 24;
        uint64_t max_bytes = uint64_t(1) << 28;
    };
}
```

`sgcl::encoding::avro_options` is what a decoding of Avro accepts: how deep values nest and how large one array, map,
string or bytes value may be. A fields struct given to [avro::decode](avro/decode.md),
[decode_json](avro/decode_json.md) and an [office::avro_file_reader](../office/avro_file_reader/README.md).

## Rules

- Plain data: it holds no pointer and lives anywhere.
- A count or a length the data declares is believed only as far as the bytes left can hold it, whatever these
  bounds allow; and a datum walks at most 1024 values, its schema's free walk and 16 a byte of its data (the
  [avro](avro/README.md#how-it-works) page says how), whatever its schema's shape and `max_depth`.

## Member objects

| Object | Description |
|---|---|
| `max_depth` | records, arrays, maps and unions inside one another; 64. A decoding into a type stops at 128 whatever it says (its walk recurses, about 260 to 320 bytes of stack a level in an optimized build, and refuses a datum nested past what the thread's stack holds before the stack ends), a decoding into json goes on to `max_depth` on the heap |
| `max_items` | the elements of one array or map, the records of a container's block; 2^24 |
| `max_bytes` | one bytes or string value, a container's block; 256 MiB |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::avro_schema list("{\"type\": \"array\", \"items\": \"int\"}");
    auto ints = encoding::json::parse("[1, 2, 3]").value();
    auto bytes = encoding::avro::encode_json(ints, list).value();
    println(encoding::avro::decode_json(bytes, list, {.max_items = 2}).error().message());
}
```

Output:

```text
offset 1: an array or map past avro_options::max_items
```

## See also

- [avro](avro/README.md)
- [sgcl::encoding](README.md)
