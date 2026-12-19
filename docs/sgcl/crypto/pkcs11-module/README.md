[sgcl](../../README.md) › [crypto](../README.md) › [pkcs11](../pkcs11.md)

# sgcl::crypto::pkcs11::module

```cpp
#include <sgcl/crypto/pkcs11.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::pkcs11 {
    class module {
    public:
        static expected<module, error> load(const string& path) noexcept;
        explicit module(const string& path);

        string description() const;
        string manufacturer() const;
        pair<int, int> version() const noexcept;
        expected<vector<pkcs11::slot>, error> slots(bool with_token = true) const;
        expected<token_info, error> token(uint64_t slot) const;
        expected<session, error> open(uint64_t slot, bool read_write = false) const;
        expected<session, error> open(string_view token_label, bool read_write = false) const;
        expected<void, error> close() const noexcept;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::pkcs11::module` is a PKCS #11 provider library loaded and initialized: SoftHSM's
`libsofthsm2.so`, OpenSC's `opensc-pkcs11.so`, YubiKey's `libykcs11`, an HSM vendor's client. It lists its slots and
their tokens and opens [sessions](../pkcs11-session/README.md) on them. Java's SunPKCS11 provider and Go's `crypto11`
do the same; the Cryptoki ABI is declared here from the OASIS specification, no vendor's header is needed.

## Rules

- **A handle of one word**: a copy shares the module.
- **One initialization per path in a process**: C_Initialize is the process's, so a second [load](load.md) of the same
  path shares the first's; the module is finalized when the last module and session of the path are collected, or
  by [close](close.md), after which every session and key of it answers `errc::unavailable`.
- **Its calls block**: a module is a library of its own; the slow calls of sessions and keys have `async_` forms.

## How it works

[load](load.md) opens the library with the dynamic loader, takes its function list (C_GetFunctionList) and calls
C_Initialize once for the path, asking the module to lock with the operating system's own primitives. Every other
call goes straight into the module through that list: no thread of the library's, no copy of what the module
hands back beyond the values asked for (each attribute at most 1 MiB, each listing at most 65 536 objects).

The process keeps a registry of the paths loaded: one entry a path, holding the path's live initialization or none,
kept once made. One lock guards the entries, the count of each initialization's holders (the modules and sessions of
the path) and every C_Initialize and C_Finalize in the process, whatever their paths: they run one at a time, each
under the lock. No managed memory is allocated under it, so the destructors of modules and sessions, which the
collector runs, take it too. A load looks under the lock for the path's live initialization and shares it, one
holder more (a module dropped but not yet collected still holds it). Otherwise the load makes the new initialization,
and the entry of a path not loaded before, outside the lock; under it again it looks once more (one that another load
made meanwhile is shared, the prepared one dropped), calls C_Initialize and publishes it. An open counts its session
under the lock. A module or a session that goes counts one less under the lock, and the last holder of an
initialization not closed calls C_Finalize under it and clears the entry: a load after it initializes the module
again, and a load beside it waits for the lock, so C_Initialize never runs beside the old C_Finalize. A load of a
live path costs the dynamic loader's opening of the library, the lock and a lookup among the paths loaded,
logarithmic in their number; an open and the end of a module or a session take the lock once each, and the
destructors of many modules and sessions that die in one sweep take it one after another. A module that another part
of the process had initialized (C_Initialize answers CKR_CRYPTOKI_ALREADY_INITIALIZED) is shared the same way but
never finalized by the library: its last holder and [close](close.md) end the library's calls, and C_Finalize is left
to the part that initialized it, which ends the sessions still open. A session's state, when collected, closes its
session (C_CloseSession) first, whoever initialized the module, unless the session or the module was closed before:
the registry keeps the initialization alive till then.

Every call into the module, a session's C_CloseSession when the collector reclaims the session among them, passes a
guard: it counts itself among the calls in flight, then looks whether the module is finalized, and a call after
[close](close.md) answers `errc::unavailable` at once without entering the module. close marks the module
finalized and waits until no call is in flight, outside the registry's lock (a call in flight may wait for a
collection, whose destructors take that lock), then calls C_Finalize under the lock and clears the path's entry: no
call is inside the module while C_Finalize runs, and a call that starts while close waits is refused, never held
behind it. A load of the path while close waits for its calls waits until that C_Finalize has returned, then
initializes the module again; neither wait holds up the collector. Before a close the guard adds at most four atomic
operations to a call and no lock; once a close has begun, the last call in flight takes a lock to wake it, and so
does every call refused after it.

## Member functions

| Function | Description |
|---|---|
| [load](load.md) | the module of a path, loaded and initialized (static) |
| [module](pkcs11-module.md) | the same, a failure thrown |

#### Observers

| Function | Description |
|---|---|
| [description](description.md) | the library's description (CK_INFO) |
| [manufacturer](manufacturer.md) | its manufacturer |
| [version](version.md) | the Cryptoki version it implements |

#### Slots and tokens

| Function | Description |
|---|---|
| [slots](slots.md) | the slots, those with a token by default |
| [token](token.md) | a slot's token, as it describes itself |
| [open](open.md) | a session on a slot's token, or on the token of a label |
| [close](close.md) | the module finalized |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::pkcs11::module hsm("/usr/local/lib/softhsm/libsofthsm2.so");
    auto session = hsm.open("signing", true);
    println("{} {}.{}", hsm.description(), hsm.version().first, hsm.version().second);
    println("{}", hsm.token(0)->label);
}
```

Output:

```text
sgcl test token 2.40
signing
```

## See also

- [session](../pkcs11-session/README.md), [private_key](../pkcs11-private_key/README.md)
- [sgcl::crypto::pkcs11](../pkcs11.md)
