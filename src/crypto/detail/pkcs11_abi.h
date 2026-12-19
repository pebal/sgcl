//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the Cryptoki ABI (OASIS PKCS #11
// v2.40, with the EdDSA constants of v3.0), declared here from the
// specification: the types, the function list in its order, the constants
// the module uses. No pkcs11.h of an SDK is read or included. CK_ULONG is
// `unsigned long`: 8 bytes on Unix (LP64), 4 on Windows; the structures are
// packed to 1 byte on Windows, as the specification asks of that platform.

#if defined(_WIN32)
#pragma pack(push, 1)
#endif

namespace sgcl::inline v1::crypto::detail::ck {
    using ULONG = unsigned long;
    using BYTE = unsigned char;
    using BBOOL = unsigned char;
    using UTF8CHAR = unsigned char;
    using RV = ULONG;
    using SLOT_ID = ULONG;
    using SESSION_HANDLE = ULONG;
    using OBJECT_HANDLE = ULONG;
    using FLAGS = ULONG;
    using MECHANISM_TYPE = ULONG;
    using ATTRIBUTE_TYPE = ULONG;
    using OBJECT_CLASS = ULONG;
    using KEY_TYPE = ULONG;
    using USER_TYPE = ULONG;
    using NOTIFY = RV (*)(SESSION_HANDLE, ULONG, void*);

    struct VERSION {
        BYTE major;
        BYTE minor;
    };

    struct INFO {
        VERSION cryptokiVersion;
        UTF8CHAR manufacturerID[32];
        FLAGS flags;
        UTF8CHAR libraryDescription[32];
        VERSION libraryVersion;
    };

    struct SLOT_INFO {
        UTF8CHAR slotDescription[64];
        UTF8CHAR manufacturerID[32];
        FLAGS flags;
        VERSION hardwareVersion;
        VERSION firmwareVersion;
    };

    struct TOKEN_INFO {
        UTF8CHAR label[32];
        UTF8CHAR manufacturerID[32];
        UTF8CHAR model[16];
        unsigned char serialNumber[16];
        FLAGS flags;
        ULONG ulMaxSessionCount;
        ULONG ulSessionCount;
        ULONG ulMaxRwSessionCount;
        ULONG ulRwSessionCount;
        ULONG ulMaxPinLen;
        ULONG ulMinPinLen;
        ULONG ulTotalPublicMemory;
        ULONG ulFreePublicMemory;
        ULONG ulTotalPrivateMemory;
        ULONG ulFreePrivateMemory;
        VERSION hardwareVersion;
        VERSION firmwareVersion;
        unsigned char utcTime[16];
    };

    struct SESSION_INFO {
        SLOT_ID slotID;
        ULONG state;
        FLAGS flags;
        ULONG ulDeviceError;
    };

    struct MECHANISM {
        MECHANISM_TYPE mechanism;
        void* pParameter;
        ULONG ulParameterLen;
    };

    struct MECHANISM_INFO {
        ULONG ulMinKeySize;
        ULONG ulMaxKeySize;
        FLAGS flags;
    };

    struct ATTRIBUTE {
        ATTRIBUTE_TYPE type;
        void* pValue;
        ULONG ulValueLen;
    };

    struct C_INITIALIZE_ARGS {
        RV (*CreateMutex)(void**);
        RV (*DestroyMutex)(void*);
        RV (*LockMutex)(void*);
        RV (*UnlockMutex)(void*);
        FLAGS flags;
        void* pReserved;
    };

    struct RSA_PKCS_PSS_PARAMS {
        MECHANISM_TYPE hashAlg;
        ULONG mgf;
        ULONG sLen;
    };

    struct RSA_PKCS_OAEP_PARAMS {
        MECHANISM_TYPE hashAlg;
        ULONG mgf;
        ULONG source;
        void* pSourceData;
        ULONG ulSourceDataLen;
    };

    struct ECDH1_DERIVE_PARAMS {
        ULONG kdf;
        ULONG ulSharedDataLen;
        BYTE* pSharedData;
        ULONG ulPublicDataLen;
        BYTE* pPublicData;
    };

