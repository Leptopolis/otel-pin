#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>
#include <memory>
#include <cstdio>
#include <unistd.h>
#include <csignal>
#include <chrono>
#include <fcntl.h>
#include <cstdint>

// Подключаем libdw для работы с DWARF
#include <elfutils/libdw.h>
#include <dwarf.h>

#include "shared_struct.h"

// Заголовки OpenTelemetry
#include "opentelemetry/trace/provider.h"
#include "opentelemetry/trace/tracer.h"
#include "opentelemetry/trace/span.h"
#include "opentelemetry/sdk/trace/tracer_provider_factory.h"
#include "opentelemetry/sdk/trace/batch_span_processor_factory.h"
#include "opentelemetry/exporters/otlp/otlp_http_exporter_factory.h"

#include "opentelemetry/logs/provider.h"
#include "opentelemetry/logs/logger.h"
#include "opentelemetry/sdk/logs/logger_provider_factory.h"
#include "opentelemetry/sdk/logs/batch_log_record_processor_factory.h"
#include "opentelemetry/exporters/otlp/otlp_http_log_record_exporter_factory.h"

namespace trace_api = opentelemetry::trace;
namespace sdk_trace = opentelemetry::sdk::trace;
namespace logs_api  = opentelemetry::logs;
namespace sdk_logs  = opentelemetry::sdk::logs;
namespace otlp      = opentelemetry::exporter::otlp;

struct SpanInfo {
    opentelemetry::nostd::shared_ptr<trace_api::Span> span;
    std::chrono::steady_clock::time_point last_update;
};

// --- ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ ДЛЯ DWARF ---
struct ArrayInfo {
    uintptr_t base_addr;
    size_t total_size;
    size_t element_size;
    std::string name;
};
static std::unordered_map<uintptr_t, std::string> g_var_names;
static std::vector<ArrayInfo> g_arrays;

static std::shared_ptr<sdk_trace::TracerProvider> g_sdk_tracer_provider;
static opentelemetry::nostd::shared_ptr<trace_api::Tracer> g_tracer;
static std::unordered_map<std::string, SpanInfo> g_active_spans;

static std::shared_ptr<sdk_logs::LoggerProvider> g_sdk_logger_provider;
static opentelemetry::nostd::shared_ptr<logs_api::Logger> g_logger;

static volatile sig_atomic_t g_should_stop = 0;
static const int SPAN_IDLE_TIMEOUT_SEC = 2;

// --- ЛОГИКА DWARF ---
size_t GetTypeSize(Dwarf_Die *type_die) {
    Dwarf_Word size;
    // dwarf_aggregate_size идеально подходит для массивов и структур
    if (dwarf_aggregate_size(type_die, &size) == 0) {
        return static_cast<size_t>(size);
    }
    int bsize = dwarf_bytesize(type_die);
    return (bsize > 0) ? static_cast<size_t>(bsize) : 0;
}

Dwarf_Die UnwrapType(Dwarf_Die die) {
    while (true) {
        int tag = dwarf_tag(&die);
        if (tag == DW_TAG_volatile_type || tag == DW_TAG_const_type) {
            Dwarf_Attribute attr;
            if (dwarf_attr(&die, DW_AT_type, &attr) != NULL) {
                Dwarf_Die inner;
                if (dwarf_formref_die(&attr, &inner) != NULL) {
                    die = inner;
                    continue;
                }
            }
        }
        break;
    }
    return die;
}

