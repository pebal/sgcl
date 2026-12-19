//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

// The entries of the maps a writer's walks hold open (DESIGN 1558; the walk,
// walk_held, in src/encoding/detail/held_entries.h)
namespace sgcl::inline v1::detail {
    // An entry of a held map: the word of its node and its places
    struct HeldEntry {
        tracked_ptr<const void> owner;   // the node's memory, never the entry's life: held_in says that
        const void* key;
        const void* value;

        // the word stored once where the entry is made
        HeldEntry(const tracked_ptr<const void>& o, const void* k, const void* v) noexcept
        : owner(o), key(k), value(v) {}
    };

    // One store a writer owns (the writer a local of its call, so the store
    // lies on that stack): each held walk appends its map's entries on top
    // and cuts them back when it ends, so a level of maps inside one another
    // keeps an index on the stack, not its entries, and the block, grown by
    // doubling, serves every map of the call
    struct HeldStore {
        vector<HeldEntry> entries;
    };
}
