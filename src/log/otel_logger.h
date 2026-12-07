#pragma once
#include <cstdint>
#include <string>

void InitOtelLogger();
void EmitMemoryWriteLog(const std::string& function_name,
                        uintptr_t address,
                        uint64_t value,
                        uint32_t size,
                        uint32_t thread_id);
void ShutdownOtelLogger();