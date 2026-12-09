#include <iostream>

// volatile гарантирует, что компилятор НЕ удалит запись в память
volatile int global_cookie = 0;
volatile int my_array[10] = {0};

int main() {
    std::cout << "Start test_app" << std::endl;
    
    // Явные записи в память
    global_cookie = 12345;
    my_array[3] = 777;
    
    std::cout << "End test_app" << std::endl;
    return 0;
}