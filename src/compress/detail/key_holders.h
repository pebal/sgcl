//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the readers of an archive that
// hold keys, which the archive's close() reaches (DESIGN 1023 B2)
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>

#include <algorithm>
#include <cstddef>

namespace sgcl::inline v1::compress::detail {
    // An archive's registry of the readers (and 7z's walks) that made keys
    // from its password: each held by a weak_ptr, as a registry entry made
    // for an object holds it (RULES 3.4), so a reader the program drops is
    // collected as before and its entry expires; no reader's destructor
    // touches the registry (nothing for the sweep to order, RULES 3.8).
    // Under the archive's lock. An entry is added when a reader makes its
    // keys, never for an entry that is not encrypted; the expired ones are
    // dropped when the vector is full, before it grows. An entry expires
    // only when the collector frees its reader, so between two collections
    // the registry keeps every reader made, alive or dropped: the vector
    // grows only when a prune finds nothing expired, and it holds at most
    // about twice the readers made and not yet collected at one time (the
    // readers alive and those made since the last collection), linear in
    // the readers made between collections, never in the reads of the
    // archive's life (ArchiveCloseKeys_Tests.TheRegistryHoldsTheReadersOfOneCollection:
    // 1000 and 4000 reads, a collection every 128, the same bound). A
    // prune is one pass over the vector; the readers of a collection
    // expire together, so it frees a share of the vector and an add costs
    // O(1) amortized.
    template<class R>
    class KeyHolders {
    public:
        void add(const tracked_ptr<R>& r) noexcept {
            if (_list.size() == _list.capacity() && !_list.empty()) {
                _list.erase(std::remove_if(_list.begin(), _list.end(), [](const weak_ptr<R>& w) { return w.expired(); }), _list.end());
            }
            _list.push_back(weak_ptr<R>(r));
        }

        // Every entry, the registry left empty (close(), under the lock;
        // the entries locked and worked on after it is released)
        vector<weak_ptr<R>> take() noexcept {
            vector<weak_ptr<R>> out;
            out.swap(_list);
            return out;
        }

        size_t size() const noexcept {
            return _list.size();
        }

    private:
        vector<weak_ptr<R>> _list;
    };
}
