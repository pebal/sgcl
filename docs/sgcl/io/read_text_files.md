[sgcl](../README.md) › [io](README.md)

# sgcl::io::read_text_files

```cpp
#include <sgcl/io/text_files.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<sorted_map<string, string>, error> read_text_files(const fs& tree, string_view pattern,
                                                                const text_files_options& options = {});
}
```

The text of every file of `tree` whose name matches `pattern` ([glob_pattern](glob_pattern/README.md)'s syntax:
`"**/*.html"`, `"mail/*.{txt,html}"`), by its name in the tree (`"mail/welcome.txt"`): what a set of templates
([txt::stencil_set](../txt/stencil_set/README.md)), a catalogue of translations or the assets of a server read at
startup — from the disk ([dir_fs](dir_fs.md)), from memory ([memory_fs](memory_fs.md)) or from files compiled into
the program ([embedded_fs](embedded_fs.md)). A file that is not UTF-8 is an error naming it; more files or bytes than
[text_files_options](text_files_options.md) allows is `limit_exceeded` naming the file past the limit, found before
that file is read (one grown since its stat, at most one byte past the limit into its reading).

## How it works

The tree is walked from its root without recursion: a directory's listing ([fs::read_dir](fs/read_dir.md)) is read whole
and dropped before the next, its files taken in order and its directories after them. A file whose name the pattern
matches is asked its size and type ([fs::stat](fs/stat.md), which follows a link) before it is read, so a file past
`max_bytes` is never read, and one that is not a regular file — a FIFO, whose opening would wait for a writer for good,
a device — is refused, not opened; then read ([fs::open](fs/open.md)) at most one byte past what `max_bytes` leaves, so
a file grown since its stat (one being appended to) is refused there and not read to its end, and checked as UTF-8.
`max_bytes` may be the type's maximum: the buffer of a file grown since its stat then grows to what a string holds at
most, and a file past that is refused (`read_text_files: more than a string holds`).

A file is closed as soon as its reading ends, whatever ended it — its end, a read's error, a file grown past its stat, a
throw out of the reading (a program's file system whose read throws), which leaves the call after the close — on the
thread that calls, before its text is checked and before the next file is opened; a close's error is not reported, the
bytes having been read. A file refused before its reading (past `max_files`, past `max_bytes` by its stat, not a regular
file) is never opened. So whatever the call returns or throws, it holds no descriptor of the tree's files when it
returns, and none waits for the collector: what stays open is the tree's own, a [dir_fs](dir_fs.md)'s root, until
[fs::close](fs/close.md). One read of a listing per directory; one stat, one open, its reads (for a file as its stat
found it, its bytes and one more finding its end) and one close per file matched; the memory is the files' text, their
names and the map's nodes.

## Parameters

| Parameter | Description |
|---|---|
| `tree` | the file system |
| `pattern` | the glob the names match |
| `options` | the most files and bytes |

## Return value

The text of each file by its name, or the [error](error/README.md), its path the file's name: the glob's
(`errc::invalid_pattern`), the file system's, [errc::limit_exceeded](errc.md) for a file past `max_files` or
`max_bytes` or past what a string holds (operations `read_text_files: more than max_files files`,
`read_text_files: more than max_bytes bytes`, `read_text_files: more than a string holds`), or
`errc::invalid_argument` for a file that is not a regular file or not UTF-8 (`read_text_files: not a regular file`,
`read_text_files: not UTF-8`).

## Complexity

Linear in the entries of the tree and the bytes of the files matched.

## Exceptions

`std::logic_error` when `tree` is an empty fs (default-constructed), at the call.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.mkdir_all("mail");
    tree.write_file("layout.html", "<main></main>");
    tree.write_file("mail/welcome.html", "<p>hi</p>");
    tree.write_file("notes.txt", "x");
    auto files = io::read_text_files(tree, "**/*.html").value();
    for (const auto& [name, text] : files) {
        println("{}: {}", name, text);
    }
    return 0;
}
```

Output:

```text
layout.html: <main></main>
mail/welcome.html: <p>hi</p>
```

## See also

- [watch_text_files](watch_text_files.md): the same files kept current
- [text_files_options](text_files_options.md)
- [glob_pattern](glob_pattern/README.md), [fs](fs/README.md)
- [txt::stencil_set](../txt/stencil_set/README.md)
