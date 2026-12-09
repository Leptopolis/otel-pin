#pragma once
#include <cstdint>

#define MAX_FUNC_NAME 256

struct MemWritePacket {
    char function_name[MAX_FUNC_NAME];
    char symbol_name[MAX_FUNC_NAME]; // <-- ДОБАВЛЕНО: имя переменной
    uintptr_t address;
    uint64_t value;
    uint32_t size;
    uint32_t thread_id;
};