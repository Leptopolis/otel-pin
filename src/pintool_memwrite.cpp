#include "pin.H"
#include <string>
#include <unordered_map>

// Подключаем наши обертки
#include "log/otel_logger.h"
#include "span/otel_span_manager.h"

struct PendingWrite {
    ADDRINT address;
    UINT32  size;
    std::string function_name;
};

static std::unordered_map<THREADID, PendingWrite> pending_writes;
static PIN_LOCK write_lock;

// ---------- Фаза 1: перед записью в память ----------
VOID PIN_FAST_ANALYSIS_CALL BeforeMemWrite(THREADID tid,
                                           ADDRINT inst_addr,
                                           ADDRINT write_addr,
                                           UINT32  write_size)
{
    PIN_GetLock(&write_lock, tid + 1);

    // Получаем имя функции по адресу инструкции
    RTN rtn = RTN_FindByAddress(inst_addr);
    std::string func = RTN_Valid(rtn) ? RTN_Name(rtn) : "<unknown>";

    pending_writes[tid] = { write_addr, write_size, func };

    PIN_ReleaseLock(&write_lock);
}

// ---------- Фаза 2: после записи (читаем значение) ----------
VOID PIN_FAST_ANALYSIS_CALL AfterMemWrite(THREADID tid)
{
    PIN_GetLock(&write_lock, tid + 1);

    auto it = pending_writes.find(tid);
    if (it != pending_writes.end()) {
        PendingWrite pw = it->second;
        pending_writes.erase(it);

        UINT64 value = 0;
        if (pw.size <= sizeof(value)) {
            // Читаем актуальное значение из памяти процесса
            PIN_SafeCopy(&value, reinterpret_cast<VOID*>(pw.address), pw.size);
        }

        PIN_ReleaseLock(&write_lock);

        // 1. Отправляем лог в OpenTelemetry
        EmitMemoryWriteLog(pw.function_name, pw.address, value, pw.size, tid);

        // 2. Создаем спан или добавляем событие в существующий
        RecordMemoryWriteAsSpanEvent(pw.function_name, pw.address, value, pw.size, tid);
    } else {
        PIN_ReleaseLock(&write_lock);
    }
}

// ---------- Инструментирование инструкций ----------
VOID Instruction(INS ins, VOID*)
{
    UINT32 mem_ops = INS_MemoryOperandCount(ins);
    for (UINT32 op = 0; op < mem_ops; ++op) {
        if (INS_MemoryOperandIsWritten(ins, op)) {
            // 1) Перед записью: сохранить адрес и определить функцию
            INS_InsertPredicatedCall(
                ins, IPOINT_BEFORE, (AFUNPTR)BeforeMemWrite,
                IARG_FAST_ANALYSIS_CALL,
                IARG_THREAD_ID,
                IARG_INST_PTR,
                IARG_MEMORYOP_EA, op,
                IARG_MEMORYOP_SIZE, op,
                IARG_END);

            // 2) После записи: прочитать значение
            if (INS_HasFallThrough(ins)) {
                INS_InsertPredicatedCall(
                    ins, IPOINT_AFTER, (AFUNPTR)AfterMemWrite,
                    IARG_FAST_ANALYSIS_CALL,
                    IARG_THREAD_ID,
                    IARG_END);
            }
        }
    }
}

// ---------- Завершение потока ----------
VOID ThreadFini(THREADID tid, const CONTEXT*, INT32, VOID*)
{
    // Закрываем все активные спаны этого потока
    FinalizeThreadSpans(tid);
}

// ---------- Точка входа ----------
int main(int argc, char* argv[])
{
    PIN_InitLock(&write_lock);
    PIN_Init(argc, argv);
    PIN_InitSymbols(); // Обязательно для RTN_Name

    // Инициализация OpenTelemetry
    InitOtelLogger();
    InitOtelTracer();

    INS_AddInstrumentFunction(Instruction, nullptr);
    PIN_AddThreadFiniFunction(ThreadFini, nullptr);
    
    // Завершение работы: сброс данных в OTel
    PIN_AddFiniFunction([](INT32, VOID*) { 
        ShutdownOtelTracer();
        ShutdownOtelLogger(); 
    }, nullptr);

    PIN_StartProgram();
    return 0;
}