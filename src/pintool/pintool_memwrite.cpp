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

void InitFileOutput() {
    g_output_file = fopen(PACKET_FILE, "wb");
    if (!g_output_file) fprintf(stderr, "[Pintool] ERROR: cannot open output file\n");
}

void SendPacketToFile(const MemWritePacket& packet) {
    if (g_output_file) {
        fwrite(&packet, sizeof(packet), 1, g_output_file);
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
    strncpy(pw.function_name, func_name, MAX_FUNC_NAME - 1);
    pw.function_name[MAX_FUNC_NAME - 1] = '\0';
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
    PIN_ReleaseLock(&write_lock);

    if (pw.function_name[0] == '_' || pw.function_name[0] == '.' || 
        strstr(pw.function_name, "@plt") || strstr(pw.function_name, "std::")) {
        return;
    }

    UINT64 value = 0;
    if (pw.size <= sizeof(value)) {
        PIN_SafeCopy(&value, reinterpret_cast<VOID*>(pw.address), pw.size);
    }

    MemWritePacket packet;
    strncpy(packet.function_name, pw.function_name, MAX_FUNC_NAME - 1);
    // Поле symbol_name больше не нужно, оставляем пустым, Helper сам подставит имя
    packet.symbol_name[0] = '\0'; 
    packet.address = pw.address;
    packet.value = value;
    packet.size = pw.size;
    packet.thread_id = tid;

    SendPacketToFile(packet);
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

int main(int argc, char* argv[]) {
    for (int i = 0; i < MAX_THREADS; ++i) pending_writes[i].is_valid = false;
    PIN_InitLock(&write_lock);
    PIN_Init(argc, argv);
    PIN_InitSymbols();
    InitFileOutput();
    INS_AddInstrumentFunction(Instruction, nullptr);
    PIN_AddFiniFunction([](INT32, VOID*) { if (g_output_file) fclose(g_output_file); }, nullptr);
    PIN_StartProgram();
    return 0;
}