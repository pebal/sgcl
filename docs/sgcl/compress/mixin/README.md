[sgcl](../../README.md) › [compress](../README.md) › mixin

# sgcl::compress::mixin

```cpp
#include <sgcl/compress/mixin/compressor.h>   // namespace sgcl::compress::mixin; or <sgcl/compress.h>
```

The compressors of the module form a family ([the families of compress](../family/README.md)): a format of one
stream with the whole of the data in memory either way. A **mixin** of compress is a **provider**: a base class a
compressor names itself as the argument of (`class zlib : public mixin::compressor<zlib>`), which carries what every
compressor has beside its own compress of bytes, once — the form of `compress` for text, taken as a `string_view`.
It is the pattern of the [mixins of core](../../core/mixin/README.md), of [io](../../io/mixin/README.md) and of
[hash](../../hash/mixin/README.md): a flat CRTP base, no virtual method, no state.

A provider declares nothing: the class lists its family in its own line,
`using families = sgcl::families<compress::family::compressor>;`, and that line, with the contract, is what a
function asks for ([req::declares](../../core/req/declares.md)). The other families of compress — the archives to
read, the writers of an archive, the readers and writers of the streams — have no provider: what their members share
is the shape of a call, not a body, and the streams take the forms of a reader and a writer from io's providers,
[io::mixin::reader](../../io/mixin/reader/README.md) and [io::mixin::writer](../../io/mixin/writer/README.md).

## The rules

- A provider is a base of the class it names, `D`, and calls `D`'s members by name: [compressor](compressor/README.md)
  the class's static `compress(span<const byte>)`, and the same with the class's `options` where it has
  them. Its forms are static, so it reaches the class as `D::compress`.
- **The class's own method wins.** A class whose own `compress` hides the provider's forms, as C++ hides a base's
  name, names them beside its own with `using compressor::compress;`.
- **The forms are inline over the class's own work** and add nothing to it: a view of the text's bytes where they
  lie, no copy, and the class's compress of bytes. A call through a provider is a static call.
- **An empty base.** A compressor keeps its size, its layout and its manners: an empty class of static functions,
  an aggregate (`compress::zlib{}` is what it was), copied trivially.
- **Nothing taken by value.** The provider's default constructor is public and its copy constructor and assignment
  protected, so that a provider is never copied apart from its class.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [compressor](compressor/README.md) | `sgcl/compress/mixin/compressor.h` | `compress` of any text, the same in every format of one stream, over the class's compress of bytes; the provider of [family::compressor](../family/compressor.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [brotli](../brotli/README.md), [bzip2](../bzip2/README.md), [flate](../flate/README.md), [gzip](../gzip/README.md), [lz4](../lz4/README.md), [lzma](../lzma/README.md), [xz](../xz/README.md), [zlib](../zlib/README.md), [zstd](../zstd/README.md) | compressor | `compress` of a text, taken as a `string_view` (a string or a piece of one, a `std::string`, a literal), with the class's options or without |
| [snappy](../snappy/README.md) | compressor | the same without options: snappy has none |

## See also

- [the families of compress](../family/README.md): the contracts, and what each class declares
- [the mixins of io](../../io/mixin/README.md): the forms every reader and writer of a stream has
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [sgcl::compress](../README.md)
- `tests/compress/families.cpp`: every member, the provider's form, its forms on a class of the program, against
  compress of the bytes and decoded by the system's zlib
