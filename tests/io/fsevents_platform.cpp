//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: src/io/detail/apple_fsevents.h declares the
// calls of FSEvents (CoreServices), CoreFoundation and libdispatch that
// io::watch makes on macOS under names of its own, bound by asm labels to the
// system's symbols, rather than through the SDK's headers. This file includes
// the SDK's headers (a test may) and holds every declaration against them:
// each function the same symbol and the same type as the calling convention
// passes it (tests/common/platform_abi.h), the callback's type too; the one
// structure that crosses the ABI, FSEventStreamContext, by size and by the
// offset and type of every field; each constant the SDK's value, the object
// kCFTypeArrayCallBacks the same symbol. Then a stream made through the
// declarations is read back through the SDK's: the context's info handed to
// its retain and release, the paths it watches. Checked against the macOS
// 26.5 SDK (Xcode's MacOSX.sdk).
#if defined(__APPLE__)

#include <tests/types.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>

#include <src/io/detail/apple_fsevents.h>
#include <tests/common/eventually.h>
#include <tests/common/platform_abi.h>
#include <tests/common/temp_dir.h>

#include <cstddef>
#include <atomic>
#include <type_traits>

namespace apple = sgcl::io::detail::apple;
namespace shape = sgcl_test::abi;

// the scalar and opaque types
static_assert(sizeof(apple::Index) == sizeof(CFIndex) && std::is_signed_v<apple::Index> == std::is_signed_v<CFIndex>);
static_assert(std::is_same_v<apple::EventFlags, FSEventStreamEventFlags>);
static_assert(std::is_same_v<apple::EventId, FSEventStreamEventId>);
static_assert(std::is_same_v<apple::Stream, FSEventStreamRef>);
static_assert(sizeof(apple::Queue) == sizeof(dispatch_queue_t));
static_assert(sizeof(apple::Ref) == sizeof(CFArrayRef));

// FSEventStreamContext, five words. FSEvents.h lays its structures out under
// #pragma pack(push, 2), so the SDK's is aligned to 2 bytes and the
// library's to 8: the offsets are the same (every field a word at a multiple
// of 8), and a context at the stronger alignment is one FSEvents reads as
// its own (it takes the context by pointer and copies it)
static_assert(sizeof(apple::StreamContext) == sizeof(FSEventStreamContext));
static_assert(alignof(FSEventStreamContext) == 2);
static_assert(alignof(apple::StreamContext) % alignof(FSEventStreamContext) == 0);
static_assert(offsetof(apple::StreamContext, version) == offsetof(FSEventStreamContext, version));
static_assert(offsetof(apple::StreamContext, info) == offsetof(FSEventStreamContext, info));
static_assert(offsetof(apple::StreamContext, retain) == offsetof(FSEventStreamContext, retain));
static_assert(offsetof(apple::StreamContext, release) == offsetof(FSEventStreamContext, release));
static_assert(offsetof(apple::StreamContext, copy_description) == offsetof(FSEventStreamContext, copyDescription));
static_assert(shape::same_value<decltype(apple::StreamContext::version), decltype(FSEventStreamContext::version)>());
static_assert(shape::same_value<decltype(apple::StreamContext::info), decltype(FSEventStreamContext::info)>());
static_assert(shape::same_value<decltype(apple::StreamContext::retain), CFAllocatorRetainCallBack>());
static_assert(shape::same_value<decltype(apple::StreamContext::release), CFAllocatorReleaseCallBack>());
static_assert(shape::same_value<decltype(apple::StreamContext::copy_description), CFAllocatorCopyDescriptionCallBack>());

// FSEventStreamCallback, the event paths a char** (no kFSEventStreamCreateFlagUseCFTypes)
static_assert(shape::same_value<apple::StreamCallback, FSEventStreamCallback>());

