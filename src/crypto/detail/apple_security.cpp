//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/apple_security.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/crypto/detail/apple_security.h>

#include <cstdint>

namespace sgcl::inline v1::crypto::detail::apple {
#if (defined(__APPLE__))
    int trust_decision(const KeychainCalls& calls, Ref certificate, uint32_t domain) noexcept {
        Owned settings;
        if (calls.copy_trust_settings(certificate, domain, settings.out()) != 0 || !settings.get()) {
            return 0;
        }
        const Index n = array_count(settings.get());
        if (n == 0) {
            return 1;
        }
        Owned k_policy(string_create(nullptr, "kSecTrustSettingsPolicy", Utf8));
        Owned k_application(string_create(nullptr, "kSecTrustSettingsApplication", Utf8));
        Owned k_policy_string(string_create(nullptr, "kSecTrustSettingsPolicyString", Utf8));
        Owned k_result(string_create(nullptr, "kSecTrustSettingsResult", Utf8));
        for (Index i = 0; i < n; ++i) {
            Ref d = array_value(settings.get(), i);
            if (!d || dictionary_value(d, k_application.get()) || dictionary_value(d, k_policy_string.get())) {
                continue;
            }
            if (Ref policy = dictionary_value(d, k_policy.get())) {
                Owned properties(policy_copy_properties(policy));
                Ref oid = properties.get() ? dictionary_value(properties.get(), policy_oid) : nullptr;
                if (!oid || !equal(oid, policy_apple_ssl)) {
                    continue;
                }
            }
            int32_t result = ResultTrustRoot;
            if (Ref r = dictionary_value(d, k_result.get())) {
                if (!number_value(r, NumberSInt32, &result)) {
                    continue;
                }
            }
            if (result == ResultTrustRoot || result == ResultTrustAsRoot) {
                return 1;
            }
            if (result == ResultDeny) {
                return -1;
            }
        }
        return 0;
    }
#endif
}
