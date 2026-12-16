#include "pin.H"
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

#include "shared_struct.h"

#define MAX_THREADS 4096
#define PACKET_FILE "/tmp/pin_otel_packets.bin"

struct PendingWrite {
    ADDRINT address;
    UINT32  size;
    char    function_name[MAX_FUNC_NAME];
    bool    is_valid;
};

static PendingWrite pending_writes[MAX_THREADS];
static PIN_LOCK write_lock;
static FILE* g_output_file = nullptr;
static std::unordered_map<ADDRINT, const char*> g_rtn_name_cache;

// Безопасное копирование строки без предупреждений -Wstringop-truncation
static void SafeCopyName(char* dst, size_t dst_size, const char* src) {
    if (dst_size == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) len = dst_size - 1;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void InitFileOutput() {
    g_output_file = fopen(PACKET_FILE, "wb");
    if (!g_output_file) {
        fprintf(stderr, "[Pintool] ERROR: cannot open output file\n");
    } else {
        fprintf(stderr, "[Pintool] Output file opened: %s\n", PACKET_FILE);
        fflush(stderr);
    }
}

void SendPacketToFileLocked(const MemWritePacket& packet) {
    if (g_output_file) {
        size_t written = fwrite(&packet, sizeof(packet), 1, g_output_file);
        (void)written;
        fflush(g_output_file);
    }
}

VOID PIN_FAST_ANALYSIS_CALL BeforeMemWrite(THREADID tid, const char* func_name, ADDRINT write_addr, UINT32 write_size) {
    if (tid >= MAX_THREADS) return;

    PIN_GetLock(&write_lock, tid + 1);
    PendingWrite& pw = pending_writes[tid];
    pw.address = write_addr;
    pw.size = write_size;
    pw.is_valid = true;
    SafeCopyName(pw.function_name, MAX_FUNC_NAME, func_name);
    PIN_ReleaseLock(&write_lock);
}

VOID PIN_FAST_ANALYSIS_CALL AfterMemWrite(THREADID tid) {
    if (tid >= MAX_THREADS) return;

    PIN_GetLock(&write_lock, tid + 1);
    PendingWrite& pw = pending_writes[tid];
    if (!pw.is_valid) {
        PIN_ReleaseLock(&write_lock);
        return;
    }
    pw.is_valid = false;

    ADDRINT addr = pw.address;
    UINT32 size = pw.size;
    char func_name[MAX_FUNC_NAME];
    SafeCopyName(func_name, MAX_FUNC_NAME, pw.function_name);
    PIN_ReleaseLock(&write_lock);

    // Фильтр системных функций
    if (func_name[0] == '_' || func_name[0] == '.' ||
        strstr(func_name, "@plt") != nullptr ||
        strstr(func_name, "std::") != nullptr) {
        return;
    }

    UINT64 value = 0;
    if (size <= sizeof(value)) {
        PIN_SafeCopy(&value, reinterpret_cast<VOID*>(addr), size);
    }

    fprintf(stderr, "[Pintool][T%u] Write: func=%s addr=0x%lx val=0x%llx size=%u\n",
            tid, func_name, (unsigned long)addr,
            (unsigned long long)value, size);
    fflush(stderr);

    MemWritePacket packet;
    memset(&packet, 0, sizeof(packet));
    SafeCopyName(packet.function_name, MAX_FUNC_NAME, func_name);
    packet.symbol_name[0] = '\0';
    packet.address = addr;
    packet.value = value;
    packet.size = size;
    packet.thread_id = tid;

    PIN_GetLock(&write_lock, tid + 1);
    SendPacketToFileLocked(packet);
    PIN_ReleaseLock(&write_lock);
}

VOID Instruction(INS ins, VOID*) {
    ADDRINT addr = INS_Address(ins);
    IMG img = IMG_FindByAddress(addr);
    if (!IMG_Valid(img) || !IMG_IsMainExecutable(img)) return;

    RTN rtn = RTN_FindByAddress(addr);
    const char* func_name = "<unknown>";
    if (RTN_Valid(rtn)) {
        ADDRINT rtn_addr = RTN_Address(rtn);
        auto it = g_rtn_name_cache.find(rtn_addr);
        if (it != g_rtn_name_cache.end()) {
            func_name = it->second;
        } else {
            std::string undecorated = PIN_UndecorateSymbolName(RTN_Name(rtn), UNDECORATION_NAME_ONLY);
            func_name = strdup(undecorated.c_str());
            g_rtn_name_cache[rtn_addr] = func_name;
        }
    }

    UINT32 mem_ops = INS_MemoryOperandCount(ins);
    for (UINT32 op = 0; op < mem_ops; ++op) {
        if (INS_MemoryOperandIsWritten(ins, op)) {
            INS_InsertPredicatedCall(ins, IPOINT_BEFORE, (AFUNPTR)BeforeMemWrite,
                IARG_FAST_ANALYSIS_CALL, IARG_THREAD_ID, IARG_PTR, func_name,
                IARG_MEMORYOP_EA, op, IARG_MEMORYOP_SIZE, op, IARG_END);
            if (INS_HasFallThrough(ins)) {
                INS_InsertPredicatedCall(ins, IPOINT_AFTER, (AFUNPTR)AfterMemWrite,
                    IARG_FAST_ANALYSIS_CALL, IARG_THREAD_ID, IARG_END);
            }
        }
    }
}

VOID ThreadStart(THREADID tid, CONTEXT*, INT32, VOID*) {
    if (tid < MAX_THREADS) {
        PIN_GetLock(&write_lock, tid + 1);
        pending_writes[tid].is_valid = false;
        PIN_ReleaseLock(&write_lock);
        fprintf(stderr, "[Pintool] Thread started: tid=%u\n", tid);
        fflush(stderr);
    }
}

VOID ThreadFini(THREADID tid, const CONTEXT*, INT32, VOID*) {
    if (tid < MAX_THREADS) {
        PIN_GetLock(&write_lock, tid + 1);
        pending_writes[tid].is_valid = false;
        PIN_ReleaseLock(&write_lock);
        fprintf(stderr, "[Pintool] Thread finished: tid=%u\n", tid);
        fflush(stderr);
    }
}

int main(int argc, char* argv[]) {
    for (int i = 0; i < MAX_THREADS; ++i) {
        pending_writes[i].is_valid = false;
        pending_writes[i].function_name[0] = '\0';
    }

    PIN_InitLock(&write_lock);
    PIN_Init(argc, argv);
    PIN_InitSymbols();
    InitFileOutput();

    INS_AddInstrumentFunction(Instruction, nullptr);
    PIN_AddThreadStartFunction(ThreadStart, nullptr);
    PIN_AddThreadFiniFunction(ThreadFini, nullptr);
    PIN_AddFiniFunction([](INT32, VOID*) {
        PIN_GetLock(&write_lock, 1);
        if (g_output_file) {
            fclose(g_output_file);
            g_output_file = nullptr;
        }
        PIN_ReleaseLock(&write_lock);
    }, nullptr);

    PIN_StartProgram();
    return 0;
}