// the constants
static_assert(apple::Utf8 == kCFStringEncodingUTF8);
static_assert(apple::SinceNow == kFSEventStreamEventIdSinceNow);
static_assert(apple::CreateNoDefer == kFSEventStreamCreateFlagNoDefer);
static_assert(apple::CreateWatchRoot == kFSEventStreamCreateFlagWatchRoot);
static_assert(apple::CreateFileEvents == kFSEventStreamCreateFlagFileEvents);
static_assert(apple::MustScanSubDirs == kFSEventStreamEventFlagMustScanSubDirs);
static_assert(apple::UserDropped == kFSEventStreamEventFlagUserDropped);
static_assert(apple::KernelDropped == kFSEventStreamEventFlagKernelDropped);
static_assert(apple::RootChanged == kFSEventStreamEventFlagRootChanged);
static_assert(apple::ItemCreated == kFSEventStreamEventFlagItemCreated);
static_assert(apple::ItemRemoved == kFSEventStreamEventFlagItemRemoved);
static_assert(apple::ItemInodeMetaMod == kFSEventStreamEventFlagItemInodeMetaMod);
static_assert(apple::ItemRenamed == kFSEventStreamEventFlagItemRenamed);
static_assert(apple::ItemModified == kFSEventStreamEventFlagItemModified);
static_assert(apple::ItemFinderInfoMod == kFSEventStreamEventFlagItemFinderInfoMod);
static_assert(apple::ItemChangeOwner == kFSEventStreamEventFlagItemChangeOwner);
static_assert(apple::ItemXattrMod == kFSEventStreamEventFlagItemXattrMod);
static_assert(apple::ItemIsFile == kFSEventStreamEventFlagItemIsFile);
static_assert(apple::ItemIsDir == kFSEventStreamEventFlagItemIsDir);
static_assert(apple::ItemIsSymlink == kFSEventStreamEventFlagItemIsSymlink);

// the functions' types
static_assert(shape::same_function(&apple::release, &CFRelease));
static_assert(shape::same_function(&apple::string_create, &CFStringCreateWithCString));
static_assert(shape::same_function(&apple::array_create, &CFArrayCreate));
static_assert(shape::same_function(&apple::stream_create, &FSEventStreamCreate));
static_assert(shape::same_function(&apple::stream_set_dispatch_queue, &FSEventStreamSetDispatchQueue));
static_assert(shape::same_function(&apple::stream_start, &FSEventStreamStart));
static_assert(shape::same_function(&apple::stream_stop, &FSEventStreamStop));
static_assert(shape::same_function(&apple::stream_invalidate, &FSEventStreamInvalidate));
static_assert(shape::same_function(&apple::stream_release, &FSEventStreamRelease));
static_assert(shape::same_function(&apple::queue_create, &dispatch_queue_create));
static_assert(shape::same_function(&apple::sync_f, &dispatch_sync_f));
static_assert(shape::same_function(&apple::queue_release, &dispatch_release));

// Every declaration the system's symbol
TEST(IoFsEventsPlatform_Tests, TheDeclarationsAreTheSdks) {
    EXPECT_TRUE(shape::same_symbol(&apple::release, &CFRelease, "CFRelease"));
    EXPECT_TRUE(shape::same_symbol(&apple::string_create, &CFStringCreateWithCString, "CFStringCreateWithCString"));
    EXPECT_TRUE(shape::same_symbol(&apple::array_create, &CFArrayCreate, "CFArrayCreate"));
    EXPECT_TRUE(shape::same_symbol(&apple::stream_create, &FSEventStreamCreate, "FSEventStreamCreate"));
    EXPECT_TRUE(shape::same_symbol(&apple::stream_set_dispatch_queue, &FSEventStreamSetDispatchQueue, "FSEventStreamSetDispatchQueue"));
    EXPECT_TRUE(shape::same_symbol(&apple::stream_start, &FSEventStreamStart, "FSEventStreamStart"));
    EXPECT_TRUE(shape::same_symbol(&apple::stream_stop, &FSEventStreamStop, "FSEventStreamStop"));
    EXPECT_TRUE(shape::same_symbol(&apple::stream_invalidate, &FSEventStreamInvalidate, "FSEventStreamInvalidate"));
    EXPECT_TRUE(shape::same_symbol(&apple::stream_release, &FSEventStreamRelease, "FSEventStreamRelease"));
    EXPECT_TRUE(shape::same_symbol(&apple::queue_create, &dispatch_queue_create, "dispatch_queue_create"));
    EXPECT_TRUE(shape::same_symbol(&apple::sync_f, &dispatch_sync_f, "dispatch_sync_f"));
    EXPECT_TRUE(shape::same_symbol(&apple::queue_release, &dispatch_release, "dispatch_release"));
    // the object: the callbacks' structure itself
    EXPECT_TRUE(shape::same_symbol(apple::type_array_callbacks, &kCFTypeArrayCallBacks, "kCFTypeArrayCallBacks"));
}

