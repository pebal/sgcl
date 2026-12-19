[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::query

```cpp
string query(string_view name) const noexcept;             // (1)
template<class T>
expected<T, io::error> query() const;                      // (2)
template<class T>
expected<T, io::error> query(const mapper<T>& m) const;    // (3)
```

1. Returns the first value of `name` in the query of the URL, decoded (`%20` and `+` a space), Go's
`r.URL.Query().Get(name)`. The value is found in the query's text and only it is decoded: the pairs before it are not
made into strings, nor is a list of them made, as [query_params::first](../../query_params/first.md) does it; the
query of a URL is within the limit `first` keeps, so nothing is refused. Every value of a name, or every pair, is `url().query_params()`
([url::query_params](../../url/query_params.md)).
2. The query into a `T` of the program's through its `describe` ([field_list](../../../core/field_list/README.md)),
   Gin's `ShouldBindQuery`: each field from the parameter of its name, a sequence or a set from every value of the
   name, a field whose name is absent left as it is (an error when it is `required()`). A text is set as CSV reads it:
   a number in decimal, a bool as `true`, `1`, `false`, `0`, an enumeration by its name, an optional's value (empty:
   none). Nothing waits. What a type's own `from_text` returns is assigned into the field straight after it, with no
   test between them: a `from_text` that empties, moves or frees what holds the field's value (the optional it lies in,
   through state the program keeps) has its result assigned to a place that is gone, so it must not do it (DESIGN 1511).
3. The query through a [mapper](../../../core/mapper/README.md) of `T`: its writable entries from the parameters of
   their names, through their setters (a refusal is `invalid_value`); a parameter of anything else is passed over.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name, as it stands in the query once decoded |
| `m` | (3) the mapper the query is read through |

## Return value

- (1) The first value of the name, decoded, or `""` when the query has none.
- (2) The `T`; or the error of the field that could not be set, its path the field's name (`decode query /page:
  "x" is not an integer`): `encoding::errc::missing_field`, `type_mismatch`, `out_of_range`, `unsupported_value` (a field
  of a kind a parameter has no text for: a record, a map).

## Complexity

Linear in the size of the query.

## Exceptions

- (1) None.
- (2) What the construction of `T` and the assignment of its fields throw.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /search", [](net::http::request req, net::http::response_writer w) {
        w.write(req.query("q") + " | " + req.query("tag") + " | [" + req.query("page") + "]\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    print("{}", web.get(base + "/search?q=fresh+milk&tag=a%26b&tag=c")->text().value());
    srv.close();
}
```

Output:

```text
fresh milk | a&b | []
```

A query into a struct:

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

struct search {
    string q;
    int page = 1;
    vector<string> tag;

    void describe(field_list& f) {
        f.add("q", q).required();
        f.add("page", page);
        f.add("tag", tag);
    }
};

int main() {
    net::http::server srv;
    srv.route("GET /search", [](net::http::request req, net::http::response_writer w) {
        auto s = req.query<search>();
        if (!s) {
            w.error(400, s.error().message());
            return;
        }
        w.write(s->q + " p" + to_string(s->page) + " " + to_string(s->tag.size()) + " tags\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    print("{}", web.get(base + "/search?q=milk&page=2&tag=a&tag=b")->text().value());
    print("{}", web.get(base + "/search?q=milk&page=two")->text().value());
    print("{}", web.get(base + "/search")->text().value());
    srv.close();
}
```

Output:

```text
milk p2 2 tags
decode query /page: "two" is not an integer: type mismatch
decode query /q: missing field
```

## See also

- [path_value](path_value.md): a wildcard of the route
- [url](url.md): the whole URL
- [sgcl::net::http::request](README.md)
