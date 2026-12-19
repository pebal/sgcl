//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The public names of DESIGN 1036 (RULES 4 "Types", DESIGN 1049: a detail
// type a program sees has a public name; public types are declared in public
// headers): a program's unit including only the public headers, naming every
// type moved out of a header under detail/ and every new alias by its public
// name. What must not compile is checked by requires-expressions: the
// constructors from detail tags are private.
#include <tests/types.h>

#include <sgcl/async/semaphore.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/concurrent/queue.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/flat_map.h>
#include <sgcl/core/flat_set.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/slog/logger.h>
#include <sgcl/txt/regex.h>
#include <sgcl/txt/regex_set.h>

#include <string_view>
#include <type_traits>

using namespace sgcl;

namespace {
    // The types moved out of headers under detail/, each named as a program names it
    template<class... T>
    constexpr bool complete = ((sizeof(T) > 0) && ...);

    static_assert(complete<sorted_unique_t, sorted_equivalent_t>);
    static_assert(std::is_same_v<std::remove_cv_t<decltype(sorted_unique)>, sorted_unique_t>);
    static_assert(complete<crypto::deterministic_t>);
    static_assert(std::is_same_v<std::remove_cv_t<decltype(crypto::deterministic)>, crypto::deterministic_t>);
    static_assert(complete<crypto::p256::private_key, crypto::p384::private_key, crypto::p521::private_key, crypto::rsa::private_key>);
    static_assert(complete<crypto::jose::algorithm, crypto::jose::encryption, crypto::jose::key_type>);
    static_assert(complete<crypto::x509::ip_address, crypto::x509::ip_range, crypto::x509::key_usage, crypto::x509::ext_key_usage,
                           crypto::x509::signature_algorithm, crypto::x509::key_kind, crypto::x509::public_key, crypto::x509::extension,
                           crypto::x509::signing_key, crypto::x509::certificate_template, crypto::x509::certificate_request_template,
                           crypto::x509::name, crypto::x509::certificate_request>);
    static_assert(complete<crypto::x509::revocation_reason, crypto::x509::revocation_status, crypto::x509::ocsp_response_status,
                           crypto::x509::ocsp_single_response, crypto::x509::revoked_certificate>);
    static_assert(complete<codec::pixel_format, codec::transfer>);
    static_assert(complete<decltype(slog::group("req", "id", 1))>);

    // The new public aliases, each the type the signature named before
    static_assert(std::is_same_v<string_slice::view_type, std::string_view>);
    static_assert(std::is_same_v<decltype(std::declval<const string_slice&>().as_string_view()), string_slice::view_type>);
    static_assert(std::is_same_v<slice<const char16_t>::view_type, std::u16string_view>);
    static_assert(std::is_same_v<string_slice::basic_iterator<>, string_slice::iterator>);
    static_assert(std::is_same_v<string_slice::basic_iterator<char32_t>, runes::iterator>);
    static_assert(std::is_same_v<decltype(std::declval<const string_slice&>().begin<char32_t>()), string_slice::basic_iterator<char32_t>>);
    static_assert(std::is_same_v<string::basic_iterator<>, string::iterator>);
    static_assert(std::is_same_v<string::basic_iterator<char32_t>, runes::iterator>);
    static_assert(std::is_same_v<decltype(std::declval<const string&>().end<char32_t>()), string::basic_iterator<char32_t>>);
    static_assert(std::is_same_v<vector<int>::found<int*>, int*>);
    static_assert(std::is_same_v<decltype(std::declval<vector<int>&>().find_if([](int) { return true; })), vector<int>::found<vector<int>::iterator>>);
    static_assert(std::is_same_v<decltype(range(3).find_if([](int) { return true; })), optional<int>>);
    static_assert(std::is_constructible_v<txt::regex, txt::regex_literal>);
    static_assert(std::is_constructible_v<txt::regex_set, std::initializer_list<txt::regex_literal>>);

    // The constructors and members taking a detail tag are the library's alone (RULES 4)
    // (concepts: an access a requires-expression checks is a substitution failure only in a template)
    template<class Q>
    concept LinkedNodesFromOutside = requires(Q& q) { q.linked_nodes(concurrent::detail::QueueInternal{}); };
    template<class Q>
    concept RemoveIfFromOutside = requires(Q& q) { q.remove_if(concurrent::detail::QueueInternal{}, [](const int&) noexcept { return true; }); };
    template<class Q>
    concept ThroughQueueAccess = requires(Q& q) {
        concurrent::detail::QueueAccess::linked_nodes(q);
        concurrent::detail::QueueAccess::remove_if(q, [](const int&) noexcept { return true; });
    };
    static_assert(!std::is_constructible_v<concurrent::queue<int>, concurrent::detail::QueueUnlinked>);
    static_assert(!LinkedNodesFromOutside<concurrent::queue<int>>);
    static_assert(!RemoveIfFromOutside<concurrent::queue<int>>);
    static_assert(ThroughQueueAccess<concurrent::queue<int>>);   // the library's own way in
    static_assert(!std::is_constructible_v<bad_expected_access<int>, detail::ShareError, const tracked_ptr<int>&>);
    static_assert(std::is_constructible_v<bad_expected_access<int>, int>);
}

TEST(ApiPublicNames, TheMovedTypesAndTheAliasesServeAsTheyDid) {
    // a text slice read through the spelled names
    const string s("x\xC5\xBCy");
    const string_slice piece = s;
    const string_slice::view_type v = piece.as_string_view();
    EXPECT_EQ(v, std::string_view("x\xC5\xBCy"));
    EXPECT_EQ(piece.trim(string_slice::view_type("xy")).as_string_view(), "\xC5\xBC");
    string_slice::basic_iterator<char32_t> it = piece.begin<char32_t>();
    EXPECT_EQ(*++it, U'ż');
    string::basic_iterator<char32_t> e = s.end<char32_t>();
    EXPECT_EQ(*--e, U'y');
    vector<int> xs{1, 2, 3};
    vector<int>::found<vector<int>::iterator> f = xs.find_if([](int x) { return x == 2; });
    ASSERT_TRUE(f);
    EXPECT_EQ(*f, 2);
    // the tags, by their public names
    flat_set<int> sorted(sorted_unique, vector<int>{1, 2, 3});
    EXPECT_EQ(sorted.size(), 3u);
    EXPECT_EQ(codec::pixel_format::rgba8, codec::pixel_format(3));
    EXPECT_EQ(crypto::jose::algorithm::hs256, crypto::jose::algorithm(1));
    const txt::regex re("a+");
    EXPECT_TRUE(re.contains("caab"));
}