    struct FUNCTION_LIST;

    // The functions of a module, in the order of the specification's CK_FUNCTION_LIST
    struct FUNCTION_LIST {
        VERSION version;
        RV (*C_Initialize)(void*);
        RV (*C_Finalize)(void*);
        RV (*C_GetInfo)(INFO*);
        RV (*C_GetFunctionList)(FUNCTION_LIST**);
        RV (*C_GetSlotList)(BBOOL, SLOT_ID*, ULONG*);
        RV (*C_GetSlotInfo)(SLOT_ID, SLOT_INFO*);
        RV (*C_GetTokenInfo)(SLOT_ID, TOKEN_INFO*);
        RV (*C_GetMechanismList)(SLOT_ID, MECHANISM_TYPE*, ULONG*);
        RV (*C_GetMechanismInfo)(SLOT_ID, MECHANISM_TYPE, MECHANISM_INFO*);
        RV (*C_InitToken)(SLOT_ID, UTF8CHAR*, ULONG, UTF8CHAR*);
        RV (*C_InitPIN)(SESSION_HANDLE, UTF8CHAR*, ULONG);
        RV (*C_SetPIN)(SESSION_HANDLE, UTF8CHAR*, ULONG, UTF8CHAR*, ULONG);
        RV (*C_OpenSession)(SLOT_ID, FLAGS, void*, NOTIFY, SESSION_HANDLE*);
        RV (*C_CloseSession)(SESSION_HANDLE);
        RV (*C_CloseAllSessions)(SLOT_ID);
        RV (*C_GetSessionInfo)(SESSION_HANDLE, SESSION_INFO*);
        RV (*C_GetOperationState)(SESSION_HANDLE, BYTE*, ULONG*);
        RV (*C_SetOperationState)(SESSION_HANDLE, BYTE*, ULONG, OBJECT_HANDLE, OBJECT_HANDLE);
        RV (*C_Login)(SESSION_HANDLE, USER_TYPE, UTF8CHAR*, ULONG);
        RV (*C_Logout)(SESSION_HANDLE);
        RV (*C_CreateObject)(SESSION_HANDLE, ATTRIBUTE*, ULONG, OBJECT_HANDLE*);
        RV (*C_CopyObject)(SESSION_HANDLE, OBJECT_HANDLE, ATTRIBUTE*, ULONG, OBJECT_HANDLE*);
        RV (*C_DestroyObject)(SESSION_HANDLE, OBJECT_HANDLE);
        RV (*C_GetObjectSize)(SESSION_HANDLE, OBJECT_HANDLE, ULONG*);
        RV (*C_GetAttributeValue)(SESSION_HANDLE, OBJECT_HANDLE, ATTRIBUTE*, ULONG);
        RV (*C_SetAttributeValue)(SESSION_HANDLE, OBJECT_HANDLE, ATTRIBUTE*, ULONG);
        RV (*C_FindObjectsInit)(SESSION_HANDLE, ATTRIBUTE*, ULONG);
        RV (*C_FindObjects)(SESSION_HANDLE, OBJECT_HANDLE*, ULONG, ULONG*);
        RV (*C_FindObjectsFinal)(SESSION_HANDLE);
        RV (*C_EncryptInit)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE);
        RV (*C_Encrypt)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_EncryptUpdate)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_EncryptFinal)(SESSION_HANDLE, BYTE*, ULONG*);
        RV (*C_DecryptInit)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE);
        RV (*C_Decrypt)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_DecryptUpdate)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_DecryptFinal)(SESSION_HANDLE, BYTE*, ULONG*);
        RV (*C_DigestInit)(SESSION_HANDLE, MECHANISM*);
        RV (*C_Digest)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_DigestUpdate)(SESSION_HANDLE, BYTE*, ULONG);
        RV (*C_DigestKey)(SESSION_HANDLE, OBJECT_HANDLE);
        RV (*C_DigestFinal)(SESSION_HANDLE, BYTE*, ULONG*);
        RV (*C_SignInit)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE);
        RV (*C_Sign)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_SignUpdate)(SESSION_HANDLE, BYTE*, ULONG);
        RV (*C_SignFinal)(SESSION_HANDLE, BYTE*, ULONG*);
        RV (*C_SignRecoverInit)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE);
        RV (*C_SignRecover)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_VerifyInit)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE);
        RV (*C_Verify)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG);
        RV (*C_VerifyUpdate)(SESSION_HANDLE, BYTE*, ULONG);
        RV (*C_VerifyFinal)(SESSION_HANDLE, BYTE*, ULONG);
        RV (*C_VerifyRecoverInit)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE);
        RV (*C_VerifyRecover)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_DigestEncryptUpdate)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_DecryptDigestUpdate)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_SignEncryptUpdate)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_DecryptVerifyUpdate)(SESSION_HANDLE, BYTE*, ULONG, BYTE*, ULONG*);
        RV (*C_GenerateKey)(SESSION_HANDLE, MECHANISM*, ATTRIBUTE*, ULONG, OBJECT_HANDLE*);
        RV (*C_GenerateKeyPair)(SESSION_HANDLE, MECHANISM*, ATTRIBUTE*, ULONG, ATTRIBUTE*, ULONG, OBJECT_HANDLE*, OBJECT_HANDLE*);
        RV (*C_WrapKey)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE, OBJECT_HANDLE, BYTE*, ULONG*);
        RV (*C_UnwrapKey)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE, BYTE*, ULONG, ATTRIBUTE*, ULONG, OBJECT_HANDLE*);
        RV (*C_DeriveKey)(SESSION_HANDLE, MECHANISM*, OBJECT_HANDLE, ATTRIBUTE*, ULONG, OBJECT_HANDLE*);
        RV (*C_SeedRandom)(SESSION_HANDLE, BYTE*, ULONG);
        RV (*C_GenerateRandom)(SESSION_HANDLE, BYTE*, ULONG);
        RV (*C_GetFunctionStatus)(SESSION_HANDLE);
        RV (*C_CancelFunction)(SESSION_HANDLE);
        RV (*C_WaitForSlotEvent)(FLAGS, SLOT_ID*, void*);
    };

    using GetFunctionList = RV (*)(FUNCTION_LIST**);

    inline constexpr ULONG UNAVAILABLE_INFORMATION = ~ULONG(0);

    // return values
    inline constexpr RV OK = 0x0;
    inline constexpr RV CANCEL = 0x1;
    inline constexpr RV HOST_MEMORY = 0x2;
    inline constexpr RV SLOT_ID_INVALID = 0x3;
    inline constexpr RV GENERAL_ERROR = 0x5;
    inline constexpr RV FUNCTION_FAILED = 0x6;
    inline constexpr RV ARGUMENTS_BAD = 0x7;
    inline constexpr RV ATTRIBUTE_SENSITIVE = 0x11;
    inline constexpr RV ATTRIBUTE_TYPE_INVALID = 0x12;
    inline constexpr RV ATTRIBUTE_VALUE_INVALID = 0x13;
    inline constexpr RV DATA_INVALID = 0x20;
    inline constexpr RV DATA_LEN_RANGE = 0x21;
    inline constexpr RV DEVICE_ERROR = 0x30;
    inline constexpr RV DEVICE_MEMORY = 0x31;
    inline constexpr RV DEVICE_REMOVED = 0x32;
    inline constexpr RV ENCRYPTED_DATA_INVALID = 0x40;
    inline constexpr RV ENCRYPTED_DATA_LEN_RANGE = 0x41;
    inline constexpr RV FUNCTION_CANCELED = 0x50;
    inline constexpr RV FUNCTION_NOT_SUPPORTED = 0x54;
    inline constexpr RV KEY_HANDLE_INVALID = 0x60;
    inline constexpr RV KEY_SIZE_RANGE = 0x62;
    inline constexpr RV KEY_TYPE_INCONSISTENT = 0x63;
    inline constexpr RV KEY_FUNCTION_NOT_PERMITTED = 0x68;
    inline constexpr RV MECHANISM_INVALID = 0x70;
    inline constexpr RV MECHANISM_PARAM_INVALID = 0x71;
    inline constexpr RV OBJECT_HANDLE_INVALID = 0x82;
    inline constexpr RV OPERATION_ACTIVE = 0x90;
    inline constexpr RV OPERATION_NOT_INITIALIZED = 0x91;
    inline constexpr RV PIN_INCORRECT = 0xA0;
    inline constexpr RV PIN_INVALID = 0xA1;
    inline constexpr RV PIN_LEN_RANGE = 0xA2;
    inline constexpr RV PIN_EXPIRED = 0xA3;
    inline constexpr RV PIN_LOCKED = 0xA4;
    inline constexpr RV SESSION_CLOSED = 0xB0;
    inline constexpr RV SESSION_COUNT = 0xB1;
    inline constexpr RV SESSION_HANDLE_INVALID = 0xB3;
    inline constexpr RV SESSION_READ_ONLY = 0xB5;
    inline constexpr RV SIGNATURE_INVALID = 0xC0;
    inline constexpr RV SIGNATURE_LEN_RANGE = 0xC1;
    inline constexpr RV TEMPLATE_INCOMPLETE = 0xD0;
    inline constexpr RV TEMPLATE_INCONSISTENT = 0xD1;
    inline constexpr RV TOKEN_NOT_PRESENT = 0xE0;
    inline constexpr RV TOKEN_NOT_RECOGNIZED = 0xE1;
    inline constexpr RV TOKEN_WRITE_PROTECTED = 0xE2;
    inline constexpr RV USER_ALREADY_LOGGED_IN = 0x100;
    inline constexpr RV USER_NOT_LOGGED_IN = 0x101;
    inline constexpr RV USER_PIN_NOT_INITIALIZED = 0x102;
    inline constexpr RV USER_TYPE_INVALID = 0x103;
    inline constexpr RV RANDOM_NO_RNG = 0x121;
    inline constexpr RV BUFFER_TOO_SMALL = 0x150;
    inline constexpr RV CRYPTOKI_NOT_INITIALIZED = 0x190;
    inline constexpr RV CRYPTOKI_ALREADY_INITIALIZED = 0x191;

    // flags
    inline constexpr FLAGS F_LIBRARY_CANT_CREATE_OS_THREADS = 0x1;
    inline constexpr FLAGS F_OS_LOCKING_OK = 0x2;
    inline constexpr FLAGS F_TOKEN_PRESENT = 0x1;
    inline constexpr FLAGS F_REMOVABLE_DEVICE = 0x2;
    inline constexpr FLAGS F_HW_SLOT = 0x4;
    inline constexpr FLAGS F_RNG = 0x1;
    inline constexpr FLAGS F_WRITE_PROTECTED = 0x2;
    inline constexpr FLAGS F_LOGIN_REQUIRED = 0x4;
    inline constexpr FLAGS F_USER_PIN_INITIALIZED = 0x8;
    inline constexpr FLAGS F_PROTECTED_AUTHENTICATION_PATH = 0x100;
    inline constexpr FLAGS F_TOKEN_INITIALIZED = 0x400;
    inline constexpr FLAGS F_RW_SESSION = 0x2;
    inline constexpr FLAGS F_SERIAL_SESSION = 0x4;

    inline constexpr USER_TYPE U_SO = 0;
    inline constexpr USER_TYPE U_USER = 1;

    // object classes, key types, certificate types
    inline constexpr OBJECT_CLASS O_DATA = 0;
    inline constexpr OBJECT_CLASS O_CERTIFICATE = 1;
    inline constexpr OBJECT_CLASS O_PUBLIC_KEY = 2;
    inline constexpr OBJECT_CLASS O_PRIVATE_KEY = 3;
    inline constexpr OBJECT_CLASS O_SECRET_KEY = 4;
    inline constexpr KEY_TYPE K_RSA = 0x0;
    inline constexpr KEY_TYPE K_EC = 0x3;
    inline constexpr KEY_TYPE K_GENERIC_SECRET = 0x10;
    inline constexpr KEY_TYPE K_EC_EDWARDS = 0x40;
    inline constexpr ULONG C_X_509 = 0x0;

    // attributes
    inline constexpr ATTRIBUTE_TYPE A_CLASS = 0x0;
    inline constexpr ATTRIBUTE_TYPE A_TOKEN = 0x1;
    inline constexpr ATTRIBUTE_TYPE A_PRIVATE = 0x2;
    inline constexpr ATTRIBUTE_TYPE A_LABEL = 0x3;
    inline constexpr ATTRIBUTE_TYPE A_VALUE = 0x11;
    inline constexpr ATTRIBUTE_TYPE A_CERTIFICATE_TYPE = 0x80;
    inline constexpr ATTRIBUTE_TYPE A_ISSUER = 0x81;
    inline constexpr ATTRIBUTE_TYPE A_SERIAL_NUMBER = 0x82;
    inline constexpr ATTRIBUTE_TYPE A_KEY_TYPE = 0x100;
    inline constexpr ATTRIBUTE_TYPE A_SUBJECT = 0x101;
    inline constexpr ATTRIBUTE_TYPE A_ID = 0x102;
    inline constexpr ATTRIBUTE_TYPE A_SENSITIVE = 0x103;
    inline constexpr ATTRIBUTE_TYPE A_ENCRYPT = 0x104;
    inline constexpr ATTRIBUTE_TYPE A_DECRYPT = 0x105;
    inline constexpr ATTRIBUTE_TYPE A_SIGN = 0x108;
    inline constexpr ATTRIBUTE_TYPE A_VERIFY = 0x10A;
    inline constexpr ATTRIBUTE_TYPE A_DERIVE = 0x10C;
    inline constexpr ATTRIBUTE_TYPE A_MODULUS = 0x120;
    inline constexpr ATTRIBUTE_TYPE A_MODULUS_BITS = 0x121;
    inline constexpr ATTRIBUTE_TYPE A_PUBLIC_EXPONENT = 0x122;
    inline constexpr ATTRIBUTE_TYPE A_VALUE_LEN = 0x161;
    inline constexpr ATTRIBUTE_TYPE A_EXTRACTABLE = 0x162;
    inline constexpr ATTRIBUTE_TYPE A_EC_PARAMS = 0x180;
    inline constexpr ATTRIBUTE_TYPE A_EC_POINT = 0x181;

    // mechanisms
    inline constexpr MECHANISM_TYPE M_RSA_PKCS_KEY_PAIR_GEN = 0x0;
    inline constexpr MECHANISM_TYPE M_RSA_PKCS = 0x1;
    inline constexpr MECHANISM_TYPE M_RSA_PKCS_OAEP = 0x9;
    inline constexpr MECHANISM_TYPE M_RSA_PKCS_PSS = 0xD;
    inline constexpr MECHANISM_TYPE M_SHA_1 = 0x220;
    inline constexpr MECHANISM_TYPE M_SHA256 = 0x250;
    inline constexpr MECHANISM_TYPE M_SHA224 = 0x255;
    inline constexpr MECHANISM_TYPE M_SHA384 = 0x260;
    inline constexpr MECHANISM_TYPE M_SHA512 = 0x270;
    inline constexpr MECHANISM_TYPE M_EC_KEY_PAIR_GEN = 0x1040;
    inline constexpr MECHANISM_TYPE M_ECDSA = 0x1041;
    inline constexpr MECHANISM_TYPE M_ECDH1_DERIVE = 0x1050;
    inline constexpr MECHANISM_TYPE M_EC_EDWARDS_KEY_PAIR_GEN = 0x1055;
    inline constexpr MECHANISM_TYPE M_EDDSA = 0x1057;

    inline constexpr ULONG G_MGF1_SHA1 = 0x1;
    inline constexpr ULONG G_MGF1_SHA256 = 0x2;
    inline constexpr ULONG G_MGF1_SHA384 = 0x3;
    inline constexpr ULONG G_MGF1_SHA512 = 0x4;
    inline constexpr ULONG G_MGF1_SHA224 = 0x5;
    inline constexpr ULONG Z_DATA_SPECIFIED = 0x1;
    inline constexpr ULONG D_NULL = 0x1;
}

#if defined(_WIN32)
#pragma pack(pop)
#endif
