[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [backend](README.md)

# sgcl::net::imap::backend::backend

```cpp
backend();                                     // (1)
template<class H>
backend(const H& h) noexcept;                  // (2)
template<class T>
backend(const tracked_ptr<T>& p) noexcept;     // (3)
template<class T>
backend(const root_ptr<T>& p) noexcept;        // (4)
template<class T>
backend(sgcl::unique_ptr<T>&& u) noexcept;     // (5)
template<class R>
backend(R&& r) noexcept(/* see below */);      // (6)
template<class R>
backend(R&) = delete;                          // (7)
backend(const backend&) noexcept = default;    // (8)
backend(backend&&) noexcept = default;         // (9)
```

Constructs a backend. Every form but (1), (8) and (9) takes part only for a type that declares
[net::family::imap_backend](../../family/imap_backend.md) and meets its contract: a class with the line and the ten
operations of a store. Not explicit: such a store converts to a backend wherever one is taken, `srv.backend = mail`.

1. A [memory_backend](../memory_backend/README.md) of its own.
2. A store of the library ([memory_backend](../memory_backend/README.md),
   [maildir_backend](../maildir_backend/README.md)), however given: its state is bound, never the handle object, so
   every backend made of the handle or of its copies is the same store, and the handle may go first.
3. A `tracked_ptr` to a store of the program's: held by it; a null one makes an empty backend.
4. A `root_ptr` to one: held, by a `tracked_ptr` of its object; null makes an empty backend.
5. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
6. A temporary of the program's store: moved or copied into a managed object of its own, which the backend owns.
7. An lvalue of any other object — a store of the program's on a stack or in a field, a `const` one, a `unique_ptr`
   not given as a temporary — does not bind: a store of the program's is made with `make_tracked` and passed as a
   `tracked_ptr`, or given as a temporary. A raw pointer, and a type with the operations and no `families` line, have
   no constructor at all.
8. A copy: the same store, the three words copied.
9. A move: the same as a copy.

## Parameters

| Parameter | Description |
|---|---|
| `h` | a store of the library |
| `p` | a pointer to a store of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `r` | a store of the program's, as a temporary |

## Complexity

Constant: a memory_backend made for (1), one barrier store for (2–5), one allocation and the copy or move of `r` for
(6), none for the rest.

## Exceptions

- (6) What the copy or the move of `r` into its managed object throws; none when that is noexcept, and so the
  constructor is.
- The rest: none.

## Example

A store of the program's: every operation passed to a memory_backend, the appends counted.

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net.h>
#include <sgcl/time.h>
#include <atomic>

using namespace sgcl;

struct counting {
    using families = sgcl::families<net::family::imap_backend>;

    net::imap::memory_backend inner;
    std::atomic<int> appends = 0;

    bool authenticate(string_view u, string_view p) { return inner.authenticate(u, p); }
    auto mailboxes(string_view u) { return inner.mailboxes(u); }
    auto create(string_view u, const string& n, const string& s) { return inner.create(u, n, s); }
    auto remove(string_view u, string_view n) { return inner.remove(u, n); }
    auto rename(string_view u, string_view f, const string& t) { return inner.rename(u, f, t); }
    auto subscribe(string_view u, const string& n, bool on) { return inner.subscribe(u, n, on); }
    auto open(string_view u, string_view n) { return inner.open(u, n); }
    auto read(string_view u, string_view n, uint32_t uid) { return inner.read(u, n, uid); }
    auto store(string_view u, string_view n, const vector<net::imap::flag_update>& c, uint32_t v) {
        return inner.store(u, n, c, v);
    }
    auto expunge(string_view u, string_view n, const vector<uint32_t>& uids, uint32_t v) {
        return inner.expunge(u, n, uids, v);
    }
    auto append(string_view u, string_view n, const string& m, const vector<string>& f,
                const time::datetime& d) {
        ++appends;
        return inner.append(u, n, m, f, d);
    }
};

int main() {
    sgcl::tracked_ptr store = make_tracked<counting>();
    store->inner.add_user("alice", "secret");
    net::imap::server srv;
    srv.backend = store;  // held by the tracked_ptr; an lvalue counting would not bind
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::imap::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::imap::security::none;
    string address = "127.0.0.1:" + to_string(l.local_endpoint().port());
    net::imap::client session = net::imap::client::connect(address, o);
    session.append("INBOX", "Subject: x\r\n\r\ny\r\n");
    println("{} append, {} {}", store->appends.load(), srv.backend.has_copy(),
            srv.backend.has_quota());
    srv.close();
}
```

Output:

```text
1 append, false false
```

## See also

- [backend](README.md)
- [net::family::imap_backend](../../family/imap_backend.md): what a store declares and has
- [memory_backend](../memory_backend/README.md)
