[sgcl](../../README.md) › [compress](../README.md) › [zstd](../zstd/README.md) › [dictionary](README.md)

# sgcl::compress::zstd::dictionary::train

```cpp
static expected<dictionary, error> train(const vector<slice<const byte>>& samples,                 // (1)
                                         size_t size = 112640);
static expected<dictionary, error> train(const vector<slice<const byte>>& samples, size_t size,    // (2)
                                         const train_options& o);
```

Trains a dictionary of zstd's format, of at most `size` bytes, on samples of the data it is to compress: records of
one kind (JSON documents, the rows of a table, the messages of a queue, the bodies of an API), each one a sample.
What `zstd --train` and libzstd's `ZDICT_trainFromBuffer` make, and read by them: the content is chosen by the cover
algorithm (segments of the samples whose d-mers occur most often, in its hashed form, fastCover), the entropy tables
are counted from the samples compressed with that content, and the three repeated offsets are the format's first ones.
The dictionary then makes each record a frame of its own that compresses as if the others came before it; it is given
to [compress](../zstd/compress.md), the [writer](../zstd-writer/README.md) and the readers through the
[options](../zstd-options.md), and kept with [bytes](bytes.md).

1. With zstd's defaults: the segment size searched, the d-mers of 8 bytes, the level 3, a random id; a size of 110 KB
   unless given, as `zstd --train`'s.
2. With the [options](../zstd-dictionary-train_options.md): the id, the level, the segment size, the d-mer size.

When the segment size is not given, it is searched as `zstd --train` searches it: the content made for five sizes
from 50 to 2000 bytes from three quarters of the samples, each content's dictionary measured by compressing the other
quarter with it, the smallest total taken and its tables counted from all the samples. A content smaller than
`size` comes out when the samples hold less that is worth keeping.

The tables take about 150 to 300 bytes of `size` (more for samples of every byte value), and the content keeps 8 bytes
at least, which the third repeated offset reaches into (filled from the samples' last bytes when they hold less worth
keeping); a size that leaves no room for both is refused rather than making a dictionary that does not parse, as
`ZDICT_trainFromBuffer` refuses it.

## Parameters

| Parameter | Description |
|---|---|
| `samples` | the samples, each the bytes of one record; managed ones kept alive by the slices |
| `size` | the dictionary's largest size in bytes, its tables included; 256 at least |
| `o` | the id, the level, the segment size `k` and the d-mer size `d` |

## Return value

The dictionary, or the [error](../error/README.md) `errc::invalid_argument` when the samples are fewer than 5 or hold
fewer than 8 bytes together, or when `size` leaves no room for the tables and 8 bytes of content.

## Complexity

Linear in the samples' bytes for each segment size tried: the d-mers counted once, each epoch of the samples scanned
with a window, and the samples compressed against each content made.

## Exceptions

- `invalid_argument` when `size` is under 256, or an option is out of its range (`level` 1 to 22, `k` 16 to 2048 or
  0, `d` 6 or 8).

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> records;
    for (int i : range(2000)) {
        records.push_back("{\"id\":" + to_string(i) + ",\"name\":\"user" + to_string(i * 7919 % 10007) + "\",\"role\":\"" +
                          (i % 3 ? "reader" : "writer") + "\",\"active\":" + to_string(i % 2 == 0) + "}");
    }
    vector<slice<const byte>> samples;
    for (auto& r : records) {
        samples.push_back(r);
    }
    auto d = compress::zstd::dictionary::train(samples, 4096, {.id = 1000});
    println("{} {}", d->id(), d->bytes().size() <= 4096);

    size_t alone = 0, with = 0;
    for (auto& r : records) {
        alone += compress::zstd::compress(r).size();
        with += compress::zstd::compress(r, {.dictionary = *d}).size();
    }
    println("{}", with * 2 < alone);
}
```

Output:

```text
1000 true
true
```

## See also

- [train_options](../zstd-dictionary-train_options.md): what (2) takes
- [bytes](bytes.md): the dictionary to keep in a file
- [parse](parse.md): a dictionary read back, or one `zstd --train` made
- [sgcl::compress::zstd::dictionary](README.md)
