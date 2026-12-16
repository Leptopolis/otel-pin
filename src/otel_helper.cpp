#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <csignal>
#include <chrono>
#include <fcntl.h>
#include <cstdint>
#include <sys/stat.h>

// libdw для DWARF
#include <elfutils/libdw.h>
#include <dwarf.h>

// libcurl для HTTP
#include <curl/curl.h>

#include "shared_struct.h"

// --- ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ ---
struct ArrayInfo {
    uintptr_t base_addr;
    size_t total_size;
    size_t element_size;
    std::string name;
};
static std::unordered_map<uintptr_t, std::string> g_var_names;
static std::vector<ArrayInfo> g_arrays;

struct EventData {
    std::string symbol;
    uint64_t address;
    uint64_t value;
    uint32_t size;
    double time_sec;
};

struct ActiveSpan {
    std::string span_id;
    std::string function;
    double start_time;
    double end_time;
    uint32_t thread_id;
    std::vector<EventData> events;
    std::chrono::steady_clock::time_point last_update;
};

struct LogItem {
    double time_sec;
    std::string function;
    std::string symbol;
    uint64_t address;
    uint64_t value;
    uint32_t size;
    uint32_t thread_id;
};

static std::unordered_map<std::string, ActiveSpan> g_active_spans;
static std::vector<LogItem> g_log_buffer;
static std::chrono::steady_clock::time_point g_last_log_flush;

static uint64_t g_span_counter = 1;
static volatile sig_atomic_t g_should_stop = 0;
static const int SPAN_IDLE_TIMEOUT_SEC = 2;

void SignalHandler(int) { g_should_stop = 1; }

// --- ВСПОМОГАТЕЛЬНЫЕ ФУНКЦИИ ---
double NowEpochSec() {
    using namespace std::chrono;
    return duration_cast<duration<double>>(system_clock::now().time_since_epoch()).count();
}

std::string JsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out;
}

size_t CurlWriteCallback(void*, size_t size, size_t nmemb, void*) {
    return size * nmemb;
}

