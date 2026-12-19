// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: a secret in a
// form nobody zeroes (RULES 3.17, DESIGN 761), code K1 — a public field, parameter, result or hook parameter named
// as a secret whose type is a string, a std::string, a string_view (as a field or a result), an optional of one, a
// vector of bytes or of strings or an array of bytes (characters count as bytes, package 1459: such a row is of a
// new road, "/road"). A string_view parameter is the read form at the point of use
// and no finding; the forms that zero themselves (crypto::secret_text, secret_bytes, secret<N>) are none; a name
// outside the vocabulary is none (the reviewer's eye); a non-secret that shares a name carries a mark. Each line
// with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/crypto/secret.h>
#include <string>

namespace sgcl::fixture {
    struct credentials {
        string user;                                          // expect: none: not a secret's name
        string password;                                      // expect: K1
        crypto::secret_text passphrase;                       // expect: none: the form that zeroes itself
        crypto::secret_bytes hmac_key;                        // expect: none: the form that zeroes itself
        crypto::secret<32> secret_key;                        // expect: none: the form that zeroes itself
        optional<string> client_secret;                       // expect: K1
        vector<byte> stored_key;                              // expect: none: not a secret's name
        vector<byte> nkey_seed;                               // expect: K1
        vector<string> secrets;                               // expect: K1
        array<byte, 32> api_key;                              // expect: K1
        array<byte, 32> public_key;                           // expect: none: not a secret's name
        array<char, 32> refresh_token;                        // expect: K1/road: a character element (package 1459)
        vector<char> oauth_token;                             // expect: K1/road: the same
        std::string session_token;                            // expect: K1, S1
        string pin;                                           // expect: K1
        string proxy_password;                                // expect: K1
        string next_token;                                    // expect: none: not the word alone
        string token;                                         // expect: K1/marked // rules-lint: ok a page token of a listing
        int depth = 0;                                        // expect: none
    };

    struct server_options {
        function<bool(const string& user, const string& password)> authenticate;   // expect: K1: a hook's parameter
        function<bool(const string& user, string_view password)> check;             // expect: none: the read form
        function<optional<string>(const string& user)> password;                    // expect: K1: a lookup's result
        function<optional<string>(const string& user)> lookup;                      // expect: none: not a secret's name
        void (*on_token)(const string& token);                                      // expect: K1: a hook's parameter through a pointer
    };

    class url {
    public:
        string password() const;                                       // expect: K1: a secret as a string result
        string host() const;                                           // expect: none
        optional<string> access_token() const;                         // expect: K1
        void set_password(string_view password);                       // expect: none: the read form
        void set_passphrase(const string& passphrase);                 // expect: K1, S2
        void set_secret(string secret);                                // expect: K1
        void bind(const string& dn, optional<string> password);        // expect: K1, S2
        void sign(const crypto::secret_text& secret);                  // expect: none: the form that zeroes itself
        void verify(string_view text, span<const byte> secret);        // expect: none: a view of bytes read at the call
        void guard(function<bool(const string& user, const string& password)> check);   // expect: K1: a hook's parameter
        void check(function<bool(string_view password)> check);        // expect: none: the read form

    private:
        string _password;                                              // expect: none: not public
    };

    namespace detail {
        struct State {
            string password;                                           // expect: none: detail
        };
    }
}
