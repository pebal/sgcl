[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::load, save

```cpp
static expected<plist, error> load(string_view path);                          // (1)
expected<void, error> save(string_view path, format f = format::xml) const;    // (2)
```

1. The property list of a file, read whole and [parsed](parse.md) in either form.
2. The property list written into a file, made or written over, in the [form](../plist-format.md) asked.

Their forms for a task, `plist::async_load(path)` and `p.async_save(path)` in the XML form, are
[mixin::file_format's](../mixin/file_format/load.md): (1) and (2) run on the blocking pool, the value copied into
the task.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `f` | the form written |

## Return value

1. The value, or the [error](../error/README.md): `io` without a place for a file that does not open or read, or the
   error of parse.
2. Nothing, or `io` for a file that does not open or write; in the XML form `unsupported_value` without a place for
   a string or a key holding a control character other than tab, line feed and carriage return, or one that is no
   UTF-8, which XML cannot hold ([to_xml](to_xml.md)): nothing is written, and the binary form holds a control
   character.

## Complexity

Linear in the size of the file.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::plist::dictionary({{"Label", "com.example.job"}, {"RunAtLoad", true}})
        .save("job.plist", encoding::plist::format::binary)
        .value();
    auto job = encoding::plist::load("job.plist").value();
    println("{} {}", job["Label"].as_string(), job["RunAtLoad"].as_bool());
}
```

Output:

```text
com.example.job true
```

## See also

- [parse](parse.md)
- [async_load](../mixin/file_format/load.md), [async_save](../mixin/file_format/save.md): the same in a task
- [sgcl::encoding::plist](README.md)
