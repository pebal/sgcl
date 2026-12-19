[sgcl](../README.md) › [io](README.md)

# sgcl::io::launch

```cpp
#include <sgcl/io/desktop.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<void, error> launch(string_view path_or_url) noexcept;
}
```

Opens a file, a directory or a URL with the application the user's desktop has for it, as a double click opens it:
`open` on macOS, `xdg-open` on Linux, Python's `webbrowser.open`, Qt's `QDesktopServices::openUrl`. A path that exists
is a file or a directory; any other text with a scheme of RFC 3986 (`https:`, `mailto:`, `file:`, a scheme of an
application of its own) is a URL; anything else is `ENOENT`, and no command runs. It returns once the desktop has taken
it, not when the application ends: the browser of an OAuth device flow is opened and the program goes on waiting for its
code.

A relative path that starts with `-` is given to the command as `./-...`, never as an option of `open` or `xdg-open`
(`-a` names an application, `-R` reveals). A URL of any scheme is opened, and a `file:` URL of an application, a
`.command` or a `.terminal` file runs a program on macOS: a URL that comes from outside (a link in a document, a
message, a request) is checked against the schemes the program means, `https` and `mailto` say, before it is given
here.

The name is not `open`: [open](open.md) opens a file of the program's own, Go's `os.Open`, and an overload of one text
would be the same call.

## Parameters

| Parameter | Description |
|---|---|
| `path_or_url` | a file or a directory, or a URL |

## Return value

Nothing, or the [error](error/README.md), its operation `launch` and its path the text given: `ENOENT` for a text that
is neither a path that exists nor a URL, [errc::exit_status](errc.md) when the desktop's command refuses it (no
application for it), the error of starting the command otherwise (no `xdg-open` on a system without a desktop).

## Complexity

One child process, the desktop's command, waited for.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("report.html", "<h1>Done</h1>");
    if (auto r = io::launch("report.html"); !r) {
        println("{}", r.error().message());
    }
    io::launch("https://example.com/login?device=ABCD-1234");
    println("{}", io::launch("no-such-report.html").error().message());
}
```

## See also

- [reveal](reveal.md): a file shown in the file manager
- [move_to_trash](move_to_trash.md): a file to the trash
- [command](command/README.md): a program of the program's choosing
