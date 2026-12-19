//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/field_list.h>

#include <cstdint>
#include <string_view>

// The messages of gRPC's server reflection (grpc.reflection.v1 and its
// v1alpha, the same messages under another package, which grpcurl and
// Postman still ask), and the part of descriptor.proto that tells which
// file declares a symbol. A oneof is written here as its fields, each
// optional: the wire is the same, one of them set.
namespace sgcl::inline v1::net::grpc::detail {
    inline constexpr const char* ReflectionV1 = "/grpc.reflection.v1.ServerReflection/ServerReflectionInfo";
    inline constexpr const char* ReflectionV1Alpha = "/grpc.reflection.v1alpha.ServerReflection/ServerReflectionInfo";

    struct ReflectionExtensionRequest {
        string containing_type;
        int32_t extension_number = 0;

        void describe(field_list& f) {
            f.add("containing_type", containing_type).number(1);
            f.add("extension_number", extension_number).number(2);
        }
    };

    struct ReflectionRequest {
        string host;
        optional<string> file_by_filename;
        optional<string> file_containing_symbol;
        optional<ReflectionExtensionRequest> file_containing_extension;
        optional<string> all_extension_numbers_of_type;
        optional<string> list_services;

        void describe(field_list& f) {
            f.add("host", host).number(1);
            f.add("file_by_filename", file_by_filename).number(3);
            f.add("file_containing_symbol", file_containing_symbol).number(4);
            f.add("file_containing_extension", file_containing_extension).number(5);
            f.add("all_extension_numbers_of_type", all_extension_numbers_of_type).number(6);
            f.add("list_services", list_services).number(7);
        }
    };

    struct ReflectionFiles {
        vector<vector<byte>> file_descriptor_proto;

        void describe(field_list& f) {
            f.add("file_descriptor_proto", file_descriptor_proto).number(1);
        }
    };

    struct ReflectionExtensionNumbers {
        string base_type_name;
        vector<int32_t> extension_number;

        void describe(field_list& f) {
            f.add("base_type_name", base_type_name).number(1);
            f.add("extension_number", extension_number).number(2);
        }
    };

    struct ReflectionService {
        string name;

        void describe(field_list& f) {
            f.add("name", name).number(1);
        }
    };

    struct ReflectionServices {
        vector<ReflectionService> service;

        void describe(field_list& f) {
            f.add("service", service).number(1);
        }
    };

    struct ReflectionError {
        int32_t error_code = 0;
        string error_message;

        void describe(field_list& f) {
            f.add("error_code", error_code).number(1);
            f.add("error_message", error_message).number(2);
        }
    };

    struct ReflectionResponse {
        string valid_host;
        optional<ReflectionRequest> original_request;
        optional<ReflectionFiles> file_descriptor_response;
        optional<ReflectionExtensionNumbers> all_extension_numbers_response;
        optional<ReflectionServices> list_services_response;
        optional<ReflectionError> error_response;

        void describe(field_list& f) {
            f.add("valid_host", valid_host).number(1);
            f.add("original_request", original_request).number(2);
            f.add("file_descriptor_response", file_descriptor_response).number(4);
            f.add("all_extension_numbers_response", all_extension_numbers_response).number(5);
            f.add("list_services_response", list_services_response).number(6);
            f.add("error_response", error_response).number(7);
        }
    };

    // descriptor.proto, the names alone: what a file declares
    struct DescName {
        string name;

        void describe(field_list& f) {
            f.add("name", name).number(1);
        }
    };

    struct DescService {
        string name;
        vector<DescName> method;

        void describe(field_list& f) {
            f.add("name", name).number(1);
            f.add("method", method).number(2);
        }
    };

    struct DescMessage {
        string name;
        vector<tracked_ptr<DescMessage>> nested_type;
        vector<DescName> enum_type;

        void describe(field_list& f) {
            f.add("name", name).number(1);
            f.add("nested_type", nested_type).number(3);
            f.add("enum_type", enum_type).number(4);
        }
    };

    struct DescFile {
        string name;
        string package;
        vector<string> dependency;
        vector<DescMessage> message_type;
        vector<DescName> enum_type;
        vector<DescService> service;

        void describe(field_list& f) {
            f.add("name", name).number(1);
            f.add("package", package).number(2);
            f.add("dependency", dependency).number(3);
            f.add("message_type", message_type).number(4);
            f.add("enum_type", enum_type).number(5);
            f.add("service", service).number(6);
        }
    };

    // Whether the file declares the symbol (a message, nested ones too, an
    // enum, a service, a method: "pkg.Service.Method")
    SGCL_API bool declares(const DescFile& f, std::string_view symbol);
}
