#include <iostream>
#include <thread>
#include <chrono>

// Используем volatile, чтобы компилятор не оптимизировал (не удалил) наши записи в память.
// Если компилятор их удалит, PIN ничего не увидит.
volatile int global_cookie = 0;
volatile char global_buffer[16] = {0};

void function_A() {
    std::cout << "[App] Entering function_A()" << std::endl;
    // Первая запись. PIN должен создать спан "memwrite.function_A" 
    // и добавить туда одно событие memory.write
    global_cookie = 12345; 
    
    // Небольшая задержка, чтобы спаны в UI выглядели реалистично
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

void function_B() {
    std::cout << "[App] Entering function_B()" << std::endl;
    
    // Вторая запись. PIN должен создать НОВЫЙ спан "memwrite.function_B"
    global_cookie = 67890; 
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    
    // Третья запись. PIN должен добавить это как ВТОРОЕ СОБЫТИЕ 
    // в уже существующий спан "memwrite.function_B"
    global_cookie = 11111;
    
    // Запись в массив (демонстрация записи по другому адресу)
    global_buffer[0] = 'A';
    
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

int main() {
    std::cout << "=== Test Application Started ===" << std::endl;
    std::cout << "Address of global_cookie: " << (void*)&global_cookie << std::endl;

    function_A();
    function_B();

    std::cout << "=== Test Application Finished ===" << std::endl;
    std::cout << "Final cookie value: " << global_cookie << std::endl;
    return 0;
}