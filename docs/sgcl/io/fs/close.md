[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::close

```cpp
expected<void, error> close() const;
```

Lets go at once of what the tree holds of the system, as Go's `os.Root.Close`: without it, that is held until the
collector frees the tree, which may be long after its last use. What each tree does:

- A [dir_fs](../dir_fs.md) closes its root directory's descriptor once the calls in progress on the tree end: the
  call that ends last closes it, or the close itself when none is in progress, and it is closed once. Every call on
  the tree after the close answers `EBADF` (`std::errc::bad_file_descriptor`) with its operation and name, as a closed
  [fs_file](../fs_file/README.md) does, once the name has passed the value's check of a valid name. A file opened
  from the tree before — [open](open.md)'s reader, [open_file](open_file.md)'s `fs_file` — stays open on its own
  descriptor until its own close.
- A [sub](sub.md) and a [mapped_fs](../mapped_fs.md) close the tree they stand on; an [overlay](../overlay.md) closes
  both of its trees.
- A [memory_fs](../memory_fs.md) and an [embedded_fs](../embedded_fs.md) hold nothing of the system: the close does
  nothing, and they go on working.
- A file system of the program's is closed by its own `expected<void, error> close() const` where it has one; one
  without it is left as it is, and the close answers success. A `close()` of another shape — giving another result
  (`void`, `bool`), or one a `const` object cannot call — is refused at compile time: such a class does not bind to
  the value ([the constructor](fs.md)), rather than have a close the value would never call.

The copies of the value share the tree, so the close is theirs too; the value itself stays as it was:
[operator bool](operator_bool.md) and [==](operator_cmp.md) answer as before. A second close does nothing.
[watch_text_files](../watch_text_files.md) closes the tree it makes when its work ends.

## How it works

A dir_fs counts the calls in progress on its root: each call adds one atomic increment at its start and one decrement
at its end, on a count kept with the root and shared by the threads that use the tree. The close marks the root closed
with one atomic operation; whichever of the close and the last call in progress then finds no call left closes the
descriptor, so that no call meets it closed, or reused by another open, under it. A close costs that operation and at
most one `close(2)`; a call made after it answers `EBADF` without a system call.

## Parameters

None.

## Return value

Nothing, or the error of a tree of the program's own close: an overlay gives the upper tree's error first, then the
lower's. The library's trees answer success.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What a file system of the program's throws; none of the library's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs docs = io::dir_fs("docs").value();
    io::fs_file page = docs.open_file("README.md").value();  // opened before the close
    io::fs copy = docs;
    println("{}", docs.close().has_value());
    println("{}", copy.stat("README.md").error().message());
    println("{}", page.stat().has_value());
    println("{}", page.close().has_value());
    println("{} {}", bool(docs), docs == copy);
    println("{}", docs.close().has_value());
}
```

Output:

```text
true
stat README.md: Bad file descriptor
true
true
true true
true
```

## See also

- [dir_fs](../dir_fs.md): the tree that holds a descriptor
- [fs_file::close](../fs_file/close.md): a file opened by handle closed
- [sgcl::io::fs](README.md)
