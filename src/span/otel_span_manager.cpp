#include "otel_span_manager.h"
#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/tracer.h"
#include "opentelemetry/trace/span.h"
#include "opentelemetry/sdk/trace/tracer_provider_factory.h"
#include "opentelemetry/sdk/trace/batch_span_processor_factory.h"
#include "opentelemetry/exporters/otlp/otlp_http_exporter_factory.h"
// Заголовочный файл для доступа к методам SDK (ForceFlush/Shutdown)
#include "opentelemetry/sdk/trace/tracer_provider.h"
#include <unordered_map>

namespace trace_api = opentelemetry::trace;
namespace sdk_trace = opentelemetry::sdk::trace;
namespace otlp      = opentelemetry::exporter::otlp;

// Инициализируем по умолчанию
static std::shared_ptr<sdk_trace::TracerProvider> g_sdk_tracer_provider;
static opentelemetry::nostd::shared_ptr<trace_api::Tracer> g_tracer;

// В thread_local также используем nostd::shared_ptr
static thread_local std::unordered_map<std::string, opentelemetry::nostd::shared_ptr<trace_api::Span>> t_active_spans;

void InitOtelTracer()
{
    otlp::OtlpHttpExporterOptions exporter_opts;
    exporter_opts.url = "http://localhost:4318/v1/traces";

    auto exporter = otlp::OtlpHttpExporterFactory::Create(exporter_opts);

    sdk_trace::BatchSpanProcessorOptions batch_opts;
    batch_opts.max_queue_size = 2048;
    batch_opts.schedule_delay_millis = std::chrono::milliseconds(500);
    batch_opts.max_export_batch_size = 512;

    auto processor = sdk_trace::BatchSpanProcessorFactory::Create(
        std::move(exporter), batch_opts);

    std::unique_ptr<sdk_trace::TracerProvider> provider_unique = 
        sdk_trace::TracerProviderFactory::Create(std::move(processor));
        
    g_sdk_tracer_provider = std::shared_ptr<sdk_trace::TracerProvider>(std::move(provider_unique));

    opentelemetry::nostd::shared_ptr<trace_api::TracerProvider> provider_nostd = 
        opentelemetry::nostd::shared_ptr<trace_api::TracerProvider>(
            std::shared_ptr<trace_api::TracerProvider>(g_sdk_tracer_provider));

    trace_api::Provider::SetTracerProvider(provider_nostd);

    g_tracer = trace_api::Provider::GetTracerProvider()->GetTracer(
        "pin.memory.write.tracer", "1.0.0");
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
        auto span = g_tracer->StartSpan(
            "memwrite." + function_name,
            {
                {"memory.function", function_name},
                {"thread.id",       static_cast<int64_t>(thread_id)}
            });

        span->AddEvent("memory.write", {
            {"memory.address", static_cast<int64_t>(address)},
            {"memory.value",   static_cast<int64_t>(value)},
            {"memory.size",    static_cast<int64_t>(size)}
        });

        t_active_spans.emplace(function_name, std::move(span));
    } else {
        it->second->AddEvent("memory.write", {
            {"memory.address", static_cast<int64_t>(address)},
            {"memory.value",   static_cast<int64_t>(value)},
            {"memory.size",    static_cast<int64_t>(size)}
        });
    }
}

void FinalizeThreadSpans(uint32_t thread_id)
{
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
    FinalizeThreadSpans(0);
    
    if (g_sdk_tracer_provider) {
        g_sdk_tracer_provider->ForceFlush(std::chrono::seconds(5));
        g_sdk_tracer_provider->Shutdown();
        g_sdk_tracer_provider.reset();
    }
    g_tracer = opentelemetry::nostd::shared_ptr<trace_api::Tracer>();
}