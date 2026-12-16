cmake_minimum_required(VERSION 3.16)
project(PIN-OTEL CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ==============================================================================
# ЦЕЛЬ: Helper (Чтение пакетов, DWARF через libdw, отправка JSON через libcurl)
# ==============================================================================
add_executable(otel_helper src/otel_helper.cpp)

target_include_directories(otel_helper PRIVATE src)

# Линкуем только системные библиотеки (никакого OpenTelemetry)
target_link_libraries(otel_helper PRIVATE
    dw          # libdw (elfutils) для разбора DWARF
    elf         # libelf (зависимость libdw)
    curl        # libcurl для HTTP POST JSON в Django
    pthread
    dl
)