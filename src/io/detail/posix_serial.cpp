//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/posix_serial.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/detail/posix_serial.h>
#include <sgcl/io/detail/posix_tty.h>

namespace sgcl::inline v1::io::detail::tty {
#if !(defined(__APPLE__)) && (defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__)))
    bool speed_code(unsigned rate, Speed& out) noexcept {
        static constexpr struct {
            unsigned rate;
            Speed code;
        } table[] = {{50, 0000001}, {75, 0000002}, {110, 0000003}, {134, 0000004}, {150, 0000005}, {200, 0000006},
                     {300, 0000007}, {600, 0000010}, {1200, 0000011}, {1800, 0000012}, {2400, 0000013}, {4800, 0000014},
                     {9600, 0000015}, {19200, 0000016}, {38400, 0000017}, {57600, 0010001}, {115200, 0010002},
                     {230400, 0010003}, {460800, 0010004}, {500000, 0010005}, {576000, 0010006}, {921600, 0010007},
                     {1000000, 0010010}, {1152000, 0010011}, {1500000, 0010012}, {2000000, 0010013}, {2500000, 0010014},
                     {3000000, 0010015}, {3500000, 0010016}, {4000000, 0010017}};
        for (auto& e : table) {
            if (e.rate == rate) {
                out = e.code;
                return true;
            }
        }
        return false;
    }
#endif
}

namespace sgcl::inline v1::io::detail::tty {
#if (defined(__APPLE__))
    bool speed_code(unsigned rate, Speed& out) noexcept {
        out = rate;
        return true;
    }
#endif
}
