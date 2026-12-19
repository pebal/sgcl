//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the table of peer stores (package 1270, tests/common/peer_stores.h):
// a row for every store rules_lint G6 lists in codec, held to the lint's
// list by tests/tools/peer_stores_test.py.
#include <tests/types.h>
#include <tests/common/peer_stores.h>

namespace {
    using peer_stores::grows;
    using peer_stores::source;

    const peer_stores::row Rows[] = {
        // the QR encoder's modules (src/codec/detail/qr_encoder.cpp, QrSymbol::build): the program's text made a
        // symbol, never a peer's; its size is the version's, 40 at most
        {"sgcl::codec::detail::QrSymbol::_data", source::program, grows::one_store,
         "a symbol of version 40 at most, 177 x 177 modules (ISO/IEC 18004 table 1)",
         "the program's own call", {}, {}},
    };
}

PEER_STORES_TABLE(PeerStores_Codec, Rows);
