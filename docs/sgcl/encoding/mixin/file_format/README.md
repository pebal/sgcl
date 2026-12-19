[sgcl](../../../README.md) › [encoding](../../README.md) › [mixin](../README.md)

# sgcl::encoding::mixin::file_format\<D\>

```cpp
#include <sgcl/encoding/mixin/file_format.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::mixin {
    template<class D>
    class file_format;
}
```

`sgcl::encoding::mixin::file_format<D>` is the provider of [family::file_format](../../family/file_format.md), the
values kept in a file of their format: [json](../../json/README.md), [toml](../../toml/README.md),
[yaml](../../yaml/README.md), [xml](../../xml/README.md), [ini](../../ini/README.md),
[dotenv](../../dotenv/README.md), [icalendar](../../icalendar/README.md), [vcard](../../vcard/README.md),
[email](../../email/README.md) and [plist](../../plist/README.md) derive it. The class declares the family in its
own `families` line; the provider declares nothing.

The provider carries the file's forms, once for all of them, over the class's own `parse` of a stream and
`to_string()`: the static [load](load.md)`(path)`, the value of the file, and [save](save.md)`(path)` of the value,
the file made or written over, and their forms for a task, `async_load(path)` and `async_save(path)`, which do the
same on the blocking pool. `load` and `save` take the path as a [string_view](../../../core/aliases.md), which every
text converts to: a string or a piece of one, a `std::string`, a literal, a `char*` or a `const char*` up to its NUL;
the forms for a task take it as a `string` by value, which the task keeps. An error of the file rather than of its
text — it does not open, read or write — is `errc::io` without a place, `io_error()` saying why.

## Rules

- **What the class gives.** `D` names itself as the argument (`class toml : public mixin::file_format<toml>`),
  declares [family::file_format](../../family/file_format.md) in its own line, and has
  `static parse(const io::reader&)`, giving `expected<D, error>`, and `to_string()`, giving a `string`: `load`
  exists where `D` has that `parse`, `save` where it has `to_string()`. The provider reaches the class through
  `self()`, a cast of itself to `D`.
- **A member that reads or writes its file otherwise keeps its own.** Its `load` or `save` hides the provider's by
  ordinary lookup, and the forms for a task are still the provider's, over the class's own: json's and xml's
  [save](../../json/save.md) end the text with a new line; an email is [loaded](../../email/load.md) whole under its
  limits and [saved](../../email/save.md) with its write options; a property list is [loaded](../../plist/load.md)
  in either of its forms and saved in the one asked, its `async_save(path)` in the XML form.
- **The typed forms are the class's.** json's and xml's `load<T>`, `async_load<T>`, `save(path, value)` and
  `async_save(path, value)` read and write a program's type, and an email's `async_load(path, limits)` and
  `async_save(path, options)` take its own arguments: the class names the provider's forms beside them with
  `using file_format::load;` and so for each.
- **A task holds what it needs.** `async_load` takes the path by value, `async_save` copies the value into the
  task: a task runs after the call that made it, and the object it was made from may be gone by then.
- **An empty base.** The value keeps its size, its layout and its manners. The provider's default constructor is
  public, its copy constructor and assignment protected: it is copied only with its class.
- **A class of the program** derives it as the library's formats do, with its line, `parse` and `to_string`, and
  has the four forms; every function over [family::file_format](../../family/file_format.md) takes it then.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

The forms are inline templates in the provider's header over the class's own `parse` and `to_string`, each a static
call: a load makes a string of the path for the file's handle, opens the file, parses its text as the blocks of a
stream come and closes the file; a save makes the text once and writes it whole. The forms for a task copy what they
need into the frame of the task — the path, and for a save the value, one handle, its contents shared — and run the
class's load or save on the [blocking pool](../../../async/spawn_blocking.md), one switch of thread there and back. A
task never awaited does nothing.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The format that derives the provider and names itself as the argument (`class toml : public mixin::file_format<toml>`). It declares [family::file_format](../../family/file_format.md) in its own line; its `load` asks for `D::parse(const io::reader&)`, its `save` for `to_string()`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [load, async_load](load.md) | the value of a file (static) |
| [save, async_save](save.md) | the value into a file |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// A format of the program: one line, port=<value>; load and save, and their
// forms for a task, come from the provider over parse and to_string
class settings
: public encoding::mixin::file_format<settings> {
public:
    using families = sgcl::families<encoding::family::file_format>;

    string port;

    static expected<settings, encoding::error> parse(const io::reader& in) {
        auto text = in.read_all_text();
        if (!text) {
            return unexpected(encoding::error(text.error(), 0));
        }
        settings s;
        s.port = string(text->trim_suffix("\n").trim_prefix("port="));
        return s;
    }

    string to_string() const {
        return "port=" + port + "\n";
    }
};

int main() {
    settings s;
    s.port = "8080";
    auto saved = s.save("app.conf");
    auto back = settings::load("app.conf");
    println("{} {}", saved.has_value(), back && back->port == "8080");
}
```

Output:

```text
true true
```

## See also

- [family::file_format](../../family/file_format.md): what `D` declares and has, and what a function over any member
  takes
- [mixin::document_ops](../document_ops/README.md): the conversions of a value of a tree format
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of encoding](../README.md)
