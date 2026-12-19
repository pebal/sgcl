[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::file_system

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct file_system;  // stat, read_dir and read_file of a valid name as a string_view, const
}
```

The family of the file systems: whatever has, on a `const` object and a name as a
[string_view](../../core/aliases.md), `stat(name)` giving `expected<file_info, error>`, `read_dir(name)` giving
`expected<vector<directory_entry>, error>` and `read_file(name)` giving `expected<vector<byte>, error>`, and
declares the family in one line. It is what [io::fs](../fs/README.md) holds: Go's `fs.FS` with `fs.ReadDirFS`,
`fs.ReadFileFS` and `fs.StatFS` together. Its members are the library's trees — a directory of the disk
([dir_fs](../dir_fs.md)), a tree in memory ([memory_fs](../memory_fs.md)), the files compiled into the program
([embedded_fs](../embedded_fs.md)), a part of another ([fs::sub](../fs/sub.md)), one over another
([overlay](../overlay.md)), one seen through a hook ([mapped_fs](../mapped_fs.md)), each given as an `io::fs`
already — `io::fs` itself, and every class of the program or of another module that declares it: a zip archive's
reader given the three methods and the line is a file system.

A name a member is given is always valid, Go's `fs.ValidPath` with `.` the root: the value checks it first, so a
member never sees `..`, an empty element or a leading `/`. The family is dynamic: every operation is called per
buffer, record or message, never per element, and a member may be the program's or kept past the call by code that
does not know its type.

## Contract

What a function over `const req::declares<io::family::file_system> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `stat(name)` | `expected<file_info, error> stat(string_view name) const` | what the tree says of the name: its size, type, mode, times | required | the tree's |
| `read_dir(name)` | `expected<vector<directory_entry>, error> read_dir(string_view name) const` | the entries of a directory, sorted by name; an entry's path is its name in the tree | required | the tree's |
| `read_file(name)` | `expected<vector<byte>, error> read_file(string_view name) const` | a whole file as bytes | required | the tree's |

The contract is `const` and asks for exactly these result types; it asks for no `noexcept`.

