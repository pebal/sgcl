//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: src/crypto/detail/keyring_platform.h
// declares the Keychain's calls of crypto::keyring on macOS (SecItemAdd,
// SecItemCopyMatching, SecItemUpdate, SecItemDelete,
// SecCopyErrorMessageString, the CoreFoundation calls that make their
// dictionaries, and the keys and values of a query) under names of its own,
// bound by asm labels to the system's symbols, rather than through the SDK's
// headers. This file includes the SDK's headers (a test may) and holds every
// declaration against them: each function the same symbol and the same type
// as the calling convention passes it (tests/common/platform_abi.h); each
// constant object (kSecClass … kCFBooleanTrue, the dictionary's callbacks)
// the same symbol and, for the CFTypeRefs, the same value; each status the
// SDK's. No structure of it crosses the ABI. Then the objects the
// declarations make are read through the SDK's calls, and a query made
// through them answers as the SDK's own call does. What it shares with
// apple_security.h (Ref, Index, Status, Utf8) is held by
// tests/crypto/x509_keychain.cpp. Checked against the macOS 26.5 SDK
// (Xcode's MacOSX.sdk).
#if defined(__APPLE__)

#include <gtest/gtest.h>

#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>

#include <src/crypto/detail/keyring_platform.h>
#include <tests/common/platform_abi.h>

#include <chrono>
#include <cstring>
#include <string>
#include <unistd.h>

namespace sec = sgcl::crypto::detail::keyring_os::sec;
namespace apple = sgcl::crypto::detail::apple;
namespace shape = sgcl_test::abi;

// the statuses
static_assert(sec::success == errSecSuccess);
static_assert(sec::duplicate_item == errSecDuplicateItem);
static_assert(sec::item_not_found == errSecItemNotFound);
static_assert(shape::same_value<apple::Status, OSStatus>());

// the functions' types
static_assert(shape::same_function(&sec::dictionary_create, &CFDictionaryCreate));
static_assert(shape::same_function(&sec::data_create, &CFDataCreate));
static_assert(shape::same_function(&sec::string_create_bytes, &CFStringCreateWithBytes));
static_assert(shape::same_function(&sec::string_get_cstring, &CFStringGetCString));
static_assert(shape::same_function(&sec::item_add, &SecItemAdd));
static_assert(shape::same_function(&sec::item_copy_matching, &SecItemCopyMatching));
static_assert(shape::same_function(&sec::item_update, &SecItemUpdate));
static_assert(shape::same_function(&sec::item_delete, &SecItemDelete));
static_assert(shape::same_function(&sec::copy_error_message, &SecCopyErrorMessageString));

