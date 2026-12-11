
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
    #define FACODE_BRIDGE_EXPORT \
        extern "C" __declspec(dllexport)
#else
    #define FACODE_BRIDGE_EXPORT \
        extern "C"
#endif

#define FACODE_BRIDGE_ABI_VERSION 1

enum FACodeValueType {
    FACODE_NULL   = 0,
    FACODE_NUMBER = 1,
    FACODE_STRING = 2,
    FACODE_BOOL   = 3
};

struct FACodeValue {
    uint32_t type;

    double number;

    const char* string_data;
    size_t string_size;

    int boolean;
};

typedef int (*FACodeBridgeFunction)(
    const FACodeValue* args,
    size_t arg_count,
    FACodeValue* result,
    char* error,
    size_t error_capacity
);

typedef int (*FACodeRegisterFunction)(
    void* host_context,
    const char* name,
    FACodeBridgeFunction function
);

struct FACodeHostAPI {
    uint32_t abi_version;
    size_t struct_size;

    void* host_context;

    FACodeRegisterFunction register_function;
};

typedef int (*FACodeBridgeInit)(
    const FACodeHostAPI* api
);
