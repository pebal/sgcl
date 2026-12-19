[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::handler

```cpp
#include <sgcl/slog/handler.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class handler {
    public:
        using families = sgcl::families<family::handler>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

**The record given to `handle` is valid for the call only: a handler that keeps it keeps its [clone](../record/clone.md).**

`sgcl::slog::handler` is any handler held as a value: a member of [slog::family::handler](../family/handler.md) — a
class that declares the family in its `families` line and has `handle(const record&)`, and `enabled(slog::level)` if
it would rather not be given some levels; a handler of the library; a lambda `void(const record&)`. A
[logger](../logger/README.md) made from one (`slog::logger(h)`, or [options](../options.md)`::handler`) gives it its
records instead of writing lines. It is slog's `Handler` interface value, with nothing to derive from and nothing
virtual: a `tracked_ptr` of what keeps the handler, a pointer to it and a table of its two operations made once per
type, as [io::writer](../../io/writer/README.md) holds a writer. The value is a member of the family itself, so a
handler of handlers takes it.

Go's `Handler` gets a logger's attributes apart (`WithAttrs`, `WithGroup`); here a handler has one method and the
[record](../record/README.md) says it all: the logger's attributes arrive inside it, as a tree.

## Rules

- **Made from.** A handle of the library that is a handler — [memory](../memory/README.md),
  [os_log_handler](../os_log_handler/README.md), [syslog](../syslog/README.md), [journald](../journald/README.md) —
  has its state bound, never the handle object, whether it is given as an lvalue, a copy or a temporary: every
  handler made of one handle or of its copies is the same object ([==](operator_cmp.md)), and the handle may go
  before the handler. A `tracked_ptr` or a `root_ptr` is held (a null one makes an empty handler); a `unique_ptr`
  from `make_tracked` given as a temporary is taken over. A temporary of your own, or a lambda, is copied into a
  managed object of its own. A type you cannot change joins through `sgcl::family_traits`
  ([the families of slog](../family/README.md)).
- **Refused.** An lvalue of a plain object does not bind — a class of your own, a `const` one, an lvalue `unique_ptr`,
  a raw pointer: the constructor for it is deleted, a compile error. A handler of your own is made with
  `make_tracked` and passed as a `tracked_ptr`, or given as a temporary. A class with `handle` and no `families` line
  is no handler, and a lambda that returns a value is none either.
- **Empty.** A default-constructed handler holds none (`!h`), nor does one made of a null `tracked_ptr` or of an
  empty handle: only [operator bool](operator_bool.md) and [==](operator_cmp.md) may be called on it, and
  [handle](handle.md) and [enabled](enabled.md) throw `std::logic_error` at the call. A logger is never made from
  one.
- **From every thread.** `handle` is called on the thread that logs, from every thread that logs at once. A handler
  of your own guards what it keeps; `memory` does.
- **A record is valid for the call.** The record, its attributes and their values point at the stack of the call and
  at the objects it named, or at the copy made for the call (below): valid while `handle` runs, as Go's
  `slog.Handler` is given its `Record`. Keeping the record itself — copied into a managed object, a global, a queue —
  is undefined for every record, a redacted one too; [clone](../record/clone.md) is a copy that owns all it holds, to
  keep for later.
- **The tree.** A handler gets the logger's attributes too: `with`'s before a `group` at the top, a logger's
  `group("req")` an attribute of kind group named `req` holding what came after it, and the call's own attributes
  inside the innermost group.
- A logger with a handler is not batched (`options::buffered`): the handler is given each record as it comes.
- A copy is the same handler: the words copied, the handler shared. A field, a capture, a task's parameter or
  another thread may hold one: its owner keeps the object, and a cycle through it (the handler's object holds a
  logger that holds it) is collected. It is not a handle, so no `atomic<slog::handler>` exists: a handler shared
  atomically is held in a managed object behind `atomic<tracked_ptr<…>>`. The destructor zeroes the word of the
  object, so a dead slot or frame points at nothing.
- The record a handler is given is redacted by the logger's [options](../options.md)`::redact` and its attributes
  given to its `replace_attr` hook: as it is when neither changes anything, else a copy with both done, valid for the
  call as the record is; with a hook, a record holding a value whose reading runs the program's code (a getter, a
  value form, a text form) is always the copy, made before the hook is given its attributes
  ([options](../options.md)). It carries the list for the call: a container, a variant or a document in a value is looked
  into when the handler reads it ([value](../value/README.md): `text()`, `json()`, `as_string()`, `as_group()`, and
  [clone](../record/clone.md)), `[REDACTED]` under a key on the list. The record's own fields — its time, level and
  message — are the handler's to treat.

## How it works

A logger with a handler makes no line: it builds the record on the stack of the call, a view of the message, the
attributes and the logger's own (copied once, when `with` made the logger), and calls `handle` on the thread that
logs. When the redaction and the hook change nothing, that view is what the handler gets: nothing is copied and
nothing allocated. The look inside containers and documents waits for a read: a record whose values the handler does
not read costs it nothing, and one it reads costs a look a key, about 3 ns, and a document's copy where a member's
name is on the list.

When they change something, the record is copied with the changes done, on the frame of the call: a record of five
attributes is copied there whole, with no allocation; a larger one goes on into managed blocks sized to it, held by
that frame until `handle` returns and then left to the collector. Nothing of it is plain memory. The copy is valid
for the call, as the view is, and the handler runs on a stack about 1–2 KB deeper than it would on a view; the depth
does not grow with the record.

The look at the record before the call stops where the logging thread's stack runs low, as every walk of a value does
([slog](../README.md)). A handler may read the record on another stack (a thread it starts while `handle` runs), and
that read would go on below that point. So a record whose look the stack ended short is copied too, even where the
redaction and the hook change nothing above it. The copy ends where its own walk ran low, and the redaction and the
hook are applied to every attribute in it, so the handler reads nothing that was not looked at.

In a task with [with_context](../with_context.md) attributes, the record lists the task's attributes before the
logger's, pointing at the copies both made when they were set: nothing is copied per record, and nothing is
allocated while the task's attributes and the logger's at the top of the tree are seven or fewer.

A handler that keeps records pays for what it keeps: a [clone](../record/clone.md) of each, managed memory of its
own. One that reads a record and lets it go — writes it out, counts it, sends it — pays nothing more.

The value is three words, and a record costs one indirect call to the handler's `handle`, as asking a level costs
one to its `enabled`: about 2 ns, as a direct call into the library costs. Binding a handle of the library or a
`tracked_ptr` copies the word of its state or object: no allocation, nothing thrown; a temporary of your own or a
lambda costs one managed object, made once. A held handler's call tests nothing for emptiness: an
empty handler has a table of its own, whose two entries throw, so the call on a held one is the indirect call alone
— measured per record logged in a task with attributes of its context, no slower for it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](handler.md) | constructs the handler, empty or holding one of the program |
| `(destructor)` | zeroes the word of the object and drops the owner |
| `operator=` | copies or moves the words of another handler; the handler moved from holds the same handler still |

#### Operations

| Function | Description |
|---|---|
| [handle](handle.md) | gives a record to the handler held |
| [enabled](enabled.md) | checks whether the handler wants records of a level |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | checks whether a handler is held |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two handlers hold the same object |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

struct errors_only {
    using families = sgcl::families<slog::family::handler>;

    void handle(const slog::record& r) const {
        println("{}: {}", r.message(), r.size());
        for (auto a : r) {
            println("  {} = {}", a.key(), a.value().text());
        }
    }

    bool enabled(slog::level l) const {
        return l >= slog::level::error;
    }
};

int main() {
    auto log = slog::logger(errors_only()).with("service", "api").group("req");
    log.info("not given to the handler");
    log.error("failed", "id", 7, "ok", false);
}
```

Output:

```text
failed: 2
  service = api
  req = [id=7 ok=false]
```

## See also

- [family::handler](../family/handler.md): what a handler is
- [memory](../memory/README.md): a handler that keeps the records
- [record](../record/README.md), [attr](../attr/README.md), [value](../value/README.md): what a handler reads
- `tests/slog/logger.cpp`: the handlers, `memory`, the record's views and `clone()`, checked
- [sgcl::slog](../README.md)
