//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/resolv_conf.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/settings.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/resolv_conf.h>

#include <cstddef>
#if SGCL_SIMULATION
#include <sgcl/core/aliases.h>
#include <sgcl/io/file.h>
#endif

namespace sgcl::inline v1::net::detail {
    DnsSearchOrder dns_search_order(const DnsNameText& info, const ResolvConf& conf) noexcept {
        DnsSearchOrder o;
        if (info.rooted) {
            o.order[o.count++] = -1;
            return o;
        }
        bool first = info.dots >= conf.ndots;
        if (first) {
            o.order[o.count++] = -1;
        }
        for (size_t k = 0; k < conf.search.size() && k < ResolvConf::MaxSearch; ++k) {
            o.order[o.count++] = int(k);
        }
        if (!first) {
            o.order[o.count++] = -1;
        }
        return o;
    }

#if SGCL_SIMULATION
    std::string read_machine_file(const std::string& path) noexcept {
        std::string text;
        try {
            auto f = io::open(string(path));   // in a run: the machine's disk
            if (!f) {
                return text;
            }
            char buffer[4096];
            while (text.size() <= ResolvFileMax) {   // one byte past the bound: whether the file goes on
                const size_t room = ResolvFileMax + 1 - text.size() < sizeof buffer ? ResolvFileMax + 1 - text.size() : sizeof buffer;
                auto n = f->read(span<byte>(reinterpret_cast<byte*>(buffer), room));
                if (!n || *n == 0) {
                    break;
                }
                text.append(buffer, *n);
            }
            (void)f->close();
        } catch (...) {   // what reads no file is no configuration: none, as for a file that is not there
            text.clear();
        }
        keep_whole_lines(text);
        return text;
    }
#endif

    ResolvConfCache& resolv_conf_cache() noexcept {
        static ResolvConfCache* cache = new ResolvConfCache();   // never destroyed: its root lives as long as the process
        return *cache;
    }
}
