#pragma once
#include <cstdint>

#define MAX_FUNC_NAME 256

// Структура пакета, передаваемого по UDP
struct MemWritePacket {
    char function_name[MAX_FUNC_NAME];
    uintptr_t address;
    uint64_t value;
    uint32_t size;
    uint32_t thread_id;
};