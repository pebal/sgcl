//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// snmp::trap_receiver at RULES 7's boundary of an object holding a resource
// (DESIGN 1040): dropped without close() and collected with
// force_collect(true), its descriptors and its reader task are back at the
// count before it was made; closed, the same at once (twice: the second
// does nothing). The reader holds its receiver by weak_ptr (DESIGN 1017):
// a receiver nothing holds is collected, and the reader, at its next look
// (a read deadline once a second, detail::SnmpReceiverLook), finds it gone,
// closes the socket itself and ends. On b47e0c8d2 the reader held the
// receiver's state, so a dropped receiver kept its socket and its reader
// for the process's life (one descriptor more after each).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <sgcl/net/snmp/notification.h>
#include <src/net/snmp/detail/notification.h>

#include <gtest/gtest.h>

#include <dirent.h>

using namespace sgcl;

namespace {
    // The process's open descriptors (/dev/fd, the directory's own included)
    int open_descriptors() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }

    int readers() {
        return net::snmp::detail::snmp_receiver_readers.load();
    }

    // No reader left: any receiver an earlier test dropped collected and its
    // reader ended (each collection with wait)
    bool settled() {
        return test_wait::eventually([] {
            collector::force_collect(true);
            return readers() == 0;
        });
    }
}

TEST(SnmpReceiverDropped, ADroppedReceiverLetsGoOfItsSocketAndItsReader) {
    // The warm-up goes the same way, so that what the runtime opens once
    // (the reactor's descriptors, those of the first read deadline: two more
    // in a process where nothing armed one before) is open before the count;
    // a descriptor left per receiver would still show below
    off_frame([] {
        auto warm = net::snmp::trap_receiver::listen("127.0.0.1:0");
        ASSERT_TRUE(warm);
    });
    ASSERT_TRUE(settled());   // the warm-up's reader ended with its receiver, any earlier test's too
    const int before = open_descriptors();
    ASSERT_GT(before, 0);
    off_frame([] {
        auto r = net::snmp::trap_receiver::listen("127.0.0.1:0");
        ASSERT_TRUE(r);
        EXPECT_NE(r->local_endpoint().port(), 0);
        EXPECT_TRUE(test_wait::eventually([] { return readers() == 1; }));   // its reader started (go(): on a worker)
    });
    // collected, the reader ends at its next look; each collection with
    // wait, so the condition asked after it sees what it freed
    EXPECT_TRUE(test_wait::eventually([&] {
        collector::force_collect(true);
        return open_descriptors() == before && readers() == 0;
    })) << "descriptors " << open_descriptors() << " (before " << before << "), readers " << readers();
}

TEST(SnmpReceiverDropped, CloseLetsGoAtOnceAndTwiceDoesNothing) {
    ASSERT_TRUE(settled());
    auto r = net::snmp::trap_receiver::listen("127.0.0.1:0");
    ASSERT_TRUE(r);
    ASSERT_TRUE(test_wait::eventually([] { return readers() == 1; }));
    const int open = open_descriptors();
    r->close();
    r->close();   // a second close: nothing more
    auto after = r->receive();
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().code(), net::errc::server_closed);
    ASSERT_TRUE(test_wait::eventually([&] { return readers() == 0; }));
    EXPECT_EQ(open_descriptors(), open - 1);   // its socket
}