namespace {
    struct ContextCalls {
        // written on FSEvents' and the queue's threads
        std::atomic<int> retained = 0;
        std::atomic<int> released = 0;
        std::atomic<int> ran = 0;
    };

    const void* retain_info(const void* info) {
        ++static_cast<ContextCalls*>(const_cast<void*>(info))->retained;
        return info;
    }

    void release_info(const void* info) {
        ++static_cast<ContextCalls*>(const_cast<void*>(info))->released;
    }

    void no_events(const __FSEventStream*, void*, size_t, void*, const apple::EventFlags[], const apple::EventId[]) {
    }

    void run(void* info) {
        ++static_cast<ContextCalls*>(info)->ran;
    }
}

// A stream made through the declarations, read back through the SDK's: the
// context's fields where FSEvents reads them (its retain and release given
// the info), the path it watches, the calls of a stream's life
TEST(IoFsEventsPlatform_Tests, AStreamMadeThroughTheDeclarations) {
    ContextCalls calls;
    sgcl_test::TempDir dir("sgcl-fsevents");
    const std::string root = dir.str();

    apple::Queue queue = apple::queue_create("sgcl.tests.fsevents", nullptr);
    ASSERT_NE(queue, nullptr);
    apple::Ref path = apple::string_create(nullptr, root.c_str(), apple::Utf8);
    ASSERT_NE(path, nullptr);
    const void* one[] = {path};
    apple::Ref paths = apple::array_create(nullptr, one, 1, apple::type_array_callbacks);
    ASSERT_NE(paths, nullptr);
    EXPECT_EQ(CFGetTypeID(paths), CFArrayGetTypeID());
    EXPECT_EQ(CFArrayGetCount(static_cast<CFArrayRef>(paths)), 1);
    EXPECT_EQ(CFArrayGetValueAtIndex(static_cast<CFArrayRef>(paths), 0), path);

    apple::StreamContext context = {0, &calls, &retain_info, &release_info, nullptr};
    apple::Stream stream = apple::stream_create(nullptr, &no_events, &context, paths, apple::SinceNow, 0.05, apple::CreateFileEvents | apple::CreateWatchRoot);
    apple::release(paths);
    apple::release(path);
    ASSERT_NE(stream, nullptr);
    EXPECT_EQ(calls.retained, 1);

    CFArrayRef watched = FSEventStreamCopyPathsBeingWatched(stream);
    ASSERT_NE(watched, nullptr);
    ASSERT_EQ(CFArrayGetCount(watched), 1);
    char back[1024] = {};
    ASSERT_TRUE(CFStringGetCString(static_cast<CFStringRef>(CFArrayGetValueAtIndex(watched, 0)), back, sizeof back, kCFStringEncodingUTF8));
    CFRelease(watched);
    // FSEvents gives the path as it resolved it (/private/var for /var), with a slash at the end
    std::string resolved(back);
    EXPECT_NE(resolved.find(root.substr(root.rfind('/') + 1)), std::string::npos) << resolved << " " << root;

    apple::stream_set_dispatch_queue(stream, queue);
    EXPECT_TRUE(apple::stream_start(stream));
    apple::stream_stop(stream);
    apple::stream_invalidate(stream);
    apple::stream_release(stream);
    apple::sync_f(queue, &calls, &run);
    EXPECT_EQ(calls.ran, 1);
    // FSEvents lets go of the info later, on a thread of its own (the SDK's
    // own calls do the same): waited for
    EXPECT_TRUE(test_wait::eventually([&] { return calls.released == 1; }));
    EXPECT_EQ(calls.retained, 1);
    apple::queue_release(queue);
}

#endif
