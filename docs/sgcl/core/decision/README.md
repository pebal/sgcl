[sgcl](../../README.md) › [core](../README.md)

# sgcl::decision\<T\>

```cpp
#include <sgcl/core/decision.h>   // or <sgcl/core.h>

namespace sgcl {
    enum class verdict : uint8_t;

    template<class T = void>
    struct decision;

    template<>
    struct decision<void>;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::decision<T>` is what a hook decided about its subject: let it through as it is, refuse it with the
protocol's code and a reason, or replace it with a new one. A hook is a function the program puts into a server's
or a logger's options, called with the thing on its way — a DNS answer, the recipients of a message, a log
attribute, a path — and every hook of the library that may change its subject returns this one type, so a lambda of
the program and a rule set made elsewhere answer it the same way. Hooks that only let through or refuse return a
`bool`, as before. Go and `std` have no such type: Go's `slog.HandlerOptions.ReplaceAttr` returns the new attribute,
an empty one to drop it, and each library invents its own convention.

A plain value of fields, an aggregate, so it is written with its factories in one line,
`decision<string>::deny("no such user", 550)`, or with the names of its fields,
`{.verdict = verdict::deny, .code = 452, .rule = "limits"}`.

## Rules

- `value` means something only for `verdict::replace`, `reason` and `code` only for `verdict::deny`: the other
  outcomes leave them as made (`T{}`, empty, 0). `code` 0 means the hook's own default (a server's usual refusal);
  what other codes mean is the module's: an HTTP status, an SMTP reply code, a DNS rcode.
- `rule` names who decided, for logs and counters: a rule set fills it with the rule's name; a function of the
  program leaves it empty or names itself.
- `T` must be default-constructible (`allow` and `deny` hold `T{}`); a type without a default constructor is decided
  as `optional<T>`. Copied and moved as its members are: a copy of a decision copies its value.
- A hook returns a decision and never waits: it runs on the path of the request it decides.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | the subject a replacing hook gives back: default-constructible; `void` for a hook that changes its subject in place ([Specializations](#specializations)) |

## Member objects

| Member | Description |
|---|---|
| `verdict` | the outcome, a [verdict](../verdict.md): `allow` (the default), `deny` or `replace` |
| `value` | `verdict::replace`: the new subject; `T{}` otherwise |
| `reason` | `verdict::deny`: why, for the log and, where the protocol carries text, for the peer; empty by default |
| `code` | `verdict::deny`: the protocol's code (403, 550, a DNS rcode); 0, the default, is the hook's own |
| `rule` | who decided: a rule's name; empty by default |

## Member functions

| Function | Description |
|---|---|
| [allow](allow.md) | the subject goes on as it is |
| [deny](deny.md) | the subject refused, with a reason and a code |
| [replace](replace.md) | the subject replaced by a value (by the hook in place, for `decision<void>`) |

## Specializations

`decision<void>` decides about a subject the hook changes in place through its setters (an HTTP request, a mapped
object), so that nothing large is copied: it has no `value`, and its `replace()` takes no argument and says that the
hook has changed the subject. Its other members and factories are those of the primary template, all `noexcept`,
[deny](deny.md) included: its reason, a `const string&`, is made a string at the call where it is not one.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

decision<string> route(const string& path) {
    if (path.starts_with("/admin/")) {
        return decision<string>::deny("administrators only", 403);
    }
    if (path == "/home") {
        return decision<string>::replace("/index.html");
    }
    return decision<string>::allow();
}

int main() {
    for (auto path : {"/admin/users", "/home", "/about"}) {
        decision<string> d = route(path);
        switch (d.verdict) {
            case verdict::allow: println("{}: as it is", path); break;
            case verdict::deny: println("{}: {} {}", path, d.code, d.reason); break;
            case verdict::replace: println("{}: {}", path, d.value); break;
        }
    }
}
```

Output:

```text
/admin/users: 403 administrators only
/home: /index.html
/about: as it is
```

## See also

- [verdict](../verdict.md): the three outcomes
- [function](../function/README.md): what holds a hook
- [expected](../expected/README.md): a value or an error, the result of an operation rather than of a hook
