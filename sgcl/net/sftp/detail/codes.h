//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstdint>
#include <vector>

// The numbers of SFTP version 3 (draft-ietf-secsh-filexfer-02) the client's
// inline calls name, apart from the protocol's code (src/net/sftp/detail/protocol.h)
namespace sgcl::inline v1::net::ssh::detail {
    using Bytes = std::vector<uint8_t>;   // the wire's bytes (as src/net/ssh/detail/wire.h names them)
}

namespace sgcl::inline v1::net::sftp::detail {
    using ssh::detail::Bytes;

    inline constexpr uint32_t Version = 3;

    enum : uint8_t {
        FxpInit = 1,
        FxpVersion = 2,
        FxpOpen = 3,
        FxpClose = 4,
        FxpRead = 5,
        FxpWrite = 6,
        FxpLstat = 7,
        FxpFstat = 8,
        FxpSetstat = 9,
        FxpFsetstat = 10,
        FxpOpendir = 11,
        FxpReaddir = 12,
        FxpRemove = 13,
        FxpMkdir = 14,
        FxpRmdir = 15,
        FxpRealpath = 16,
        FxpStat = 17,
        FxpRename = 18,
        FxpReadlink = 19,
        FxpSymlink = 20,
        FxpStatus = 101,
        FxpHandle = 102,
        FxpData = 103,
        FxpName = 104,
        FxpAttrs = 105,
        FxpExtended = 200,
        FxpExtendedReply = 201,
    };

    // The open flags (pflags)
    enum : uint32_t {
        FxfRead = 1,
        FxfWrite = 2,
        FxfAppend = 4,
        FxfCreat = 8,
        FxfTrunc = 0x10,
        FxfExcl = 0x20,
    };

    // The attributes' flags
    enum : uint32_t {
        AttrSize = 1,
        AttrUidGid = 2,
        AttrPermissions = 4,
        AttrAcModTime = 8,
        AttrExtended = 0x80000000u,
    };

    // The status codes
    enum : uint32_t {
        FxOk = 0,
        FxEof = 1,
        FxNoSuchFile = 2,
        FxPermissionDenied = 3,
        FxFailure = 4,
        FxBadMessage = 5,
        FxNoConnection = 6,
        FxConnectionLost = 7,
        FxOpUnsupported = 8,
    };

    // The largest packet taken (its length field), as OpenSSH's
    // SFTP_MAX_MSG_LENGTH
    inline constexpr uint32_t MaxPacket = 256 * 1024;
    // The largest read and write asked for and served: a packet less room
    // for its fields
    inline constexpr uint32_t MaxData = MaxPacket - 1024;
}
