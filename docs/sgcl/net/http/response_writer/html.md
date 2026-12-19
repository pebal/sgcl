[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response_writer](README.md)

# sgcl::net::http::response_writer::html

```cpp
expected<void, io::error> html(const txt::html_stencil& t, const txt::value& data, int code = 200);    // (1)
expected<void, io::error> html(const txt::html_stencil_set& s, string_view name,                       // (2)
                               const txt::value& data, int code = 200);
template<class T>
expected<void, io::error> html(const txt::html_stencil_set& s, string_view name,                       // (3)
                               const T& data, const mapper_view<T>& view = mapper_view<T>(),
                               int code = 200);
```

Answers with an HTML page rendered from a template of [txt](../../../txt/README.md), escaped by its context: the
status `code`, `Content-Type: text/html; charset=utf-8` and the page, in place of what was buffered. The page is
rendered within the limits of [html_render_options](../../../txt/html_render_options.md), and with the request's CSP
nonce, which the [csp](../csp/README.md) middleware made, on every `<script>` and `<style>` tag of the template's own
text: a strict Content Security Policy that the handler has nothing to do for. A tag that the data writes never gets
it.

1. An [html_stencil](../../../txt/html_stencil/README.md) rendered with `data`.
2. The template `name` of an [html_stencil_set](../../../txt/html_stencil_set/README.md) (a layout and its parts);
   the name is only read, a [string_view](../../../core/aliases.md), which every text converts to.
3. The same with a value of the program's, read through a view of `T` ([mapper_view](../../../core/mapper_view/README.md));
   takes part only when `T` is not a `txt::value`. Its definition is in `sgcl/net/http/html.h`, which a program that
   uses it includes (the umbrella header leaves it out, as it leaves out txt).

- (1–3) A writer that takes no more writes (one kept past its response, or one that holds an error) is told first:
  html returns what [write](write.md) would refuse with, renders nothing and leaves the response as it is. On a
  writer that takes writes, a render that fails (a limit reached, a name the set has not, an error of the template's
  own) answers 500 and returns `net::errc::render_failed`, and the page goes through write, whose result html
  returns.

## Parameters

| Parameter | Description |
|---|---|
| `t` | the template |
| `s` | the set of templates |
| `name` | the template of the set to render |
| `data` | the values the template reads |
| `view` | how the template reads a value of `T`: its fields' names; the type's own description by default |
| `code` | the status, 200 to 999; 200 by default |

## Return value

Nothing; or, first, what [write](write.md) would refuse with: `io::errc::closed` after the response has ended, the
writer's first error once it holds one (a [flush](flush.md) that failed, a file that could not be read, a field that
cannot be sent), with nothing rendered and nothing of the response changed; else, for a render that fails, an
[io::error](../../../io/error/README.md) with the code [net::errc::render_failed](../../errc.md) ("template render
failed"), the operation `render html` and in its path the template's reason, with its place in parentheses when it
has one (`<reason> (page.html:<line>:<column>)`; a limit of the render or a name the set has not: the reason alone),
the response then a 500; else the error of the write of the page.

## Complexity

Linear in the page.

## Exceptions

- `invalid_argument` when `code` is not 200 to 999, whatever the writer's state, the response left as it was.
- (3) `logic_error` when the program's code the view's walk runs (a getter, a value form, a text form, a `describe`, the
  text of a map's key) changed what holds the element being read, or a holder above it, as
  [stencil::render](../../../txt/stencil/render.md) (3) says. It is thrown while the argument is made, before the code
  check and before anything is written: the response is left as it was.
- What a function of the template throws; (3) what the program's code the walk runs throws.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::html_stencil page("<h1>{{ title }}</h1><script>const user = {{ user }};</script>");
    net::http::server srv;
    srv.use(net::http::csp());
    srv.route("GET /", [page](net::http::request, net::http::response_writer w) {
        w.html(page, txt::object{{"title", "Tom & Jerry"}, {"user", "</script>"}});
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    string body = rec.body();
    string policy = rec.header("Content-Security-Policy");
    string nonce = policy.substr(policy.find("'nonce-") + 7, 24);
    println("{} {}", rec.status(), rec.header("Content-Type"));
    println("{}", body.replace(nonce.as_string_view(), "N"));
}
```

Output:

```text
200 text/html; charset=utf-8
<h1>Tom &amp; Jerry</h1><script nonce="N">const user = "\u003c/script\u003e";</script>
```

A render that fails, its reason and its place in the error's path:

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("page.html", "<p>{{ template \"part\" }}</p>");
    files.insert_or_assign("other.html", "{{ define \"part\" }}x{{ end }}");
    auto set = txt::html_stencil_set::parse(files).value();
    net::http::response_recorder rec;
    auto missing = rec.writer().html(set, "nope.html", txt::object{});
    println("{} {}", missing.error().code() == net::errc::render_failed, missing.error().op());
    println("{}", missing.error().path());
    println("{}", rec.status());
    auto broken = rec.writer().html(set, "page.html", txt::object{});
    println("{}", broken.error().path());
}
```

Output:

```text
true render html
no template of that name in the set
500
no template of that name for the file rendered (page.html:1:7)
```

## See also

- [csp](../csp/README.md): the policy and its nonce
- [txt::html_stencil](../../../txt/html_stencil/README.md): the templates
- [sgcl::net::http::response_writer](README.md)
