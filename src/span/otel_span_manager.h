
#pragma once
#include <cstdint>
#include <string>
#include <memory>
#include <unordered_map>
#include "opentelemetry/trace/span.h"

// Инициализация tracer'а (один раз при старте pintool)
void InitOtelTracer();

// Основная точка входа: вызывается из PIN при каждой записи в память.
// Если для функции ещё нет активного спана в этом потоке — создаёт его
// и добавляет первое событие. Иначе — добавляет событие в существующий спан.
void RecordMemoryWriteAsSpanEvent(const std::string& function_name,
                                  uintptr_t address,
                                  uint64_t value,
                                  uint32_t size,
                                  uint32_t thread_id);

// Завершение всех активных спанов для потока (вызывать при thread fini)
void FinalizeThreadSpans(uint32_t thread_id);

// Глобальное завершение (flush + shutdown)
void ShutdownOtelTracer();