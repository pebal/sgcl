[sgcl](../README.md) › [compress](README.md) › [zstd](zstd/README.md) › [dictionary](zstd-dictionary/README.md)

# sgcl::compress::zstd::dictionary::train_options

```cpp
#include <sgcl/compress/zstd.h>   // or <sgcl/compress.h>

namespace sgcl::compress {
    class zstd {
    public:
        class dictionary {
        public:
            struct train_options {
                uint32_t id = 0;
                int level = 3;
                unsigned k = 0;
                unsigned d = 8;
            };
        };
    };
}
```

`sgcl::compress::zstd::dictionary::train_options` is what [train](zstd-dictionary/train.md) takes besides the samples
and the size: the parameters of `zstd --train` that matter, with its defaults. An aggregate: `{.id = 7}`, the other
fields at their defaults.

## Member objects

| Member | Description |
|---|---|
| `id` | the dictionary's id, which every frame made with it names; 0 (the default): a random one from 32768 to 2^31 - 1, as zstd picks one (the ids below are for dictionaries registered with the format) |
| `level` | the level whose matches the entropy tables are counted from, 1 to 22; 3 by default, zstd's |
| `k` | the size in bytes of the segments the content is made of, 16 to 2048; 0 (the default): searched, five sizes from 50 to 2000 |
| `d` | the bytes of the d-mers the segments are scored by, 6 or 8; 8 by default, zstd's |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> lines;
    for (int i : range(500)) {
        lines.push_back("level=info msg=\"request served\" status=" + to_string(200 + i % 3) + " path=/item/" + to_string(i));
    }
    vector<slice<const byte>> samples;
    for (auto& l : lines) {
        samples.push_back(l);
    }
    auto d = compress::zstd::dictionary::train(samples, 2048, {.id = 77, .k = 200, .d = 6});
    println("{}", d->id());
    auto frame = compress::zstd::compress(lines[3], {.dictionary = *d});
    println("{}", compress::zstd::dictionary_id(frame));
}
```

Output:

```text
77
77
```

## See also

- [train](zstd-dictionary/train.md)
- [sgcl::compress::zstd::dictionary](zstd-dictionary/README.md)
