//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#if defined(__APPLE__)

#include <cstdint>

// kqueue's vnode note as the watches without a listing take it on macOS (a
// second wake beside FSEvents, DESIGN 1051): the bits of EVFILT_VNODE's
// fflags (kqueue(2)) and the open flags of a descriptor made for notes alone
// (open(2): O_EVTONLY, which keeps no volume busy) and of the listings that
// find the directories (O_NOFOLLOW on both, so that a directory swapped for
// a symlink is never opened through it, DESIGN 1070), as constants of the
// library's rather than the SDK's macros (the rule for platform headers).
// The registration itself is the reactor's (async::detail::Reactor::
// watch_vnode, over its one kqueue). The values are the SDK's
// (sys/event.h, sys/fcntl.h; macOS 26.5 SDK), each held equal to its macro
// by tests/io/kqueue_wake.cpp, which includes the real headers
namespace sgcl::inline v1::io::detail::apple {
    inline constexpr uint32_t NoteDelete = 0x00000001;   // NOTE_DELETE: the vnode was removed
    inline constexpr uint32_t NoteWrite = 0x00000002;    // NOTE_WRITE: its contents changed (a directory: an entry added, removed or renamed)
    inline constexpr uint32_t NoteExtend = 0x00000004;   // NOTE_EXTEND: its size grew
    inline constexpr uint32_t NoteAttrib = 0x00000008;   // NOTE_ATTRIB: its attributes changed
    inline constexpr uint32_t NoteRename = 0x00000020;   // NOTE_RENAME: it was renamed

    inline constexpr int OpenEventsOnly = 0x00008000;    // O_EVTONLY
    inline constexpr int OpenDirectory = 0x00100000;     // O_DIRECTORY
    inline constexpr int OpenCloseOnExec = 0x01000000;   // O_CLOEXEC
    inline constexpr int OpenNoFollow = 0x00000100;      // O_NOFOLLOW: a symlink as the last component refused
    inline constexpr int OpenReadOnly = 0x00000000;      // O_RDONLY

    // A watched directory's note: an entry made, removed or renamed in it,
    // the directory itself removed, renamed or its attributes changed
    inline constexpr uint32_t DirectoryNotes = NoteWrite | NoteExtend | NoteDelete | NoteRename | NoteAttrib;

    // A followed file's note: written, grown, removed or renamed (a rotation)
    inline constexpr uint32_t FileNotes = NoteWrite | NoteExtend | NoteDelete | NoteRename;
}

#endif
