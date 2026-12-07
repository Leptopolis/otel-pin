#include <iostream>
#include <string>
#include <unordered_map>
#include <memory>
#include <cstdio>
#include <unistd.h>
#include <iomanip>
#include <csignal>
#include <chrono>

#include "shared_struct.h"
#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/tracer.h"
#include "opentelemetry/trace/span.h"
#include "opentelemetry/sdk/trace/tracer_provider_factory.h"
#include "opentelemetry/sdk/trace/batch_span_processor_factory.h"
#include "opentelemetry/exporters/otlp/otlp_http_exporter_factory.h"

namespace trace_api = opentelemetry::trace;
namespace sdk_trace = opentelemetry::sdk::trace;
namespace otlp      = opentelemetry::exporter::otlp;

// Структура для хранения спана и времени последнего обновления
struct SpanInfo {
    opentelemetry::nostd::shared_ptr<trace_api::Span> span;
    std::chrono::steady_clock::time_point last_update;
};

static std::shared_ptr<sdk_trace::TracerProvider> g_sdk_provider;
static opentelemetry::nostd::shared_ptr<trace_api::Tracer> g_tracer;
static std::unordered_map<std::string, SpanInfo> g_active_spans;

static volatile sig_atomic_t g_should_stop = 0;

// Таймаут: если функция не писала в память столько секунд — закрываем спан
static const int SPAN_IDLE_TIMEOUT_SEC = 2;

void SignalHandler(int) {
    g_should_stop = 1;
}

void InitOtel() {
    otlp::OtlpHttpExporterOptions exporter_opts;
    
    // 1. Отправляем напрямую в Django (минуя Docker Collector)
    exporter_opts.url = "http://127.0.0.1:8000/v1/traces";
    
    // 2. Принудительно включаем JSON вместо Protobuf
    exporter_opts.content_type = otlp::HttpRequestContentType::kJson;

    auto exporter = otlp::OtlpHttpExporterFactory::Create(exporter_opts);
    
    sdk_trace::BatchSpanProcessorOptions batch_opts;
    batch_opts.schedule_delay_millis = std::chrono::milliseconds(200); // Быстрая отправка
    auto processor = sdk_trace::BatchSpanProcessorFactory::Create(std::move(exporter), batch_opts);

    std::unique_ptr<sdk_trace::TracerProvider> provider_unique = sdk_trace::TracerProviderFactory::Create(std::move(processor));
    g_sdk_provider = std::shared_ptr<sdk_trace::TracerProvider>(std::move(provider_unique));

    opentelemetry::nostd::shared_ptr<trace_api::TracerProvider> provider_nostd = 
        opentelemetry::nostd::shared_ptr<trace_api::TracerProvider>(
            std::shared_ptr<trace_api::TracerProvider>(g_sdk_provider));

    trace_api::Provider::SetTracerProvider(provider_nostd);
    g_tracer = trace_api::Provider::GetTracerProvider()->GetTracer("pin.helper.tracer", "1.0.0");
}

void ProcessPacket(const MemWritePacket& packet) {
    if (!g_tracer) return;

    std::string func_name(packet.function_name);
    auto now = std::chrono::steady_clock::now();

    auto it = g_active_spans.find(func_name);
    if (it == g_active_spans.end()) {
        // Создаём новый спан
        auto span = g_tracer->StartSpan("memwrite." + func_name, {
            {"memory.function", func_name},
            {"thread.id", static_cast<int64_t>(packet.thread_id)}
        });
        span->AddEvent("memory.write", {
            {"memory.address", static_cast<int64_t>(packet.address)},
            {"memory.value",   static_cast<int64_t>(packet.value)},
            {"memory.size",    static_cast<int64_t>(packet.size)}
        });
        g_active_spans.emplace(func_name, SpanInfo{std::move(span), now});
        std::cout << "[Helper] Создан спан: " << func_name << std::endl;
    } else {
        // Добавляем событие в существующий спан
        it->second.span->AddEvent("memory.write", {
            {"memory.address", static_cast<int64_t>(packet.address)},
            {"memory.value",   static_cast<int64_t>(packet.value)},
            {"memory.size",    static_cast<int64_t>(packet.size)}
        });
        it->second.last_update = now;
    }
}

void CloseIdleSpans() {
    auto now = std::chrono::steady_clock::now();
    for (auto it = g_active_spans.begin(); it != g_active_spans.end(); ) {
        auto idle_sec = std::chrono::duration_cast<std::chrono::seconds>(now - it->second.last_update).count();
        if (idle_sec >= SPAN_IDLE_TIMEOUT_SEC) {
            std::cout << "[Helper] Закрываем простаивающий спан: " << it->first 
                      << " (idle " << idle_sec << "s)" << std::endl;
            it->second.span->End();
            it = g_active_spans.erase(it);
        } else {
            ++it;
        }
    }
}

void FinalizeAllSpans() {
    std::cout << "[Helper] Завершение всех оставшихся спанов..." << std::endl;
    for (auto& [name, info] : g_active_spans) {
        if (info.span) {
            info.span->End();
        }
    }
    g_active_spans.clear();

    if (g_sdk_provider) {
        std::cout << "[Helper] Отправка оставшихся данных в Collector..." << std::endl;
        g_sdk_provider->ForceFlush(std::chrono::seconds(5));
        g_sdk_provider->Shutdown();
    }
    std::cout << "[Helper] Готово." << std::endl;
}

int main() {
    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);

    InitOtel();
    std::cout << "[Helper] Запущен. Отправка в http://127.0.0.1:8000/v1/traces (JSON)" << std::endl;
    std::cout << "[Helper] Чтение из /tmp/pin_otel_packets.bin..." << std::endl;

    FILE* fp = fopen("/tmp/pin_otel_packets.bin", "rb");
    if (!fp) {
        fp = fopen("/tmp/pin_otel_packets.bin", "wb");
        fclose(fp);
        fp = fopen("/tmp/pin_otel_packets.bin", "rb");
    }

    MemWritePacket packet;
    auto last_check = std::chrono::steady_clock::now();

    while (!g_should_stop) {
        size_t n = fread(&packet, sizeof(packet), 1, fp);
        if (n == 1) {
            ProcessPacket(packet);
        } else {
            clearerr(fp);
            usleep(10000); // 10 мс
        }

        // Каждую секунду проверяем простаивающие спаны
        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_check).count() >= 1000) {
            last_check = now;
            CloseIdleSpans();
        }
    }

    FinalizeAllSpans();
    fclose(fp);
    return 0;
}