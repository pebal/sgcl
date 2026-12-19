[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::file_status

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct file_status;  // the field type, of an enumeration with regular, directory and symlink
}
```

The family of what a stat says about a file, as the fields of a struct — the name, the size, the type, the mode,
the owner and the times — and the questions of its type: whatever has the field `type`, of an enumeration with
the enumerators `regular`, `directory` and `symlink`, and declares the family in one line. Its members are the
library's two structs, [io::file_info](../file_info/README.md), of the disk and of a file system, and
[net::sftp::file_info](../../net/sftp/file_info/README.md), of an SFTP server, and every struct of the program
that declares it. It is a static family: its members are aggregates read per record, on a stack or in a vector,
and a function takes them as the full class; it has no value.

## Contract

What a function over `const req::declares<io::family::file_status> auto&` may call, beside the fields of the member
it was given.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `type` | a public field, of an enumeration `E` with `E::regular`, `E::directory` and `E::symlink` ([io::file_type](../file_type.md)) | what the file is | required | constant |

The contract is `const`, and asks for no `noexcept`.

## Implications

`file_status` implies nothing and is implied by nothing.

## Provider

[mixin::file_status\<D\>](../mixin/file_status/README.md) gives a member the questions of its type over the field:
[is_regular](../mixin/file_status/is_regular.md), [is_directory](../mixin/file_status/is_directory.md),
[is_symlink](../mixin/file_status/is_symlink.md). Its members are aggregates built with braces, so the provider has
nothing protected.

## Value

None. A value would be refused an lvalue, and a status lies in a listing's vector or on a stack.

## The form of a function

- A function over any status takes the full class, `const req::declares<io::family::file_status> auto& f`, and
  reads `f.type`, `f.is_directory()`, and the fields the member has.
- A test checks membership with `static_assert(req::declares<T, io::family::file_status>)`, and its negation for
  a type outside the family: [directory_entry](../directory_entry/README.md), which has a `type` and declares
  nothing, [net::sftp::attributes](../../net/sftp/attributes.md), a struct of the program's with the same fields
  and no line.

## A class of the program

A struct joins by the line, `using families = sgcl::families<io::family::file_status>;`, and the field `type` of
such an enumeration; it derives [mixin::file_status](../mixin/file_status/README.md) for the questions.

## Satisfied by

[io::file_info](../file_info/README.md), of [stat](../stat.md), [lstat](../lstat.md), a file and a file system;
[net::sftp::file_info](../../net/sftp/file_info/README.md), of an SFTP server; a struct with the line and the field.

Not by [directory_entry](../directory_entry/README.md), whose type comes from the listing without a stat and
which declares nothing, nor by a struct of the program's with the same fields and no line.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>

using namespace sgcl;

// Whether a listing shows the entry: a directory, or a regular file that is not hidden
bool listed(const req::declares<io::family::file_status> auto& f) {
    return f.is_directory() || (f.is_regular() && !f.name.starts_with("."));
}

int main() {
    io::write_file("notes.txt", "x");
    io::write_file(".hidden", "x");
    println("{} {}", listed(io::stat("notes.txt").value()), listed(io::stat(".hidden").value()));

    net::sftp::file_info remote{.name = "photos", .type = io::file_type::directory};
    println("{}", listed(remote));
    println("{} {}", req::declares<net::sftp::file_info, io::family::file_status>,
            req::declares<io::directory_entry, io::family::file_status>);
}
```

Output:

```text
true false
true
true false
```

## See also

- [The families of io](README.md)
- [mixin::file_status](../mixin/file_status/README.md): the provider
- [io::file_info](../file_info/README.md), [net::sftp::file_info](../../net/sftp/file_info/README.md): the members
- [stat](../stat.md), [lstat](../lstat.md), [net::sftp::client::stat](../../net/sftp/client/stat.md): what makes one
- [req::declares](../../core/req/declares.md)
