[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::stencil_options

```cpp
#include <sgcl/txt/stencil.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct stencil_options {
        size_t max_output = size_t(16) << 20;
        uint64_t max_steps = uint64_t(1) << 24;
        size_t max_depth = 256;
    };
}
```

`sgcl::txt::stencil_options` is how much one render of a [stencil](stencil/README.md) or an
[html_stencil](html_stencil/README.md) may make and do. A template the program wrote is code, and
[render](stencil/render.md) writes its page unbounded; a template read from outside the program can ask for far more
than its size — a `range` inside a `range` over the same list writes the list's size to the power of the nesting,
and a field of the widest width in a loop writes 65535 bytes at every turn — so it is rendered within these. A render
that reaches either limit stops there and answers a [stencil_error](stencil_error/README.md) saying which, without
making the rest of the page. A field longer than what is left is only counted, never made: a stencil counts its
text past the room, and an html_stencil stops making a value's text (and its JSON in a script) once it passes
what is left of `max_output` (16 MiB at least where the escaping could drop the text, as a name or a URL from data
it refuses), so a nested width over a long list costs no memory. Go's `text/template` has no
such limits.

## How it works

A call of a template (`{{ template }}`, `{{ block }}`) opens a frame of the render's own memory, never of the C++
stack, and the blocks the called template nests (its `range`s and `with`s) are held open on top of its caller's: a
template that calls itself costs a small record a level and no stack at all. What the calls hold open is bounded by
one mechanism, two ways: at most `max_depth` templates inside one another, and at most 4 open blocks a step of the
template's program and 8192 (the program of a [stencil_set](stencil_set/README.md) being the steps of all its files).
At the floor of 8192 a render may so hold, beside its page, up to about 1.3 MB for open `with`s, 2.3 MB for open
`range`s over a list and 6.2 MB for open `range`s over a mapping, each block with the row it keeps (at most 157, 282
and 754 bytes a block, measured in two builds with assertions); a `with` holding a value its pipeline builds holds
that value as well.
The depth alone bounds neither the blocks nor the walk: a template that calls itself inside nested blocks holds them
open at every level, the depth times the blocks of a level, and one that calls itself twice is 2^256 calls within
the depth. A call past either bound is not made. A render within these options stops there and answers a
[stencil_error](stencil_error/README.md) naming the bound, `templates called inside one another deeper than
max_depth` or `templates called inside one another holding more open blocks than 4 a step of the program and 8192`,
and each call is a step of `max_steps`. The plain [render](stencil/render.md) keeps the default `max_depth` and the
same bound of open blocks, a call past either writing nothing and the page going on after it, and enters at most the
default `max_steps` (2^24) calls, after which the page ends. A template that calls itself 256 deep stays within the
blocks while it nests at most 32 a level, however short its program.

## Member objects

| Field | Description |
|---|---|
| `max_output` | the most bytes of the page; 16 MiB by default. The page is measured after each step that writes: the step that passes the limit is the last one made, and no room is grown for it |
| `max_steps` | the most steps of the template's program walked, each time it is walked: a run of text, a field, the test of an `if` and its jump over the `else`, a `with` and its end, a `range` and each turn of it, a `template` call and its return; a step written again after the room grew counts once; 2^24 by default |
| `max_depth` | the most templates called inside one another (`{{ template }}`, `{{ block }}`); 256 by default, which the plain render keeps too ([How it works](#how-it-works)) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    // three ranges over one list: its size cubed
    txt::stencil t("{{ range xs }}{{ range $.xs }}{{ range $.xs }}x{{ end }}{{ end }}{{ end }}");
    txt::value data = txt::object{{"xs", txt::list{1, 2, 3}}};
    for (size_t most : {100, 20}) {
        auto page = t.render(data, txt::stencil_options{.max_output = most});
        if (page) {
            println("{}", *page);
        } else {
            println("{}", page.error().message());
        }
    }
    auto steps = t.render(data, txt::stencil_options{.max_steps = 10});
    if (!steps) {
        println("{}", steps.error().message());
    }
    return 0;
}
```

Output:

```text
xxxxxxxxxxxxxxxxxxxxxxxxxxx
the page is longer than max_output
the render took more steps than max_steps
```

A template that calls itself with no end, stopped at the depth:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil t("{{ define \"r\" }}.{{ template \"r\" }}{{ end }}{{ template \"r\" }}");
    auto page = t.render(txt::value(), txt::stencil_options{.max_depth = 8});
    println("{}", page ? *page : page.error().message());
    println("{}", t.render(txt::value()).size());
    return 0;
}
```

Output:

```text
templates called inside one another deeper than max_depth
256
```

A template that calls itself inside 40 blocks, stopped by the blocks it holds open before the depth:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    string loop("{{ range $.xs }}"), end("{{ end }}");
    auto t = txt::stencil::parse(string::concat("{{ define \"r\" }}", loop.repeat(40),
                                                "x{{ template \"r\" $ }}", end.repeat(40),
                                                "{{ end }}{{ template \"r\" . }}")).value();
    txt::value data = txt::object{{"xs", txt::list{1}}};
    auto page = t.render(data, txt::stencil_options{});
    println("{}", page ? *page : page.error().message());
    println("{}", t.render(data).size());
    return 0;
}
```

Output:

```text
templates called inside one another holding more open blocks than 4 a step of the program and 8192
208
```

## See also

- [stencil::render](stencil/render.md), [stencil::render_to](stencil/render_to.md)
- [html_stencil::render](html_stencil/render.md), [html_stencil::render_to](html_stencil/render_to.md)
- [stencil_error](stencil_error/README.md)
- [sgcl::txt](README.md)