// the constant objects' types: a CFTypeRef each
static_assert(shape::same_value<decltype(sec::boolean_true), decltype(kCFBooleanTrue)>());
static_assert(shape::same_value<decltype(sec::k_class), decltype(kSecClass)>());
static_assert(shape::same_value<decltype(sec::k_class_generic_password), decltype(kSecClassGenericPassword)>());
static_assert(shape::same_value<decltype(sec::k_attr_service), decltype(kSecAttrService)>());
static_assert(shape::same_value<decltype(sec::k_attr_account), decltype(kSecAttrAccount)>());
static_assert(shape::same_value<decltype(sec::k_value_data), decltype(kSecValueData)>());
static_assert(shape::same_value<decltype(sec::k_return_data), decltype(kSecReturnData)>());
static_assert(shape::same_value<decltype(sec::k_match_limit), decltype(kSecMatchLimit)>());
static_assert(shape::same_value<decltype(sec::k_match_limit_one), decltype(kSecMatchLimitOne)>());

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
// Every declaration the system's symbol, every constant the SDK's object
TEST(Crypto_KeyringPlatform, TheDeclarationsAreTheSdks) {
    EXPECT_TRUE(shape::same_symbol(&sec::dictionary_create, &CFDictionaryCreate, "CFDictionaryCreate"));
    EXPECT_TRUE(shape::same_symbol(&sec::data_create, &CFDataCreate, "CFDataCreate"));
    EXPECT_TRUE(shape::same_symbol(&sec::string_create_bytes, &CFStringCreateWithBytes, "CFStringCreateWithBytes"));
    EXPECT_TRUE(shape::same_symbol(&sec::string_get_cstring, &CFStringGetCString, "CFStringGetCString"));
    EXPECT_TRUE(shape::same_symbol(&sec::item_add, &SecItemAdd, "SecItemAdd"));
    EXPECT_TRUE(shape::same_symbol(&sec::item_copy_matching, &SecItemCopyMatching, "SecItemCopyMatching"));
    EXPECT_TRUE(shape::same_symbol(&sec::item_update, &SecItemUpdate, "SecItemUpdate"));
    EXPECT_TRUE(shape::same_symbol(&sec::item_delete, &SecItemDelete, "SecItemDelete"));
    EXPECT_TRUE(shape::same_symbol(&sec::copy_error_message, &SecCopyErrorMessageString, "SecCopyErrorMessageString"));

    // the objects: the same symbols, the CFTypeRefs the same values
    EXPECT_TRUE(shape::same_symbol(sec::dictionary_key_callbacks, &kCFTypeDictionaryKeyCallBacks, "kCFTypeDictionaryKeyCallBacks"));
    EXPECT_TRUE(shape::same_symbol(sec::dictionary_value_callbacks, &kCFTypeDictionaryValueCallBacks, "kCFTypeDictionaryValueCallBacks"));
    EXPECT_TRUE(shape::same_symbol(&sec::boolean_true, &kCFBooleanTrue, "kCFBooleanTrue"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_class, &kSecClass, "kSecClass"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_class_generic_password, &kSecClassGenericPassword, "kSecClassGenericPassword"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_attr_service, &kSecAttrService, "kSecAttrService"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_attr_account, &kSecAttrAccount, "kSecAttrAccount"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_value_data, &kSecValueData, "kSecValueData"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_return_data, &kSecReturnData, "kSecReturnData"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_match_limit, &kSecMatchLimit, "kSecMatchLimit"));
    EXPECT_TRUE(shape::same_symbol(&sec::k_match_limit_one, &kSecMatchLimitOne, "kSecMatchLimitOne"));
    EXPECT_EQ(sec::boolean_true, static_cast<const void*>(kCFBooleanTrue));
    EXPECT_EQ(sec::k_class, static_cast<const void*>(kSecClass));
    EXPECT_EQ(sec::k_class_generic_password, static_cast<const void*>(kSecClassGenericPassword));
    EXPECT_EQ(sec::k_attr_service, static_cast<const void*>(kSecAttrService));
    EXPECT_EQ(sec::k_attr_account, static_cast<const void*>(kSecAttrAccount));
    EXPECT_EQ(sec::k_value_data, static_cast<const void*>(kSecValueData));
    EXPECT_EQ(sec::k_return_data, static_cast<const void*>(kSecReturnData));
    EXPECT_EQ(sec::k_match_limit, static_cast<const void*>(kSecMatchLimit));
    EXPECT_EQ(sec::k_match_limit_one, static_cast<const void*>(kSecMatchLimitOne));
}
#pragma clang diagnostic pop

