[sgcl](../../README.md) › [core](../README.md)

# sgcl::stacktrace

```cpp
#include <sgcl/core/stacktrace.h>   // not in <sgcl/core.h>

namespace sgcl {
    class stacktrace;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::stacktrace` is the frames of the calling thread, as C++23's `std::stacktrace`: taken by
[current()](current.md), innermost first, each a [stacktrace_entry](../stacktrace_entry/README.md) that says its
function, its image and, where the image has debug information, its source file and line. A handle of one word:
copies share the frames, which never change. Always the library's own: libc++ has no `std::stacktrace`, and
libstdc++'s needs a library of its own and answers `std::string`.

The names and the lines are read from the images by the library itself: the image's symbol table and the
debug map of a Mach-O program (the functions and object files `ld` records), the DWARF of a dSYM beside it or of
the object files, an ELF image's own sections or its separate debug file, the PDB through DbgHelp on Windows. A
build without `-g` has the names and no files.

## Rules

- A copy shares the frames; [current()](current.md) is the only way to make a non-empty one.
- An entry is a plain value (an address): it may be kept anywhere and asked later, from any thread.

## How it works

[current()](current.md) walks the frames (arm64's frame records, the system's unwinder elsewhere) and keeps their
addresses in one managed object: no image is read. The first time an entry of an image is asked what it is, the
image is mapped, its symbols and its debug map read, and an index of its DWARF made — the compile units' address
ranges (a range list read once, however many units name it), then a line program's table when an address falls
in a unit of it, one table per program, 16 bytes a row — and kept for the process under one lock. The images
hold at most 64 MB in all, their indexes and the sections decompressed for them (an ELF's compressed sections)
together, and at most 4096 images: room is made before an image is read or a table made, the least recently used
images dropped first, and what would still not fit is not kept (an index past the room is dropped, a table past it
not made: the frame keeps its name, without a file and line). Making an index takes memory in proportion to the
debug data it reads, never more (a relocation table, a range list and a line program are each read once). Every
offset of the data is checked against its section and the reading bounded by its bytes (a file on the disk is data
like any other). A later question about the same image is a binary search.

An ELF's compressed debug sections (`SHF_COMPRESSED`, zlib or zstd) are decompressed by the decoders of
[compress](../../compress/README.md), which a program links by including `sgcl/compress.h`; the shared library
always has them. A program on the static library that does not include it reads no compressed section: its frames
keep their names, without a file and line, as when a section does not fit in the 64 MB. Asking whether the decoders
are there costs one atomic load a file read.

## Member types

| Type | Definition |
|---|---|
| `value_type` | [stacktrace_entry](../stacktrace_entry/README.md) |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `const_iterator`, `iterator` | a random-access iterator whose element is a `stacktrace_entry` |

## Member functions

| Function | Description |
|---|---|
| (constructor) | an empty trace; the copy and the move share the frames |
| [current](current.md) | the calling thread's frames |
| [size](size.md) | the number of frames |
| [empty](empty.md) | checks whether there is no frame |
| [operator[]](operator_at.md) | a frame |
| [at](at.md) | a frame, checked |
| [begin](begin.md) | an iterator to the first frame |
| [end](end.md) | an iterator past the last frame |
| [to_string](to_string.md) | a line per frame |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two traces hold the same frames |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

SGCL_NOINLINE stacktrace where() {
    stacktrace t = stacktrace::current();
    return t;
}

int main() {
    stacktrace t = where();
    println("{} frames", t.size());
    for (stacktrace_entry e : t) {
        println("{}", e.description());
    }
}
```

Sample output:

```text
2 frames
main
start
```

## See also

- [stacktrace_entry](../stacktrace_entry/README.md): a frame
- [README: Classes](../README.md#classes)
