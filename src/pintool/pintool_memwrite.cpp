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
    if (!g_output_file) {
        fprintf(stderr, "[Pintool] ERROR: cannot open output file %s\n", PACKET_FILE);
    } else {
        fprintf(stderr, "[Pintool] Output file opened: %s\n", PACKET_FILE);
        fflush(stderr);
    }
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
    if (pw.is_valid) {
        pw.is_valid = false;
        PIN_ReleaseLock(&write_lock);

        // --- ФИЛЬТР ---
        // Отсекаем системные функции (_start), PLT-заглушки (.plt, @plt) 
        // и функции стандартной библиотеки C++ (std::chrono и др.)
        if (pw.function_name[0] == '_' || 
            pw.function_name[0] == '.' || 
            strstr(pw.function_name, "@plt") != nullptr ||
            strstr(pw.function_name, "std::") != nullptr) {
            return;
        }

        UINT64 value = 0;
        if (pw.size <= sizeof(value)) {
            PIN_SafeCopy(&value, reinterpret_cast<VOID*>(pw.address), pw.size);
        }

        fprintf(stderr, "[Pintool] Write: func=%s addr=0x%lx val=0x%llx size=%u\n",
                pw.function_name, (unsigned long)pw.address, 
                (unsigned long long)value, pw.size);
        fflush(stderr);

        MemWritePacket packet;
        strncpy(packet.function_name, pw.function_name, MAX_FUNC_NAME - 1);
        packet.function_name[MAX_FUNC_NAME - 1] = '\0';
        packet.address = pw.address;
        packet.value = value;
        packet.size = pw.size;
        packet.thread_id = tid;

        SendPacketToFile(packet);
    } else {
        PIN_ReleaseLock(&write_lock);
    }
}

VOID Instruction(INS ins, VOID*) {
    ADDRINT addr = INS_Address(ins);
    IMG img = IMG_FindByAddress(addr);
    
    // Инструментируем ТОЛЬКО основную программу
    if (!IMG_Valid(img) || !IMG_IsMainExecutable(img)) {
        return;
    }

    RTN rtn = RTN_FindByAddress(addr);
    const char* func_name;
    if (RTN_Valid(rtn)) {
        ADDRINT rtn_addr = RTN_Address(rtn);
        auto it = g_rtn_name_cache.find(rtn_addr);
        if (it != g_rtn_name_cache.end()) {
            func_name = it->second;
        } else {
            std::string raw_name = RTN_Name(rtn);
            std::string undecorated = PIN_UndecorateSymbolName(raw_name, UNDECORATION_NAME_ONLY);
            
            if (!undecorated.empty()) {
                func_name = strdup(undecorated.c_str());
            } else {
                func_name = strdup(raw_name.c_str());
            }
            g_rtn_name_cache[rtn_addr] = func_name;
        }
    } else {
        func_name = "<unknown>";
    }

    UINT32 mem_ops = INS_MemoryOperandCount(ins);
    for (UINT32 op = 0; op < mem_ops; ++op) {
        if (INS_MemoryOperandIsWritten(ins, op)) {
            INS_InsertPredicatedCall(ins, IPOINT_BEFORE, (AFUNPTR)BeforeMemWrite,
                IARG_FAST_ANALYSIS_CALL, 
                IARG_THREAD_ID,
                IARG_PTR, func_name,
                IARG_MEMORYOP_EA, op, 
                IARG_MEMORYOP_SIZE, op, 
                IARG_END);
            if (INS_HasFallThrough(ins)) {
                INS_InsertPredicatedCall(ins, IPOINT_AFTER, (AFUNPTR)AfterMemWrite,
                    IARG_FAST_ANALYSIS_CALL, IARG_THREAD_ID, IARG_END);
            }
        }
    }
}

int main(int argc, char* argv[]) {
    for (int i = 0; i < MAX_THREADS; ++i) {
        pending_writes[i].is_valid = false;
    }
    
    PIN_InitLock(&write_lock);
    PIN_Init(argc, argv);
    PIN_InitSymbols();
    
    InitFileOutput();

    INS_AddInstrumentFunction(Instruction, nullptr);
    
    PIN_AddFiniFunction([](INT32, VOID*) { 
        if (g_output_file) {
            fclose(g_output_file);
            g_output_file = nullptr;
        }
    }, nullptr);

    PIN_StartProgram();
    return 0;
}