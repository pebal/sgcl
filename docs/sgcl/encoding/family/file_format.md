[sgcl](../../README.md) › [encoding](../README.md) › [family](README.md)

# sgcl::encoding::family::file_format

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct file_format;  // static load(path) -> expected<T, error>, static async_load(path),
                         // save(path) -> expected<void, error>, async_save(path)
}
```

The family of the values kept in a file of their format: a type whose static `load(path)` gives the value of a
file, whose `save(path)` writes a value into one, each with its form for a task, and that declares the family in
one line. Its members are [json](../json/README.md), [toml](../toml/README.md), [yaml](../yaml/README.md),
[xml](../xml/README.md), [ini](../ini/README.md), [dotenv](../dotenv/README.md),
[icalendar](../icalendar/README.md), [vcard](../vcard/README.md), [email](../email/README.md) and
[plist](../plist/README.md). An error of the file rather than of its text — it does not open, read or write — is
`errc::io` without a place, `io_error()` saying why. What only some have — the typed forms of json and xml, an
email's limits and write options, a property list's form — is the class's. The family is static: a format is a type
the function names, and the values it loads are the program's to keep.

## Contract

What a function over `req::declares<T, encoding::family::file_format>` may call: `load` on the type, `save` on a
`const` object.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `T::load(path)` | `static load(const string&)` or a form a `const string&` reaches (the provider's take a `string_view`), exactly `expected<T, encoding::error>` | the value of the file, or the [error](../error/README.md): the text's with its place, the file's as `errc::io` | required | the format's parse of the file, and an open, the reads and a close |
| `T::async_load(path)` | `static async_load(string)`, exactly `async::task<expected<T, encoding::error>>` | the same, as a task that gives its worker back while the file is read | required | the same, on the blocking pool |
| `save(path)` | `save(const string&) const` or a form a `const string&` reaches (the provider's take a `string_view`), exactly `expected<void, encoding::error>` | the file made or written over with the value's text | required | the value's text made once and written |
| `async_save(path)` | `async_save(string) const`, exactly `async::task<expected<void, encoding::error>>` | the same, as a task | required | the same, on the blocking pool |

The contract asks for no `noexcept`.

## Implications

`file_format` implies nothing and is implied by nothing.

## Provider

[mixin::file_format\<D\>](../mixin/file_format/README.md) gives the four over the class's own
`parse(const io::reader&)` and `to_string()`: [load](../mixin/file_format/load.md) parses the file as it is read,
[save](../mixin/file_format/save.md) writes the text whole, and their tasks run the class's `load` and `save` on the
blocking pool. Every member derives it. A member whose file is read or written otherwise declares its own `load` or
`save`, which hides the provider's, and the forms for a task run that one: json's and xml's save end the text with a
new line, an email is read whole under its limits, a property list is read in either of its forms.

## Value

None. A format is a type, and its values are the program's to keep.

## The form of a function

- A function over any format takes it as a template parameter,
  `template<class F> requires req::declares<F, encoding::family::file_format>`, and calls `F::load(path)` and
  `value.save(path)`: the type's own statics and methods run, a static call, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, encoding::family::file_format>)`, and its negation
  for a type outside the family: [csv](../csv/README.md), [cbor](../cbor/README.md), a class of the program with the
  four members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<encoding::family::file_format>;`, and the four members
of the contract's shape; or it derives [mixin::file_format](../mixin/file_format/README.md), gives
`static parse(const io::reader&)` and `to_string()`, and has the four from the provider.

## Satisfied by

- the ten formats above;
- a class with the line and the four members, its own or the provider's.

Not by [csv](../csv/README.md), which has no value of its format, only the records of a program's type
(`load<T>`, `save(path, records)`), nor by [cbor](../cbor/README.md), whose bytes are written by `to_bytes`, nor by
[net::http::cookie_jar](../../net/http/cookie_jar/README.md), whose `load` fills a live jar, nor by a class with the
same members and no line.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any format: a file read back, or why it was not; a type, so a template parameter
template<class F>
requires req::declares<F, encoding::family::file_format>
void check(const string& path) {
    auto value = F::load(path);
    println("{}: {}", path, value ? "read" : value.error().message());
}

int main() {
    io::write_file("app.toml", "name = 'app'\n");
    io::write_file("app.ini", "[server]\nport = 8080\n");
    check<encoding::toml>("app.toml");
    check<encoding::ini>("app.ini");
    check<encoding::yaml>("missing.yaml");
    println("{} {}", req::declares<encoding::plist, encoding::family::file_format>,
            req::declares<encoding::csv, encoding::family::file_format>);
}
```

Output:

```text
app.toml: read
app.ini: read
missing.yaml: input/output error: open missing.yaml: No such file or directory
true false
```

## See also

- [The families of encoding](README.md)
- [mixin::file_format](../mixin/file_format/README.md): the provider, `load` and `save` over `parse` and
  `to_string`
- [req::declares](../../core/req/declares.md)