What a member may have besides, each used by the value where it is there and answered for where it is not
([io::fs](../fs/README.md)), a name read for the call a `string_view` as in the contract: `open(string_view)` giving
`expected<io::reader, error>` (without it a file is read whole by `read_file` behind a reader),
`write_file(string_view, const slice<const byte>&)`, `mkdir(string_view)`, `mkdir(string_view, permissions)`,
`mkdir_all(string_view)`, `remove(string_view)`, `rename(string_view, string_view)` and
`rename(string_view, string_view, bool)`, each giving `expected<void, error>` (without one, that write is `EROFS`),
and for a file server `lstat(string_view)`, `read_link(string_view)` (with both, the tree has links),
`resolve(string_view, bool)`, `symlink(const string& target, string_view name)`, `link(string_view, string_view)`,
`open_file(const string& name, const open_mode&)`, `set_info(string_view, const info_change&, bool)` and
`space(string_view)`, of the result types of `io::fs`'s methods of the same names; and `close()` giving
`expected<void, error>`, what the tree holds of the system let go of, which [fs::close](../fs/close.md) calls (without
it, the close does nothing and answers success). The two texts a tree may keep as
given, `symlink`'s target and `open_file`'s name (the file's, for its errors), are a `const string&`.

## Implications

`file_system` implies nothing and is implied by nothing.

## Provider

None. The shared code is the value's, compiled once in the library over the table.

## Value

[io::fs](../fs/README.md): made from a `tracked_ptr` or a `root_ptr` (held), a `unique_ptr` from `make_tracked`
given as a temporary (taken over), a temporary (copied into a managed object of its own); never from an lvalue of a
plain object: a file system of the program's is made with `make_tracked` and passed as a `tracked_ptr`. Its owner
holds the object, so the value may be a field, a capture or a task's parameter. A call checks the name and makes one
indirect call through the table of the object's type, about 2 ns, noise beside a stat or a read. No callable is a
member: a file system is a class with its methods.

## The form of a function

- A function over any file system takes the value, `const io::fs&`: a file server, the templates of a site, a
  test without a disk. The value checks every name once, before the member sees it.
- A function over a member by name takes the full class, `const req::declares<io::family::file_system> auto&`,
  and calls `stat`, `read_dir`, `read_file` with valid names of its own.
- A test checks membership with `static_assert(req::declares<T, io::family::file_system>)`, and its negation
  for a type outside the family: a class with the methods and no line, one with the line and a method of another
  result type.

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::file_system>;`, and the three methods of the
contract's exact shape, the optional ones beside them where it has them. It is given to the library as
`io::fs(make_tracked<T>(…))`, or as a temporary. Its methods read the name where it lies; where they keep it (a
`file_info`'s name, an error's path) they copy it into a string, `string(name)` or an assignment to a string. A type
the program cannot change, whose methods have the contract's shape, joins by one specialization of
`sgcl::family_traits<T>` holding the families line; the value calls the type's own methods by name.

A class whose three methods take the name as a `const string&` does not declare the family: the contract passes a
`string_view`, which a `const string&` does not take (a string is made of a view only where the call spells it). A
member that gives an optional method with its name as a `const string&` (`open`, `write_file`, `mkdir`, `mkdir_all`,
`remove`, `rename`, `resolve`, `lstat`, `read_link`, `symlink`'s name, `link`, `set_info`, `space`) does not bind to
`io::fs`, a compile error, never a silent fall-back to the operation the value answers for a member without the method
(a write refused with `EROFS`, a tree read as one without links). Nor does a member whose `close()` has another shape
than `expected<void, error> close() const`: one giving `void`, `bool` or another result, or one a `const` object
cannot call, which [fs::close](../fs/close.md) would never call, answering success with the tree left open.

## Satisfied by

the library's trees behind [dir_fs](../dir_fs.md), [memory_fs](../memory_fs.md), [embedded_fs](../embedded_fs.md),
[overlay](../overlay.md), [mapped_fs](../mapped_fs.md) and [fs::sub](../fs/sub.md); [io::fs](../fs/README.md)
itself; a class with the line and the three methods.

Not by a class with the three methods and no line, nor by one with the line and the three methods taking the name
as a `const string&`.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// One file, read-only: the line and the three methods of the contract
struct hello_fs {
    using families = sgcl::families<io::family::file_system>;

    expected<io::file_info, io::error> stat(string_view name) const {
        if (name != "." && name != "hello") {
            return unexpected(missing("stat", name));
        }
        auto type = name == "." ? io::file_type::directory : io::file_type::regular;
        return io::file_info{.name = string(name), .size = 5, .type = type};
    }
    expected<vector<io::directory_entry>, io::error> read_dir(string_view) const {
        io::directory_entry hello{.name = "hello", .path = "hello", .type = io::file_type::regular};
        return vector<io::directory_entry>{hello};
    }
    expected<vector<byte>, io::error> read_file(string_view name) const {
        if (name != "hello") {
            return unexpected(missing("read_file", name));
        }
        return vector<byte>(from_range, string("world").as_span());
    }
    static io::error missing(const char* op, string_view name) {
        auto code = std::make_error_code(std::errc::no_such_file_or_directory);
        return io::error(code, op, string(name));
    }
};

// The same methods, no line: not a member
struct look_alike {
    expected<io::file_info, io::error> stat(string_view n) const { return hello_fs{}.stat(n); }
    expected<vector<io::directory_entry>, io::error> read_dir(string_view n) const {
        return hello_fs{}.read_dir(n);
    }
    expected<vector<byte>, io::error> read_file(string_view n) const {
        return hello_fs{}.read_file(n);
    }
};

// Any file system, through the value
void show(const io::fs& tree, string_view name) {
    auto text = tree.read_text(name);
    println("{}: {}", name, text ? *text : text.error().message());
}

int main() {
    io::fs own = hello_fs{};  // a temporary, copied into a managed object of its own
    io::fs memory = io::memory_fs();
    memory.write_file("notes", "in memory").value();
    show(own, "hello");
    show(memory, "notes");
    show(io::overlay(own, memory), "notes");  // the lower one's: hello_fs has no notes
    show(own, "../hello");  // refused first
    println("{}", own.read_dir(".").value().size());
    println("{} {}", req::declares<hello_fs, io::family::file_system>,
            req::declares<look_alike, io::family::file_system>);
}
```

Output:

```text
hello: world
notes: in memory
notes: in memory
../hello: read_file ../hello: invalid path
1
true false
```

## See also

- [The families of io](README.md)
- [io::fs](../fs/README.md): the value, and what it answers for a member without a method
- [dir_fs](../dir_fs.md), [memory_fs](../memory_fs.md), [embedded_fs](../embedded_fs.md): the library's
- [reader](reader.md): what `open` gives
- [req::declares](../../core/req/declares.md)
