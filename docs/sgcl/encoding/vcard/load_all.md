[sgcl](../../README.md) › [encoding](../README.md) › [vcard](README.md)

# sgcl::encoding::vcard::load_all

```cpp
static expected<vector<vcard>, error> load_all(string_view path);
```

Every card of a file, read with the default options: an address book, as [parse_all](parse_all.md) reads its text. A
file of one card is read by [load](../mixin/file_format/load.md), which refuses more than one, and in a task by
`async_load`, both [mixin::file_format's](../mixin/file_format/README.md). The path is given as a
[string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`, a
literal, a `char*` or a `const char*` up to its NUL; the file's handle keeps its path, so a string of it is made
beside the open.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |

## Return value

The cards, or the [error](../error/README.md): [parse](parse.md)'s, with its line and column, for the text;
`limit_exceeded` without a place for a file past `max_size` (64 MiB), no more than `max_size` + 1 bytes of it read;
`io` without a place, `io_error()` saying why, for a file that does not open or read.

## Complexity

Linear in the length of the file.

## Exceptions

What a read of the file throws.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("contacts.vcf", "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Ann\r\nEND:VCARD\r\n"
                                   "BEGIN:VCARD\r\nVERSION:4.0\r\nFN:Bob\r\nEND:VCARD\r\n");
    println(encoding::vcard::load_all("contacts.vcf")->size());
    println(encoding::vcard::load("contacts.vcf").error().message());
}
```

Output:

```text
2
1:1: more than one VCARD
```

## See also

- [parse_all](parse_all.md): the cards of a text
- [load, async_load](../mixin/file_format/load.md), [save, async_save](../mixin/file_format/save.md): one card, from
  a file and into one
- [sgcl::encoding::vcard](README.md)
