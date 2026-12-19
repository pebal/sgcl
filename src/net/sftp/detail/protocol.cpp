//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/sftp/detail/protocol.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/io/fs.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/sftp/types.h>
#include <src/net/sftp/detail/protocol.h>

#include <chrono>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::sftp::detail {
    void write_attrs(Writer& w, const Attrs& a) {
        uint32_t flags = a.flags & ~AttrExtended;
        w.u32(flags);
        if (flags & AttrSize) {
            w.u64(a.size);
        }
        if (flags & AttrUidGid) {
            w.u32(a.uid).u32(a.gid);
        }
        if (flags & AttrPermissions) {
            w.u32(a.permissions);
        }
        if (flags & AttrAcModTime) {
            w.u32(a.atime).u32(a.mtime);
        }
    }

    bool read_attrs(Reader& r, Attrs& a) noexcept {
        a.flags = r.u32();
        if (a.flags & AttrSize) {
            a.size = r.u64();
        }
        if (a.flags & AttrUidGid) {
            a.uid = r.u32();
            a.gid = r.u32();
        }
        if (a.flags & AttrPermissions) {
            a.permissions = r.u32();
        }
        if (a.flags & AttrAcModTime) {
            a.atime = r.u32();
            a.mtime = r.u32();
        }
        if (a.flags & AttrExtended) {
            uint32_t n = r.u32();
            if (n > 1024) {
                r.fail();
                return false;
            }
            for (uint32_t i = 0; i < n && r.ok(); ++i) {
                (void)r.string();
                (void)r.string();
            }
        }
        return r.ok();
    }

    file_info info_of(const Attrs& a, std::string_view name) {
        file_info f;
        f.name = string(name);
        f.size = a.size;
        if (a.flags & AttrPermissions) {
            f.type = type_of_mode(a.permissions);
            f.mode = io::permissions(a.permissions & 07777);
        }
        f.uid = a.uid;
        f.gid = a.gid;
        if (a.flags & AttrAcModTime) {
            f.accessed = io::file_time(std::chrono::seconds(a.atime));
            f.modified = io::file_time(std::chrono::seconds(a.mtime));
        }
        return f;
    }

    Attrs attrs_of(const attributes& at, const file_info* current) {
        Attrs a;
        if (at.size) {
            a.flags |= AttrSize;
            a.size = *at.size;
        }
        if (at.uid || at.gid) {
            a.flags |= AttrUidGid;
            a.uid = at.uid ? *at.uid : (current ? current->uid : 0);
            a.gid = at.gid ? *at.gid : (current ? current->gid : 0);
        }
        if (at.mode) {
            a.flags |= AttrPermissions;
            a.permissions = uint32_t(*at.mode) & 07777;
        }
        if (at.accessed || at.modified) {
            a.flags |= AttrAcModTime;
            auto secs = [](io::file_time t) {
                return uint32_t(std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count());
            };
            a.atime = at.accessed ? secs(*at.accessed) : (current ? secs(current->accessed) : 0);
            a.mtime = at.modified ? secs(*at.modified) : (current ? secs(current->modified) : 0);
        }
        return a;
    }
}
