#include "otel_logger.h"
#include "opentelemetry/logs/provider.h"
#include "opentelemetry/sdk/logs/logger_provider_factory.h"
#include "opentelemetry/sdk/logs/batch_log_record_processor_factory.h"
#include "opentelemetry/exporters/otlp/otlp_http_log_record_exporter_factory.h"

// Заголовочный файл для доступа к методам SDK (ForceFlush/Shutdown)
#include "opentelemetry/sdk/logs/logger_provider.h"

namespace logs_api = opentelemetry::logs;
namespace sdk_logs = opentelemetry::sdk::logs;
namespace otlp     = opentelemetry::exporter::otlp;

// Инициализируем по умолчанию (без = nullptr)
static std::shared_ptr<sdk_logs::LoggerProvider> g_sdk_provider;
static opentelemetry::nostd::shared_ptr<logs_api::Logger> g_logger;

void InitOtelLogger()
{
    otlp::OtlpHttpLogRecordExporterOptions exporter_opts;
    exporter_opts.url = "http://localhost:4318/v1/logs";

    auto exporter = otlp::OtlpHttpLogRecordExporterFactory::Create(exporter_opts);

    sdk_logs::BatchLogRecordProcessorOptions batch_opts;
    batch_opts.max_queue_size        = 4096;
    batch_opts.schedule_delay_millis = std::chrono::milliseconds(500);
    batch_opts.max_export_batch_size = 512;

    auto processor = sdk_logs::BatchLogRecordProcessorFactory::Create(
        std::move(exporter), batch_opts);

    std::unique_ptr<sdk_logs::LoggerProvider> provider_unique =
        sdk_logs::LoggerProviderFactory::Create(std::move(processor));

    g_sdk_provider = std::shared_ptr<sdk_logs::LoggerProvider>(std::move(provider_unique));

    opentelemetry::nostd::shared_ptr<logs_api::LoggerProvider> provider_nostd =
        opentelemetry::nostd::shared_ptr<logs_api::LoggerProvider>(
            std::shared_ptr<logs_api::LoggerProvider>(g_sdk_provider));

    logs_api::Provider::SetLoggerProvider(provider_nostd);

    g_logger = logs_api::Provider::GetLoggerProvider()->GetLogger(
        "pin.memory.write", "", OPENTELEMETRY_SDK_VERSION);
}

void EmitMemoryWriteLog(const std::string& function_name,
                        uintptr_t address,
                        uint64_t value,
                        uint32_t size,
                        uint32_t thread_id)
{
    if (!g_logger) return;

    auto record = g_logger->CreateLogRecord();
    record->SetSeverity(logs_api::Severity::kInfo);
    record->SetBody("Memory write detected");

    record->SetAttribute("memory.function", function_name);
    record->SetAttribute("memory.address",  static_cast<int64_t>(address));
    record->SetAttribute("memory.value",    static_cast<int64_t>(value));
    record->SetAttribute("memory.size",     static_cast<int64_t>(size));
    record->SetAttribute("thread.id",       static_cast<int64_t>(thread_id));

    g_logger->EmitLogRecord(std::move(record));
}

void ShutdownOtelLogger()
{
    if (g_sdk_provider) {
        g_sdk_provider->ForceFlush(std::chrono::seconds(5));
        g_sdk_provider->Shutdown();
        g_sdk_provider.reset();
    }
    // Вместо .reset() присваиваем пустой shared_ptr
    g_logger = opentelemetry::nostd::shared_ptr<logs_api::Logger>();
}