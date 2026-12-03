// otel_span_manager.cpp
#include "otel_span_manager.h"

#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/tracer.h"
#include "opentelemetry/trace/span.h"
#include "opentelemetry/common/attribute_value.h"

namespace trace_api = opentelemetry::trace;
namespace common    = opentelemetry::common;

// Tracer — глобальный, создаётся один раз
static std::shared_ptr<trace_api::Tracer> g_tracer;

// Thread-local хранилище активных спанов: имя_функции -> shared_ptr<Span>
static thread_local std::unordered_map<std::string, std::shared_ptr<trace_api::Span>>
    t_active_spans;

void InitOtelTracer()
{
    auto provider = trace_api::Provider::GetTracerProvider();
    g_tracer = provider->GetTracer("pin.memory.write.tracer", "1.0.0");
}

void RecordMemoryWriteAsSpanEvent(const std::string& function_name,
                                  uintptr_t address,
                                  uint64_t value,
                                  uint32_t size,
                                  uint32_t thread_id)
{
    if (!g_tracer) return;

    auto it = t_active_spans.find(function_name);
    if (it == t_active_spans.end()) {
        // --- Первое изменение памяти этой функцией в данном потоке ---
        // Создаём спан. В атрибутах можно указать функцию и поток.
        auto span = g_tracer->StartSpan(
            "memwrite." + function_name,
            {
                {"memory.function", function_name},
                {"thread.id",       static_cast<int64_t>(thread_id)}
            });

        // Добавляем начальное событие
        span->AddEvent("memory.write",
            {
                {"memory.address", static_cast<int64_t>(address)},
                {"memory.value",   static_cast<int64_t>(value)},
                {"memory.size",    static_cast<int64_t>(size)}
            });

        // Сохраняем спан как активный для этой функции в этом потоке
        t_active_spans.emplace(function_name, std::move(span));
    } else {
        // --- Функция уже имеет активный спан: добавляем событие ---
        it->second->AddEvent("memory.write",
            {
                {"memory.address", static_cast<int64_t>(address)},
                {"memory.value",   static_cast<int64_t>(value)},
                {"memory.size",    static_cast<int64_t>(size)}
            });
    }
}

void FinalizeThreadSpans(uint32_t thread_id)
{
    // Завершаем все спаны, оставшиеся активными в этом потоке
    for (auto& [func_name, span] : t_active_spans) {
        if (span) {
            span->SetAttribute("thread.id", static_cast<int64_t>(thread_id));
            span->End();
        }
    }
    t_active_spans.clear();
}

void ShutdownOtelTracer()
{
    // Принудительно завершаем спаны текущего потока (на случай, если fini
    // для какого-то потока не был вызван)
    FinalizeThreadSpans(0);

    // Flush и shutdown trace provider'а
    if (auto provider = trace_api::Provider::GetTracerProvider()) {
        // В зависимости от версии SDK может потребоваться
        // dynamic_cast к sdk::trace::TracerProvider для ForceFlush/Shutdown
        // Здесь показан общий подход:
        // provider->ForceFlush(std::chrono::seconds(5));
        // provider->Shutdown();
    }
}