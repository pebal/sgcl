[sgcl](../../README.md) › [net](../README.md) › [family](README.md)

# sgcl::net::family::field_map

```cpp
#include <sgcl/net/family.h>   // or <sgcl/net.h>

namespace sgcl::net::family {
    struct field_map;  // get, contains, set, add, erase of a name; size(); begin() and end()
                       // over pairs of a name and a value
}
```

The family of the fields of a message: whatever holds names to their values, several values to a name, in the order
they came — `get`, `contains`, `set`, `add` and `erase` of a name, `size()`, and iteration over pairs of a name and
a value — and declares the family in one line. Its members are the [headers](../http/headers/README.md) of an HTTP
message, the [metadata](../grpc/metadata/README.md) of a gRPC call and the [query_params](../query_params/README.md)
of a URL. What a value is and how a missing one or a refusal is told is each member's: a header's `get` gives `""`
for none, metadata's a `nullopt`; a header's `set` returns the headers, a query's an `expected` that may refuse. The
contract names the operations and fixes `bool`, `size_t` and the pair; a function over any field map uses what they
share alike, `size`, `empty`, `contains` and iteration. The family is static: a function over it takes the full
class and calls its operations through its own type.

## Contract

What a function over `const req::declares<net::family::field_map> auto&` may call, and over
`req::declares<net::family::field_map> auto&` where it changes the map.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `get(name)` | `get(string_view name) const`; the class's result | the first value of the name, or the class's answer for none | required | the class's: linear in the fields |
| `contains(name)` | `bool contains(string_view name) const`; anything convertible | whether a field of the name is there | required | the same |
| `set(name, value)` | `set(const string& name, const string& value)`; the class's result | the fields of the name replaced by one | required | the same |
| `add(name, value)` | `add(const string& name, const string& value)`; the class's result | one field of the name added at the end | required | amortized constant |
| `erase(name)` | `erase(string_view name)`; the class's result | the fields of the name removed | required | linear in the fields |
| `size()` | `size_t size() const`; anything convertible | the number of fields | required | constant |
| `begin()`, `end()` | iterators of a `const` map, compared with `!=`, giving a pair whose `first` and `second` convert to `string` | the fields in the order they came, a name and a value each | required | constant |

The lookups and `erase` only read the name, so the contract asks them with a [string_view](../../core/aliases.md),
which every text converts to: a literal, a `std::string` or a piece of a string reaches a member's lookup with no
string made. `set` and `add` keep the name and the value, so it asks them with a `const string&`. The contract asks for
no `noexcept`.

## Implications

`field_map` implies nothing and is implied by nothing.

## Provider

[mixin::field_map\<D\>](../mixin/field_map/README.md) gives [empty](../mixin/field_map/empty.md), `size() == 0`.

## Value

None. The fields are read where the message is.

## The form of a function

- A function over any map of fields takes the full class, `const req::declares<net::family::field_map> auto& f`,
  and calls `f.contains(name)`, `f.size()`, the provider's `f.empty()` and iterates; one that changes the map takes
  `req::declares<net::family::field_map> auto& f` and calls `f.add(name, value)`, whose result it leaves to the
  class. The class's own members run, and nothing is made at the call.
- A test checks membership with `static_assert(req::declares<T, net::family::field_map>)`, and its negation for a
  type outside the family: a [url](../url/README.md), a `vector` of pairs.

## A class of the program

A class joins by the line, `using families = sgcl::families<net::family::field_map>;`, and the members of the
contract's shape; it derives [mixin::field_map](../mixin/field_map/README.md) for `empty()`.

A class written when the contract asked the lookups with a `const string&` (its `get`, `contains` or `erase` taking
one) meets the contract no more, whatever its line says: a `string_view` converts to a `string` only explicitly, so
`req::declares<T, net::family::field_map>` is `false`, and a call of a function over the family with it does not
compile, the error naming `req::declares` and the family's contract. Its three lookups take a `string_view` to join
again; a body that compares the name with a `string` keeps working, `==` taking the view.

## Satisfied by

- [http::headers](../http/headers/README.md), [grpc::metadata](../grpc/metadata/README.md),
  [query_params](../query_params/README.md);
- a class with the line and the members of the contract.

Not by a [url](../url/README.md), whose query is a `query_params`, nor by a `vector` of pairs, nor by a class with
`get`, `contains` and `size` and no line, nor by a class with the line whose lookups take a `const string&`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

// Whether any fields of a message have all the names asked
bool has_all(const req::declares<net::family::field_map> auto& fields,
             std::initializer_list<const char*> names) {
    for (auto name : names) {
        if (!fields.contains(name)) {
            return false;
        }
    }
    return true;
}

// Fields of the program: the lookups read the name, set and add keep it
class tags {
public:
    using families = sgcl::families<net::family::field_map>;

    optional<string> get(string_view name) const {
        for (const auto& f : _fields) {
            if (f.first == name) {
                return f.second;
            }
        }
        return nullopt;
    }

    bool contains(string_view name) const { return get(name).has_value(); }
    void set(const string& name, const string& value) { erase(name); add(name, value); }
    void add(const string& name, const string& value) { _fields.push_back({name, value}); }

    void erase(string_view name) {
        vector<pair<string, string>> kept;
        for (const auto& f : _fields) {
            if (f.first != name) {
                kept.push_back(f);
            }
        }
        _fields = kept;
    }

    size_t size() const { return _fields.size(); }
    auto begin() const { return _fields.begin(); }
    auto end() const { return _fields.end(); }

private:
    vector<pair<string, string>> _fields;
};

int main() {
    net::http::headers h;
    h.set("Host", "example.com").set("Accept", "*/*");
    net::query_params q("page=2&size=10");
    println("{} {}", has_all(h, {"Host", "Accept"}), has_all(q, {"page", "sort"}));
    tags t;
    t.add("lang", "en");
    println("{} {}", has_all(t, {"lang"}), req::declares<tags, net::family::field_map>);

    println("{} {}", req::declares<net::query_params, net::family::field_map>,
            req::declares<net::url, net::family::field_map>);
}
```

Output:

```text
true false
true true
true false
```

## See also

- [The families of net](README.md)
- [mixin::field_map](../mixin/field_map/README.md): `empty()`
- [req::declares](../../core/req/declares.md)