// The objects the declarations make, read through the SDK's calls: a string
// of bytes (the encoding and the Boolean passed where the SDK reads them), a
// data, a dictionary of the type callbacks (its values retained: read after
// the caller's own are released); and a query made through them answers
// item-not-found as the SDK's own call answers it, with the system's message
TEST(Crypto_KeyringPlatform, TheObjectsReadThroughTheSdk) {
    const char text[] = "za\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87";   // zażółć
    apple::Ref s = sec::text(text);
    ASSERT_NE(s, nullptr);
    EXPECT_EQ(CFGetTypeID(s), CFStringGetTypeID());
    char back[64] = {};
    ASSERT_TRUE(CFStringGetCString(static_cast<CFStringRef>(s), back, sizeof back, kCFStringEncodingUTF8));
    EXPECT_STREQ(back, text);
    char ours[64] = {};
    EXPECT_TRUE(sec::string_get_cstring(s, ours, sizeof ours, apple::Utf8));
    EXPECT_STREQ(ours, text);
    EXPECT_FALSE(sec::string_get_cstring(s, ours, 4, apple::Utf8));   // too small: false, as the SDK says
    // the Boolean where the SDK reads it: UTF-16 with a byte-order mark, which
    // an external representation reads as the mark (one character) and a
    // plain one as a character (two; UTF-8's mark is dropped either way), as
    // the SDK's own calls read them
    const uint8_t bom[] = {0xff, 0xfe, 'a', 0};
    for (bool external : {false, true}) {
        apple::Ref ours = sec::string_create_bytes(nullptr, bom, 4, kCFStringEncodingUnicode, external);
        CFStringRef theirs = CFStringCreateWithBytes(nullptr, bom, 4, kCFStringEncodingUnicode, external);
        ASSERT_NE(ours, nullptr);
        ASSERT_NE(theirs, nullptr);
        EXPECT_EQ(CFStringGetLength(static_cast<CFStringRef>(ours)), CFStringGetLength(theirs)) << external;
        EXPECT_EQ(CFStringGetLength(theirs), external ? 1 : 2);
        apple::release(ours);
        CFRelease(theirs);
    }

    const uint8_t bytes[] = {0, 1, 2, 0xff};
    apple::Ref d = sec::data_create(nullptr, bytes, 4);
    ASSERT_NE(d, nullptr);
    EXPECT_EQ(CFDataGetLength(static_cast<CFDataRef>(d)), 4);
    EXPECT_EQ(std::memcmp(CFDataGetBytePtr(static_cast<CFDataRef>(d)), bytes, 4), 0);

    const apple::Ref keys[] = {sec::k_attr_service, sec::k_value_data, sec::k_return_data};
    const apple::Ref values[] = {s, d, sec::boolean_true};
    apple::Ref dict = sec::dictionary_create(nullptr, keys, values, 3, sec::dictionary_key_callbacks, sec::dictionary_value_callbacks);
    apple::release(s);
    apple::release(d);
    ASSERT_NE(dict, nullptr);
    CFDictionaryRef cf = static_cast<CFDictionaryRef>(dict);
    EXPECT_EQ(CFDictionaryGetCount(cf), 3);
    CFStringRef expected = CFStringCreateWithCString(nullptr, text, kCFStringEncodingUTF8);
    EXPECT_TRUE(CFEqual(CFDictionaryGetValue(cf, kSecAttrService), expected));
    CFRelease(expected);
    EXPECT_EQ(CFDataGetLength(static_cast<CFDataRef>(CFDictionaryGetValue(cf, kSecValueData))), 4);
    EXPECT_EQ(CFDictionaryGetValue(cf, kSecReturnData), kCFBooleanTrue);
    apple::release(dict);

    // a service of this run alone: no item
    const std::string service = "sgcl-keyring-platform-" + std::to_string(::getpid()) + "-" +
                                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    sec::Query query(service, "nobody", {{sec::k_return_data, sec::boolean_true}, {sec::k_match_limit, sec::k_match_limit_one}});
    ASSERT_NE(query.dictionary.get(), nullptr);
    apple::Ref found = nullptr;
    EXPECT_EQ(sec::item_copy_matching(query.dictionary.get(), &found), sec::item_not_found);
    EXPECT_EQ(found, nullptr);
    CFTypeRef theirs = nullptr;
    EXPECT_EQ(SecItemCopyMatching(static_cast<CFDictionaryRef>(query.dictionary.get()), &theirs), errSecItemNotFound);
    EXPECT_EQ(sec::item_delete(query.dictionary.get()), sec::item_not_found);

    apple::Owned message(sec::copy_error_message(sec::item_not_found, nullptr));
    CFStringRef sdk = SecCopyErrorMessageString(errSecItemNotFound, nullptr);
    ASSERT_NE(message.get(), nullptr);
    ASSERT_NE(sdk, nullptr);
    EXPECT_TRUE(CFEqual(message.get(), sdk));
    CFRelease(sdk);
}

#endif
