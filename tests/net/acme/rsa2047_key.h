//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An RSA key of 2047 bits, one under the 2048 an ACME account takes (package
// 1349: the refusal's bound), its PKCS #1 RSAPrivateKey DER as hex (what
// the oracle writes: `openssl genpkey -algorithm RSA -pkeyopt
// rsa_keygen_bits:2047 -outform DER`, OpenSSL 3), crypto::rsa making no key
// under 2048 bits. A key for the
// tests alone, nothing it protects
#pragma once

#include <sgcl/crypto/rsa.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace acme_test {
    inline constexpr char rsa2047_pkcs1_hex[] =
    "308204a20201000282010059ce9d6b5ca60e23dca1455735a40e746cd487e6aab6ee82da6b9e003fa31fd43e2cf0e4b19a60d2264ba00638"
    "8f02cac9c8f169bf139115c2228dc4a5f8767593dd1675cfd813c23d7f98fb4c2852f176dd1a762e69fe51138bee87d439f430a90d086687"
    "03a3daee05b753f34eb3efa82930a6cfe5103ef0567dbeeec36ec10a2fcef93d88b2b125074797da0645d35ed89a9e91eeda7ac2fb7a0fc8"
    "7f5b00182a7a8423d08227dd31a16541c1efeafd50b06a02e7f1355b68acbd41c5586b13d9f08b0ffedd87f2d0c1a1bc067c0c336f95288f"
    "06b54d7e253c2d78f030e959b1b4fc879b53c85abb8cbdd1f068fa87b043065721bae8403329b2b6bc1ac10203010001028201004af60241"
    "ee38910ef00710e8e55645d67a4cc00f12a9d4d61658c3ae736fc68e934351e3a23738dfd0a54932481d5ef8438bddae2596c08087e5edad"
    "99d7959138d5cefc917b4baad348613a48ec53a7474ef0da7a8d7080de2eebf0267e254c449f2346e92569acc106b66a7569591a0ea42afe"
    "e202d217a6e69ad937549b69a10fa635d92f3745d357cfab40d2c2fd49bd6b70a32ec388703a5840da59db96fdd69691203e17ccf6524be2"
    "e2e52850ed414fcb8f78f007bc6b055eb9d78c25a33b07b5480c8e9b89f2f6b0aef30cf6556d03d7bc42a3b859ab5405c16c7f567d7a5a16"
    "187c9c605280fc8550f4ac1b59039d457503add8321ab77c87cfbefd02818100ed567e0a6e934fcd238220f7ae3bdbda94892079be23391b"
    "4a90b8830a08bb7b273de0978a81ca4478f4b9235f519baccf4b264c9178334c4f97cf838ef37a77b729b623db6c7aa21ffba48e64ce096a"
    "7a0122e5c394024744d45600d45fd4d8645795ad3bf919dc5e2f7841ef78b54845235f16da9e908dd534a70218e15c5702818060de647932"
    "b7c76fb21161abad2a04d00c8f2ec072707807cdf3771c981381403e7c1b1f09ef84403aabab0dca327730fd47bd6e073e93f8aa50232f65"
    "b1f493a145cccf4b83566f58c304b6cdbf593cbc9cb0e6c40160ada5adbd1f659885b8aa48a9f87a3c9734756e19dadd2cbd874da910f347"
    "c65e46be864e810de352a7028181009d1bcf4daa8afb9d892ee011f5158ce0f1c8a065d6b6cc5bc38d6f86d70296d0dc563ab1362fdaac5f"
    "0168f900652e4f43ddb459a5465376e58d5201fd843182c40de9936cf22f6fd90a24915a2b85d225375159959109bd11d419a66cef8f1f3b"
    "b53ad0b54d9d8fe20d3c673155cf732ac9526df784559e7e0f5faaa4bbb1fb02818004c3ebfd6a59501e568c3459d5b2f379a8a482904510"
    "f356aef303310cea28b99859529c3c48e420a4c23d2ff87a73129de321968014bc02c79e199d034bb5d46d6299a8b8f64512453392cfcb5f"
    "566c7e7ad6d9035b6dfe1ce067255c421c91f10e920dff356bdad0cc11c98a87e0eaff0f0a1e6db17c81ce6d9cff0c47da9102818100ba35"
    "8de4ac488f7654f9ad3d49740fcee9b70485db8664c52d2c4ee2c08510fd59956dd709435345181d5e2348291d8a6817195afe126b0e7243"
    "53e6522225883a9f70f99c5733630ae2cccf2d51da790e05532fe773c8a34123e68e7d48fc989328a1d465f95d35487d74a8683f8997ea35"
    "4af7cab2734a327b267243cb8433";

    inline sgcl::crypto::rsa::private_key rsa2047_key() {
        const std::string hex(rsa2047_pkcs1_hex);
        std::vector<sgcl::byte> der(hex.size() / 2);
        for (size_t i = 0; i < der.size(); ++i) {
            der[i] = sgcl::byte(std::stoi(hex.substr(2 * i, 2), nullptr, 16));
        }
        auto k = sgcl::crypto::rsa::private_key::from_pkcs1_der(sgcl::span<const sgcl::byte>(der.data(), der.size()));
        return std::move(*k);
    }
}
