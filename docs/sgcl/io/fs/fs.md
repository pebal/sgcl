[sgcl](../../README.md) › [io](../README.md) › [fs](README.md)

# sgcl::io::fs::fs

```cpp
fs() noexcept = default;                   // (1)
template<class T>
fs(const tracked_ptr<T>& p) noexcept;      // (2)
template<class T>
fs(const root_ptr<T>& p) noexcept;         // (3)
template<class T>
fs(unique_ptr<T>&& u) noexcept;            // (4)
template<class T>
fs(T&& impl) noexcept(/* see below */);    // (5)
template<class T>
fs(T&) = delete;                           // (6)
fs(const fs& other) noexcept = default;    // (7)
fs(fs&& other) noexcept = default;         // (8)
```

Constructs a value. The forms (2–6) take part only for a type that declares
[family::file_system](../family/file_system.md) and meets its contract; not explicit, so such a file system
converts wherever an `io::fs` is taken. (2–5) take part only for one whose optional methods (the family's page lists
them) take a name read for the call as a `string_view`, as the value calls them: one giving such a method with the
name as a `const string&` does not bind, a compile error rather than a method the value would never call; so does one
whose `close()` gives anything but `expected<void, error>` (`void`, `bool`) or cannot be called on a `const` object,
which [close](close.md) would never call. (2–4) take a
pointer to a `const` object too: the value calls the file system's methods on a const object alone, as the contract's
are.

1. No file system: `bool(f)` is `false`, and only [operator bool](operator_bool.md) and [==](operator_cmp.md) may
   be called on it: every other call throws `std::logic_error`.
2. A `tracked_ptr` to a file system of the program's: held by it; a null pointer makes an empty value.
3. A `root_ptr` to one: held, by a `tracked_ptr` of its object.
4. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
5. A temporary: moved or copied into a managed object of its own, which the value owns.
6. An lvalue of a plain object, a `const` one, a `unique_ptr` not given as a temporary: does not bind. A file system
   of the program's is made with `make_tracked` and passed as a `tracked_ptr`, or given as a temporary. A type with
   the methods and no `families` line has no constructor at all.
7. A copy: the same file system.
8. The same, taken from `other`.

## Parameters

| Parameter | Description |
|---|---|
| `p` | a pointer to a file system of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `impl` | the file system, as a temporary |
| `other` | another value |

## Complexity

Constant: one barrier store for (2–4), one allocation and the copy or move of `impl` for (5), none for the rest.

## Exceptions

- (5) What the copy or the move of `impl` throws; none when it cannot, and so the constructor is.
- (1–4, 6–8) None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// One file, read-only: the line and the three methods of family::file_system
struct hello_fs {
    using families = sgcl::families<io::family::file_system>;

    expected<io::file_info, io::error> stat(string_view name) const {
        io::file_info i;
        i.name = name;
        i.type = name == "." ? io::file_type::directory : io::file_type::regular;
        return i;
    }
    expected<vector<io::directory_entry>, io::error> read_dir(string_view) const {
        return vector<io::directory_entry>{{.name = "hello", .path = "hello", .type = io::file_type::regular}};
    }
    expected<vector<byte>, io::error> read_file(string_view) const {
        string t = "world";
        return vector<byte>(t.as_span().begin(), t.as_span().end());
    }
};

int main() {
    io::fs own = hello_fs{};                       // a temporary, copied into a managed object
    tracked_ptr held = make_tracked<hello_fs>();
    io::fs pointer = held;                         // held by the tracked_ptr
    println("{} {}", own.read_text("hello").value(), pointer.read_text("hello").value());
    println("{}", own.write_file("x", "y").error().message());
    io::fs none;
    println("{} {}", bool(none), std::is_constructible_v<io::fs, hello_fs&>);
}
```

Output:

```text
world world
write_file x: Read-only file system
false false
```

## See also

- [family::file_system](../family/file_system.md)
- [operator==](operator_cmp.md): the same file system
- [sgcl::io::fs](README.md)
