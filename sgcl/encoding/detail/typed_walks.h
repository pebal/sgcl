//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

namespace sgcl::inline v1::encoding::detail {
    // The typed walks of json, cbor and xml (a program's value read or
    // written through its operations) go by calls for their first levels,
    // the code a shallow value has always run, and by frames on a stack of
    // their own below them, so that the data's depth limit and not the
    // thread's stack bounds them. The tests' hook: true, and every such walk
    // goes by frames from its first level, so that the frames meet the
    // shallow values the calls meet (read once, where a walk begins)
    //
    // What holds the objects those walks pass, whose frames
    // (core/detail/frame_stack.h) hold no tracked word: the program's code a
    // walk runs (a getter, a setter, a value form) may let go of the
    // program's last pointer to an object a pointer led the walk to: json's
    // and cbor's typed walks and protobuf's four walks hold such an object
    // by their own vector of tracked_ptr on the caller's stack while its
    // value is open (DESIGN 1493, 1502); the graph tools' walks hold every
    // object a pointer led them to until the call returns (GraphHeld, DESIGN
    // 1504) and keep a place of a container's element by value across that
    // code only where their pages say (DESIGN 1504, 1514, 1508). protobuf's
    // walks keep no place of a container's element across that code either
    // (DESIGN 1502): writing, a place inside a vector's, a deque's or a
    // fixed array's element by value is kept by its anchor, the container
    // and the index, and found again after that code ran (round 2), and a
    // set's, a map's, a list's element is walked inside the container's own
    // iteration; reading, a list's elements and a vector's or a deque's
    // messages by value are read one at a time in the element the
    // container's own call makes, and a vector's or a deque's pointers'
    // slots are found by their index (round 1).
    SGCL_API extern constinit bool typed_walks_by_frames;
}
