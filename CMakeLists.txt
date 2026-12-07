cmake_minimum_required(VERSION 3.16)
project(PIN-OTEL CXX)

# Настройки стандарта C++
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON) # Обязательно для Pintool (SHARED)

# ------------------------------------------------------------------------------
# 1. Поиск и настройка Intel PIN
# ------------------------------------------------------------------------------
if(NOT DEFINED ENV{PIN_ROOT})
    message(FATAL_ERROR "ОШИБКА: Переменная окружения PIN_ROOT не задана. Укажите путь к Intel PIN.")
endif()
set(PIN_ROOT $ENV{PIN_ROOT})
set(PIN_ARCH "intel64") # Или "ia32", если используете 32-битную архитектуру

# ------------------------------------------------------------------------------
# 2. Поиск зависимостей (OpenTelemetry и CURL)
# ------------------------------------------------------------------------------
# Сначала ищем CURL, так как OTel HTTP экспортер зависит от него
find_package(CURL REQUIRED)

# Создаем псевдоним CURL::libcurl_shared, если его нет (частая проблема с OTel и CURL)
if(NOT TARGET CURL::libcurl_shared)
    if(TARGET CURL::libcurl)
        add_library(CURL::libcurl_shared ALIAS CURL::libcurl)
    else()
        message(FATAL_ERROR "Не удалось найти цель CURL::libcurl для создания псевдонима.")
    endif()
endif()

# Ищем сам OpenTelemetry
find_package(opentelemetry-cpp CONFIG REQUIRED)

# ------------------------------------------------------------------------------
# 3. Сбор исходных файлов
# ------------------------------------------------------------------------------
# Автоматически собираем все .cpp файлы из папки src и подпапок (log, span)
file(GLOB_RECURSE SOURCES "src/*.cpp")

# ------------------------------------------------------------------------------
# 4. Создание цели (динамической библиотеки)
# ------------------------------------------------------------------------------
add_library(pintool_memwrite SHARED ${SOURCES})

# ------------------------------------------------------------------------------
# 5. Настройка Include директорий
# ------------------------------------------------------------------------------
# 5.1. Наши локальные заголовки и стандартные заголовки PIN (используют -I)
target_include_directories(pintool_memwrite PRIVATE
    src
    src/log
    src/span
    ${PIN_ROOT}/source/include/pin
    ${PIN_ROOT}/source/include/pin/gen
    ${PIN_ROOT}/extras/components/include
    ${PIN_ROOT}/extras/xed-${PIN_ARCH}/include
    ${PIN_ROOT}/extras/xed-${PIN_ARCH}/include/xed
)

# 5.2. Заголовки PinCRT и C++ (используют -isystem для предотвращения конфликтов с glibc)
target_include_directories(pintool_memwrite SYSTEM PRIVATE
    ${PIN_ROOT}/extras/cxx/include
    ${PIN_ROOT}/extras/crt/include
    ${PIN_ROOT}/extras/crt/include/arch-x86_64
    ${PIN_ROOT}/extras/crt/include/kernel/uapi
    ${PIN_ROOT}/extras/crt/include/kernel/uapi/asm-x86
)

# ------------------------------------------------------------------------------
# 6. Макросы и флаги компиляции
# ------------------------------------------------------------------------------
# Обязательные макросы для правильной интерпретации заголовков PinCRT
target_compile_definitions(pintool_memwrite PRIVATE
    PIN_CRT=1
    TARGET_IA32E
    HOST_IA32E
    TARGET_LINUX
    __LP64__
)

if(UNIX AND NOT APPLE)
    target_compile_options(pintool_memwrite PRIVATE -funwind-tables)
endif()

# ------------------------------------------------------------------------------
# 7. Линковка библиотек
# ------------------------------------------------------------------------------
# 7.1. Директории для линковки Intel PIN
target_link_directories(pintool_memwrite PRIVATE
    ${PIN_ROOT}/${PIN_ARCH}/lib
    ${PIN_ROOT}/${PIN_ARCH}/lib-ext
    ${PIN_ROOT}/extras/xed-${PIN_ARCH}/lib
)

# 7.2. Список библиотек
target_link_libraries(pintool_memwrite PRIVATE
    # --- OpenTelemetry (HTTP экспортер) ---
    opentelemetry-cpp::api
    opentelemetry-cpp::trace
    opentelemetry-cpp::logs
    opentelemetry-cpp::otlp_http_exporter
    
    # --- Intel PIN ---
    pin
    xed
    
    # --- Системные библиотеки (Linux) ---
    $<$<PLATFORM_ID:Linux>:pthread>
    $<$<PLATFORM_ID:Linux>:dl>
)

# 7.3. Специфичные флаги линковки для Linux (обязательно для PIN)
if(UNIX AND NOT APPLE)
    target_link_options(pintool_memwrite PRIVATE -Wl,--hash-style=sysv)
endif()