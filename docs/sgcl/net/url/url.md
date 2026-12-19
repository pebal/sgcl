[sgcl](../../README.md) › [net](../README.md) › [url](README.md)

# sgcl::net::url::url

```cpp
explicit url(string_view text);                          // (1)
template<size_t N>
explicit url(const char (&text)[N]);                     // (2)
url(std::nullptr_t) = delete;                            // (3)
explicit url(string_view text, const url& base);         // (4)
template<size_t N>
explicit url(const char (&text)[N], const url& base);    // (5)
url(std::nullptr_t, const url&) = delete;                // (6)
```

Constructs the URL a literal in the program spells.

1. An absolute URL: what [parse](parse.md) reads, or `bad_expected_access<io::error>` with `parse`'s error. The text
   is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a `char*` or a `const char*` up to its NUL.
2. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (1), so an
   array never decays to a pointer read to its NUL.
3. Deleted: `net::url(nullptr)` does not compile, nor does `net::url(0)`, which would otherwise reach the text's view.
4. A URL or a reference relative to `base` (`"../c"`, `"?q=2"`, `"//host/x"`): what `parse(text, base)` reads, or the
   same exception, the text given as in (1).
5. The same of a literal or an array of `char`, read as (2) reads one.
6. Deleted: `net::url(nullptr, base)` does not compile, nor does `net::url(0, base)`.

A text from outside the program (a request, a setting, a page) may not be a URL: it is parsed, and its error is a
value. There is no default constructor: every `url` is a URL.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the URL, or the reference to resolve against `base` |
| `base` | the URL a relative reference is resolved against |

## Complexity

Linear in the length of `text` and of `base`.

## Exceptions

`bad_expected_access<io::error>` when `text` is not a URL (1–2), or not a reference that resolves against `base`
(4–5), or is past [the limit](README.md#rules) of 512 MiB; its `error()` is `parse`'s, of the code
`net::errc::invalid_url`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::url home("https://example.com/docs/");
    net::url page("guide/intro.html", home);
    println("{} {}", home, page);

    try {
        net::url relative("/docs");
    } catch (const bad_expected_access<io::error>& e) {
        println(e.error().message());
    }
}
```

Output:

```text
https://example.com/docs/ https://example.com/docs/guide/intro.html
parse URL /docs: invalid URL
```

## See also

- [parse](parse.md): reads a text from outside the program
- [resolve](resolve.md): a reference against this URL
- [sgcl::net::url](README.md)
