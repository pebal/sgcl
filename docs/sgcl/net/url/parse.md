[sgcl](../../README.md) › [net](../README.md) › [url](README.md)

# sgcl::net::url::parse

```cpp
static expected<url, io::error> parse(string_view text) noexcept;                     // (1)
static expected<url, io::error> parse(string_view text, const url& base) noexcept;    // (2)
```

Reads a URL by the WHATWG URL Standard, as a browser reads one; Go's `url.Parse`.

1. An absolute URL: `"https://user@example.com:8443/a/b?q=1#top"`. Anything else, a relative reference among it, is an
   error.
2. A URL, or a reference relative to `base`: `"../c"`, `"?q=2"`, `"//host/x"`, resolved by the same parser; Go's
   `URL.Parse` of a reference, or `ResolveReference`.

Before parsing, tabs and newlines anywhere, and C0 controls and spaces at the ends, are removed. The standard's input
is code points: a byte that does not begin a valid UTF-8 sequence is taken as U+FFFD, which a path escapes and a host
refuses. The scheme is lowercased and a hierarchical path resolved (`/a/../b` is `/b`); in a special scheme (`http`,
`https`, `ws`, `wss`, `ftp`, `file`) a `\` is a `/`, the host goes through IDNA and is lowercased, an IPv4 host may be
written in the browsers' forms (`0x7f.1`, `2130706433`), an empty path is `/`, and the scheme's default port is
dropped. Go's `net/url` reads RFC 3986, loosely, and of all this only lowercases the scheme.

The text as the parser reads it (its ends trimmed, its tabs and newlines gone, a byte that is not UTF-8 counted as the
three of U+FFFD) is at most 512 MiB, and so is the URL made of it, an escaped byte counted as three; a host that goes
through IDNA is at most 1 MiB once decoded ([the limit](README.md#rules)). A real URL is far shorter: browsers stop
near 2 MB.

## How it works

The parser's working copies of a text that holds a userinfo are zeroed before they go: the buffer the parts are
written into, grown by doubling with its old block zeroed; the user name and the password, given their exact escaped
size at the `@` (short ones in the string's own bytes); the record of the parts and the room of the serialization; the
copy of a text with a tab, a newline or a byte past ASCII; a base's parts in (2). [with_username](with_username.md)
and [with_password](with_password.md) do the same with theirs and with the part they replace. A text without a
userinfo pays one test per run of its authority (one in all on the quick path that reads most `http`, `https`, `ws`,
`wss` and `ftp` URLs); one with a userinfo pays the zeroing of those copies and, off that quick path, one more pass
over the userinfo to size its parts.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to read |
| `base` | the URL a relative reference is resolved against |

## Return value

The URL, or an [io::error](../../io/error/README.md) of the code `net::errc::invalid_url` ([errc](../errc.md)), the operation
`parse URL` and the text: its message reads `parse URL /relative: invalid URL`. A text past the limit is the same
error. The text in the message has its userinfo left out: everything from after the scheme's `://` (from the start of
a text without a scheme) through the text's last `@` is cut, so `http://joe:s3cret@[::1/` reads `http://[::1/`. A text
that does not parse may lose an `@` of its path with the userinfo; a password is never shown, and the message is made
of the text's pieces around it, never of a copy of the whole text.

## Complexity

Linear in the length of `text` and of `base`.

## Exceptions

None.

## Notes

A text from outside the program is parsed; a URL the program itself writes is constructed,
`net::url("https://example.com/")` ([constructor](url.md)), and a wrong one throws.

Not caught: a password in the text stays in the URL, as it stays in the program's own text, a managed text zeroed by
nobody, whose bytes stay in the freed memory after it is collected until that memory is used again, and every call of
[password](password.md) or [username](username.md) makes another such copy, as a client reading the URL does; the
parser's own copies are zeroed ([how](#how-it-works)). That is acceptable while a URL carries no password, or the
process's memory is read by nobody else; it stops holding for a program that must take a connection string with a
password and whose memory may be read (a core dump, a swap file). Lifting it would take a URL keeping its userinfo
apart from its text, in storage that zeroes itself. A password to keep out of reach goes into a client's options as a
[crypto::secret_text](../../crypto/secret_text/README.md), not into its URL.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    for (const char* text : {"HTTP://Example.COM:80/a/./b/../c", "http:\\\\example.com\\a b",
                             "https://b\xC3\xBC" "cher.de/", "http://0x7f.1/", "mailto:x@example.com",
                             "/relative", "http://exa mple.com/", "http://joe:s3cret@[::1/"}) {
        auto u = net::url::parse(text);
        println(u ? u->to_string() : u.error().message());
    }
    net::url base("https://example.com/a/b");
    println(net::url::parse("../c?x=1", base)->to_string());
}
```

Output:

```text
http://example.com/a/c
http://example.com/a%20b
https://xn--bcher-kva.de/
http://127.0.0.1/
mailto:x@example.com
parse URL /relative: invalid URL
parse URL http://exa mple.com/: invalid URL
parse URL http://[::1/: invalid URL
https://example.com/c?x=1
```

## See also

- [(constructor)](url.md): the URL a literal spells
- [resolve](resolve.md): a reference against this URL
- [to_string](to_string.md): the serialization
- [sgcl::net::url](README.md)