void PostJson(const std::string& url, const std::string& json) {
    CURL* curl = curl_easy_init();
    if (!curl) return;

    struct curl_slist* headers = nullptr;
    headers = curl_slist_append(headers, "Content-Type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, CurlWriteCallback);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 2L);

    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        std::cerr << "[Helper] HTTP error (" << url << "): " << curl_easy_strerror(res) << std::endl;
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
}

// --- DWARF (libdw) ---
size_t GetTypeSize(Dwarf_Die *type_die) {
    Dwarf_Word size;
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
            if (dwarf_attr(&die, DW_AT_type, &attr) != nullptr) {
                Dwarf_Die inner;
                if (dwarf_formref_die(&attr, &inner) != nullptr) {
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
            if (dwarf_attr(die, DW_AT_location, &attr) != nullptr) {
                Dwarf_Op *expr;
                size_t expr_len;
                if (dwarf_getlocation(&attr, &expr, &expr_len) == 0) {
                    if (expr_len > 0 && expr[0].atom == DW_OP_addr) {
                        uintptr_t addr = expr[0].number;

                        Dwarf_Attribute type_attr;
                        if (dwarf_attr(die, DW_AT_type, &type_attr) != nullptr) {
                            Dwarf_Die type_die;
                            if (dwarf_formref_die(&type_attr, &type_die) != nullptr) {
                                type_die = UnwrapType(type_die);

                                if (dwarf_tag(&type_die) == DW_TAG_array_type) {
                                    size_t total_size = GetTypeSize(&type_die);
                                    Dwarf_Attribute elem_type_attr;
                                    size_t elem_size = 1;
                                    if (dwarf_attr(&type_die, DW_AT_type, &elem_type_attr) != nullptr) {
                                        Dwarf_Die elem_die;
                                        if (dwarf_formref_die(&elem_type_attr, &elem_die) != nullptr) {
                                            elem_die = UnwrapType(elem_die);
                                            elem_size = GetTypeSize(&elem_die);
                                        }
                                    }
                                    if (total_size > 0 && elem_size > 0) {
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
    if (fd < 0) {
        std::cerr << "[Helper] WARNING: не удалось открыть " << filename << " для DWARF." << std::endl;
        return;
    }
    Dwarf *dbg = dwarf_begin(fd, DWARF_C_READ);
    if (dbg == nullptr) { close(fd); return; }

    Dwarf_Off offset = 0, next_offset;
    size_t header_size;
    while (dwarf_nextcu(dbg, offset, &next_offset, &header_size, nullptr, nullptr, nullptr) == 0) {
        Dwarf_Die cudie;
        if (dwarf_offdie(dbg, offset + header_size, &cudie) != nullptr) {
            DumpDie(&cudie);
        }
        offset = next_offset;
    }
    dwarf_end(dbg);
    close(fd);
    std::cout << "[Helper] DWARF: загружено " << g_var_names.size()
              << " переменных и " << g_arrays.size() << " массивов." << std::endl;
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

    char buf[48];
    snprintf(buf, sizeof(buf), "<mem @ 0x%lx>", static_cast<unsigned long>(addr));
    return std::string(buf);
}

// --- ОТПРАВКА ДАННЫХ В DJANGO ---
void SendSpan(const ActiveSpan& span) {
    std::string json = "{";
    json += "\"span_id\":\"" + JsonEscape(span.span_id) + "\",";
    json += "\"function\":\"" + JsonEscape(span.function) + "\",";
    json += "\"thread_id\":" + std::to_string(span.thread_id) + ",";
    json += "\"start_time\":" + std::to_string(span.start_time) + ",";
    json += "\"end_time\":" + std::to_string(span.end_time) + ",";
    json += "\"events\":[";

    for (size_t i = 0; i < span.events.size(); ++i) {
        const auto& ev = span.events[i];
        if (i > 0) json += ",";
        json += "{";
        json += "\"symbol\":\"" + JsonEscape(ev.symbol) + "\",";
        json += "\"address\":" + std::to_string(ev.address) + ",";
        json += "\"value\":" + std::to_string(ev.value) + ",";
        json += "\"size\":" + std::to_string(ev.size) + ",";
        json += "\"time\":" + std::to_string(ev.time_sec);
        json += "}";
    }
    json += "]}";

    PostJson("http://127.0.0.1:8000/api/ingest/span/", json);
}

void FlushLogs() {
    if (g_log_buffer.empty()) return;

    std::string json = "{\"logs\":[";
    for (size_t i = 0; i < g_log_buffer.size(); ++i) {
        const auto& l = g_log_buffer[i];
        if (i > 0) json += ",";
        json += "{";
        json += "\"time\":" + std::to_string(l.time_sec) + ",";
        json += "\"function\":\"" + JsonEscape(l.function) + "\",";
        json += "\"symbol\":\"" + JsonEscape(l.symbol) + "\",";
        json += "\"address\":" + std::to_string(l.address) + ",";
        json += "\"value\":" + std::to_string(l.value) + ",";
        json += "\"size\":" + std::to_string(l.size) + ",";
        json += "\"thread_id\":" + std::to_string(l.thread_id);
        json += "}";
    }
    json += "]}";

    PostJson("http://127.0.0.1:8000/api/ingest/logs/", json);
    g_log_buffer.clear();
}

void ProcessPacket(const MemWritePacket& packet) {
    double now = NowEpochSec();
    std::string func_name(packet.function_name);
    std::string sym_name = ResolveSymbol(packet.address);

    auto steady_now = std::chrono::steady_clock::now();

    // 1. Спан
    auto it = g_active_spans.find(func_name);
    if (it == g_active_spans.end()) {
        ActiveSpan sp;
        sp.span_id = std::to_string(now) + "_" + std::to_string(g_span_counter++);
        sp.function = func_name;
        sp.start_time = now;
        sp.end_time = now;
        sp.thread_id = packet.thread_id;
        sp.last_update = steady_now;
        sp.events.push_back({sym_name, packet.address, packet.value, packet.size, now});
        g_active_spans.emplace(func_name, std::move(sp));
    } else {
        it->second.end_time = now;
        it->second.last_update = steady_now;
        it->second.events.push_back({sym_name, packet.address, packet.value, packet.size, now});
    }

    // 2. Лог
    g_log_buffer.push_back({
        now, func_name, sym_name,
        packet.address, packet.value, packet.size, packet.thread_id
    });
}

void CloseIdleSpans() {
    auto now = std::chrono::steady_clock::now();
    for (auto it = g_active_spans.begin(); it != g_active_spans.end(); ) {
        auto idle_sec = std::chrono::duration_cast<std::chrono::seconds>(now - it->second.last_update).count();
        if (idle_sec >= SPAN_IDLE_TIMEOUT_SEC) {
            std::cout << "[Helper] Закрываем спан: " << it->first
                      << " (событий: " << it->second.events.size() << ")" << std::endl;
            SendSpan(it->second);
            it = g_active_spans.erase(it);
        } else {
            ++it;
        }
    }
}

void FinalizeAll() {
    std::cout << "[Helper] Завершение работы, отправка оставшихся данных..." << std::endl;
    for (auto& [name, sp] : g_active_spans) {
        SendSpan(sp);
    }
    g_active_spans.clear();
    FlushLogs();
    curl_global_cleanup();
}

int main(int argc, char* argv[]) {
    std::signal(SIGINT, SignalHandler);
    std::signal(SIGTERM, SignalHandler);

    curl_global_init(CURL_GLOBAL_DEFAULT);

    std::string target_bin = "./test_app";
    if (argc > 1) target_bin = argv[1];
    InitDwarfSymbols(target_bin.c_str());

    std::cout << "[Helper] Запущен (без OpenTelemetry). Отправка JSON в Django..." << std::endl;

    int fd = open("/tmp/pin_otel_packets.bin", O_RDONLY | O_CREAT, 0644);
    if (fd < 0) {
        std::cerr << "[Helper] Ошибка открытия файла пакетов." << std::endl;
        return 1;
    }

    MemWritePacket packet;
    auto last_check = std::chrono::steady_clock::now();
    g_last_log_flush = last_check;

    while (!g_should_stop) {
        struct stat st;
        if (fstat(fd, &st) == 0) {
            off_t cur = lseek(fd, 0, SEEK_CUR);
            if (cur > st.st_size) {
                // Файл был перезаписан новым запуском Pintool
                lseek(fd, 0, SEEK_SET);
            }
        }

        ssize_t n = read(fd, &packet, sizeof(packet));
        if (n == sizeof(packet)) {
            ProcessPacket(packet);
        } else {
            usleep(10000);
        }

        auto now = std::chrono::steady_clock::now();
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - last_check).count() >= 1000) {
            last_check = now;
            CloseIdleSpans();
        }
        if (std::chrono::duration_cast<std::chrono::milliseconds>(now - g_last_log_flush).count() >= 500) {
            g_last_log_flush = now;
            FlushLogs();
        }
    }

    FinalizeAll();
    close(fd);
    return 0;
}