void DumpDie(Dwarf_Die *die) {
    Dwarf_Die child;
    if (dwarf_tag(die) == DW_TAG_variable) {
        const char* name = dwarf_diename(die);
        if (name) {
            Dwarf_Attribute attr;
            if (dwarf_attr(die, DW_AT_location, &attr) != NULL) {
                Dwarf_Op *expr;
                size_t expr_len;
                if (dwarf_getlocation(&attr, &expr, &expr_len) == 0) {
                    if (expr_len > 0 && expr[0].atom == DW_OP_addr) {
                        uintptr_t addr = expr[0].number;
                        
                        Dwarf_Attribute type_attr;
                        if (dwarf_attr(die, DW_AT_type, &type_attr) != NULL) {
                            Dwarf_Die type_die;
                            if (dwarf_formref_die(&type_attr, &type_die) != NULL) {
                                
                                type_die = UnwrapType(type_die); // Разворачиваем volatile/const
                                
                                if (dwarf_tag(&type_die) == DW_TAG_array_type) {
                                    // dwarf_aggregate_size сам посчитает общий размер (например, 40 байт для int[10])
                                    size_t total_size = GetTypeSize(&type_die); 
                                    
                                    Dwarf_Attribute elem_type_attr;
                                    size_t elem_size = 1;
                                    if (dwarf_attr(&type_die, DW_AT_type, &elem_type_attr) != NULL) {
                                        Dwarf_Die elem_die;
                                        if (dwarf_formref_die(&elem_type_attr, &elem_die) != NULL) {
                                            elem_die = UnwrapType(elem_die); // Разворачиваем volatile у элемента (int)
                                            elem_size = GetTypeSize(&elem_die);
                                        }
                                    }

                                    if (total_size > 0 && elem_size > 0) {
                                        std::cout << "[DWARF] Найден массив: " << name 
                                                  << " | Base: 0x" << std::hex << addr << std::dec
                                                  << " | Total: " << total_size << " | Elem: " << elem_size << std::endl;
                                        g_arrays.push_back({addr, total_size, elem_size, std::string(name)});
                                    }
                                } else {
                                    g_var_names[addr] = std::string(name);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    if (dwarf_child(die, &child) == 0) {
        do { DumpDie(&child); } while (dwarf_siblingof(&child, &child) == 0);
    }
}

void InitDwarfSymbols(const char* filename) {
    int fd = open(filename, O_RDONLY);
    if (fd < 0) return;
    Dwarf *dbg = dwarf_begin(fd, DWARF_C_READ);
    if (dbg == NULL) { close(fd); return; }
    
    Dwarf_Off offset = 0, next_offset;
    size_t header_size;
    while (dwarf_nextcu(dbg, offset, &next_offset, &header_size, NULL, NULL, NULL) == 0) {
        Dwarf_Die cudie;
        if (dwarf_offdie(dbg, offset + header_size, &cudie) != NULL) {
            DumpDie(&cudie);
        }
        offset = next_offset;
    }
    dwarf_end(dbg);
    close(fd);
    std::cout << "[Helper] Итого: " << g_var_names.size() << " переменных, " << g_arrays.size() << " массивов." << std::endl;
}

std::string ResolveSymbol(uintptr_t addr) {
    auto var_it = g_var_names.find(addr);
    if (var_it != g_var_names.end()) return var_it->second;
    
    for (const auto& arr : g_arrays) {
        if (addr >= arr.base_addr && addr < arr.base_addr + arr.total_size) {
            size_t index = (addr - arr.base_addr) / arr.element_size;
            return arr.name + "[" + std::to_string(index) + "]";
        }
    }
    
    char buf[32];
    snprintf(buf, sizeof(buf), "<mem @ 0x%lx>", addr);
    return std::string(buf);
}

void SignalHandler(int) { g_should_stop = 1; }

void InitOtel() {
    otlp::OtlpHttpExporterOptions trace_exporter_opts;
    trace_exporter_opts.url = "http://127.0.0.1:8000/v1/traces";
    trace_exporter_opts.content_type = otlp::HttpRequestContentType::kJson;
    auto trace_exporter = otlp::OtlpHttpExporterFactory::Create(trace_exporter_opts);
    
    sdk_trace::BatchSpanProcessorOptions trace_batch_opts;
    trace_batch_opts.schedule_delay_millis = std::chrono::milliseconds(200);
    auto trace_processor = sdk_trace::BatchSpanProcessorFactory::Create(std::move(trace_exporter), trace_batch_opts);

    std::unique_ptr<sdk_trace::TracerProvider> provider_unique = sdk_trace::TracerProviderFactory::Create(std::move(trace_processor));
    g_sdk_tracer_provider = std::shared_ptr<sdk_trace::TracerProvider>(std::move(provider_unique));
    opentelemetry::nostd::shared_ptr<trace_api::TracerProvider> trace_provider_nostd = 
        opentelemetry::nostd::shared_ptr<trace_api::TracerProvider>(std::shared_ptr<trace_api::TracerProvider>(g_sdk_tracer_provider));
    trace_api::Provider::SetTracerProvider(trace_provider_nostd);
    g_tracer = trace_api::Provider::GetTracerProvider()->GetTracer("pin.helper.tracer", "1.0.0");

    otlp::OtlpHttpLogRecordExporterOptions log_exporter_opts;
    log_exporter_opts.url = "http://127.0.0.1:8000/v1/logs";
    log_exporter_opts.content_type = otlp::HttpRequestContentType::kJson;
    auto log_exporter = otlp::OtlpHttpLogRecordExporterFactory::Create(log_exporter_opts);
    
    sdk_logs::BatchLogRecordProcessorOptions log_batch_opts;
    log_batch_opts.schedule_delay_millis = std::chrono::milliseconds(200);
    auto log_processor = sdk_logs::BatchLogRecordProcessorFactory::Create(std::move(log_exporter), log_batch_opts);
    
    std::unique_ptr<sdk_logs::LoggerProvider> logger_provider_unique = sdk_logs::LoggerProviderFactory::Create(std::move(log_processor));
    g_sdk_logger_provider = std::shared_ptr<sdk_logs::LoggerProvider>(std::move(logger_provider_unique));
    opentelemetry::nostd::shared_ptr<logs_api::LoggerProvider> log_provider_nostd = 
        opentelemetry::nostd::shared_ptr<logs_api::LoggerProvider>(std::shared_ptr<logs_api::LoggerProvider>(g_sdk_logger_provider));
    logs_api::Provider::SetLoggerProvider(log_provider_nostd);
    g_logger = logs_api::Provider::GetLoggerProvider()->GetLogger("pin.helper.logger", "", OPENTELEMETRY_SDK_VERSION);
}

void ProcessPacket(const MemWritePacket& packet) {
    if (!g_tracer || !g_logger) return;
    
    std::string func_name(packet.function_name);
    std::string sym_name = ResolveSymbol(packet.address); 
    
    auto now = std::chrono::steady_clock::now();

    // --- ЛОГИ ---
    auto log_record = g_logger->CreateLogRecord();
    log_record->SetTimestamp(std::chrono::system_clock::now());
    log_record->SetSeverity(logs_api::Severity::kInfo);
    log_record->SetBody("Memory write detected");
    log_record->SetAttribute("memory.function", func_name);
    log_record->SetAttribute("memory.symbol",   sym_name);
    log_record->SetAttribute("memory.address",  static_cast<int64_t>(packet.address));
    log_record->SetAttribute("memory.value",    static_cast<int64_t>(packet.value));
    log_record->SetAttribute("memory.size",     static_cast<int64_t>(packet.size));
    log_record->SetAttribute("thread.id",       static_cast<int64_t>(packet.thread_id));
    g_logger->EmitLogRecord(std::move(log_record));

    // --- СПАНЫ ---
    auto it = g_active_spans.find(func_name);
    if (it == g_active_spans.end()) {
        auto span = g_tracer->StartSpan("memwrite." + func_name, {
            {"memory.function", func_name},
            {"thread.id", static_cast<int64_t>(packet.thread_id)}
        });
        span->AddEvent("memory.write", {
            {"memory.symbol",  sym_name},
            {"memory.address", static_cast<int64_t>(packet.address)},
            {"memory.value",   static_cast<int64_t>(packet.value)},
            {"memory.size",    static_cast<int64_t>(packet.size)}
        });
        g_active_spans.emplace(func_name, SpanInfo{std::move(span), now});
    } else {
        it->second.span->AddEvent("memory.write", {
            {"memory.symbol",  sym_name},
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
            it->second.span->End();
            it = g_active_spans.erase(it);
        } else {
            ++it;
        }
    }
}

void FinalizeAllSpans() {
    for (auto& [name, info] : g_active_spans) {
        if (info.span) info.span->End();
    }
    g_active_spans.clear();

    if (g_sdk_tracer_provider) {
        g_sdk_tracer_provider->ForceFlush(std::chrono::seconds(2));
        g_sdk_tracer_provider->Shutdown();
    }
    if (g_sdk_logger_provider) {
        g_sdk_logger_provider->ForceFlush(std::chrono::seconds(2));
        g_sdk_logger_provider->Shutdown();
    }
}

int main(int argc, char* argv[]) {
    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);

    std::string target_bin = "./test_app";
    if (argc > 1) target_bin = argv[1];
    InitDwarfSymbols(target_bin.c_str());

    InitOtel();
    std::cout << "[Helper] Запущен. Ожидание данных..." << std::endl;

    int fd = open("/tmp/pin_otel_packets.bin", O_RDONLY | O_CREAT, 0644);
    if (fd < 0) {
        std::cerr << "[Helper] Ошибка открытия файла пакетов." << std::endl;
        return 1;
    }

    MemWritePacket packet;
    auto last_check = std::chrono::steady_clock::now();

    while (!g_should_stop) {
        ssize_t n = read(fd, &packet, sizeof(packet));
        if (n == sizeof(packet)) {
            ProcessPacket(packet);
        } else if (n == 0) {
            usleep(10000);
        } else {
            usleep(10000);
        }

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_check).count() >= 1000) {
            last_check = now;
            CloseIdleSpans();
        }
    }

    FinalizeAllSpans();
    close(fd);
    return 0;
}