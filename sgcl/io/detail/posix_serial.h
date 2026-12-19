//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/io/detail/posix_tty.h>

// What io's serial ports add to the terminal's declarations (posix_tty.h):
// the c_cflag bits of the character's frame and of the flow control, the
// input checks of parity, the modem lines and the break by ioctl, tcdrain
// and tcflush, and the speed (macOS: the number itself, any number through
// IOSSIOSPEED; Linux: the B constants of termios), under names of their own
// and asm-labelled, the pattern of posix_tty.h and for its reason: termios'
// macros. tests/io/serial.cpp holds them against the real headers on macOS
// (checked against the macOS 26.5 SDK);
// the Linux values are the kernel's terminal interface and the C library's
// ABI, as the manual pages termios(3) and ioctl_tty(2) document them,
// untested here.
namespace sgcl::inline v1::io::detail::tty {
#if defined(__APPLE__)
    // c_iflag
    inline constexpr Flag IgnoreParity = 0x00000004;        // IGNPAR
    inline constexpr Flag CheckParity = 0x00000010;         // INPCK
    inline constexpr Flag InputFlowControl = 0x00000400;    // IXOFF
    inline constexpr Flag AnyRestarts = 0x00000800;         // IXANY
    // c_cflag
    inline constexpr Flag CharacterSize5 = 0x00000000;      // CS5
    inline constexpr Flag CharacterSize6 = 0x00000100;      // CS6
    inline constexpr Flag CharacterSize7 = 0x00000200;      // CS7
    inline constexpr Flag TwoStopBits = 0x00000400;         // CSTOPB
    inline constexpr Flag Receiver = 0x00000800;            // CREAD
    inline constexpr Flag OddParity = 0x00002000;           // PARODD
    inline constexpr Flag HangUpOnClose = 0x00004000;       // HUPCL
    inline constexpr Flag Local = 0x00008000;               // CLOCAL
    inline constexpr Flag HardwareFlow = 0x00030000;        // CRTSCTS (CCTS_OFLOW | CRTS_IFLOW)
    inline constexpr Flag StickParity = 0;                  // CMSPAR: none on macOS (mark and space are ENOTSUP)
    // tcflush's queues
    inline constexpr int FlushInput = 1;                    // TCIFLUSH
    inline constexpr int FlushOutput = 2;                   // TCOFLUSH
    // the modem lines (TIOCM_*)
    inline constexpr int LineDtr = 0002;
    inline constexpr int LineRts = 0004;
    inline constexpr int LineCts = 0040;
    inline constexpr int LineCd = 0100;
    inline constexpr int LineRi = 0200;
    inline constexpr int LineDsr = 0400;
    // ioctl's requests: _IOR('t', 106, int), _IOW('t', 108, int),
    // _IOW('t', 107, int), _IO('t', 123), _IO('t', 122), _IO('t', 13),
    // _IOW('T', 2, speed_t)
    inline constexpr unsigned long GetModemLines = 0x4004746a;   // TIOCMGET
    inline constexpr unsigned long SetModemLines = 0x8004746c;   // TIOCMBIS
    inline constexpr unsigned long ClearModemLines = 0x8004746b; // TIOCMBIC
    inline constexpr unsigned long SetBreak = 0x2000747b;        // TIOCSBRK
    inline constexpr unsigned long ClearBreak = 0x2000747a;      // TIOCCBRK
    inline constexpr unsigned long Exclusive = 0x2000740d;       // TIOCEXCL
    inline constexpr unsigned long SetSpeed = 0x80085402;        // IOSSIOSPEED (IOKit/serial/ioss.h)

    extern "C" {
        int sgcl_tcdrain(int fd) noexcept __asm__("_tcdrain");
        int sgcl_tcflush(int fd, int queue) noexcept __asm__("_tcflush");
        int sgcl_cfsetispeed(Termios* t, Speed s) noexcept __asm__("_cfsetispeed");
        int sgcl_cfsetospeed(Termios* t, Speed s) noexcept __asm__("_cfsetospeed");
    }

    // The speed of termios for a rate: on macOS the rate itself
    SGCL_API bool speed_code(unsigned rate, Speed& out) noexcept;
#elif defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
    inline constexpr Flag IgnoreParity = 0000004;
    inline constexpr Flag CheckParity = 0000020;
    inline constexpr Flag InputFlowControl = 0010000;
    inline constexpr Flag AnyRestarts = 0004000;
    inline constexpr Flag CharacterSize5 = 0000000;
    inline constexpr Flag CharacterSize6 = 0000020;
    inline constexpr Flag CharacterSize7 = 0000040;
    inline constexpr Flag TwoStopBits = 0000100;
    inline constexpr Flag Receiver = 0000200;
    inline constexpr Flag OddParity = 0001000;
    inline constexpr Flag HangUpOnClose = 0002000;
    inline constexpr Flag Local = 0004000;
    inline constexpr Flag HardwareFlow = 020000000000;
    inline constexpr Flag StickParity = 010000000000;      // CMSPAR
    inline constexpr int FlushInput = 0;
    inline constexpr int FlushOutput = 1;
    inline constexpr int LineDtr = 0x002;
    inline constexpr int LineRts = 0x004;
    inline constexpr int LineCts = 0x020;
    inline constexpr int LineCd = 0x040;
    inline constexpr int LineRi = 0x080;
    inline constexpr int LineDsr = 0x100;
    inline constexpr unsigned long GetModemLines = 0x5415;
    inline constexpr unsigned long SetModemLines = 0x5416;
    inline constexpr unsigned long ClearModemLines = 0x5417;
    inline constexpr unsigned long SetBreak = 0x5427;
    inline constexpr unsigned long ClearBreak = 0x5428;
    inline constexpr unsigned long Exclusive = 0x540C;
    inline constexpr unsigned long SetSpeed = 0;           // none: the B constants below

    extern "C" {
        int sgcl_tcdrain(int fd) noexcept __asm__("tcdrain");
        int sgcl_tcflush(int fd, int queue) noexcept __asm__("tcflush");
        int sgcl_cfsetispeed(Termios* t, Speed s) noexcept __asm__("cfsetispeed");
        int sgcl_cfsetospeed(Termios* t, Speed s) noexcept __asm__("cfsetospeed");
    }

    // The B constant of a rate (asm-generic/termbits.h); false for one
    // termios has none of
    SGCL_API bool speed_code(unsigned rate, Speed& out) noexcept;
#endif
}
