#include <iostream>
#include <thread>
#include <vector>
#include <chrono>
#include <atomic>

// Глобальные переменные и массивы
volatile int global_cookie = 0;
volatile int shared_counter = 0;
volatile int session_token = 0;
volatile int my_array[16] = {0};
volatile int worker_array[8] = {0};

void init_session() {
    std::cout << "[T:" << std::this_thread::get_id() << "] init_session" << std::endl;
    session_token = 0x1111;
    global_cookie = 100;
    my_array[0] = 10;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

void update_cookie(int value, int index) {
    global_cookie = value;
    my_array[index] = value * 2;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

void worker_thread(int id) {
    std::cout << "[T:" << std::this_thread::get_id() << "] worker_thread " << id << " started" << std::endl;
    for (int i = 0; i < 5; ++i) {
        shared_counter = shared_counter + 1;
        worker_array[id % 8] = id * 100 + i;
        my_array[id % 16] = id * 1000 + i;
        update_cookie(id * 10 + i, (id + i) % 16);
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    std::cout << "[T:" << std::this_thread::get_id() << "] worker_thread " << id << " finished" << std::endl;
}

void audit_worker() {
    std::cout << "[T:" << std::this_thread::get_id() << "] audit_worker started" << std::endl;
    for (int i = 0; i < 4; ++i) {
        session_token = 0x2222 + i;
        my_array[15] = 9999 + i;
        shared_counter = shared_counter + 5;
        std::this_thread::sleep_for(std::chrono::milliseconds(12));
    }
    std::cout << "[T:" << std::this_thread::get_id() << "] audit_worker finished" << std::endl;
}
int main() {
    std::cout << "=== Complex Multi-Threaded test_app started ===" << std::endl;
    std::cout << "global_cookie addr: 0x" << std::hex << (uintptr_t)&global_cookie << std::dec << std::endl;

    init_session();

    std::vector<std::thread> threads;
    for (int i = 0; i < 3; ++i) {
        threads.emplace_back(worker_thread, i + 1);
    }
    threads.emplace_back(audit_worker);

    for (auto& t : threads) {
        t.join();
    }

    update_cookie(99999, 7);

    std::cout << "Final global_cookie: " << global_cookie << std::endl;
    std::cout << "Final shared_counter: " << shared_counter << std::endl;
    std::cout << "Final session_token: 0x" << std::hex << session_token << std::dec << std::endl;
    return 0;
}