cmake_minimum_required(VERSION 3.16)
project(PIN-OTEL CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# ------------------------------------------------------------------------------
# 1. Поиск зависимостей для OTel Helper
# ------------------------------------------------------------------------------
find_package(CURL REQUIRED)
if(NOT TARGET CURL::libcurl_shared)
    if(TARGET CURL::libcurl)
        add_library(CURL::libcurl_shared ALIAS CURL::libcurl)
    endif()
endif()
find_package(opentelemetry-cpp CONFIG REQUIRED)

# ==============================================================================
# ЦЕЛЬ: OTel Helper (Прием UDP, создание спанов, отправка в Collector)
# Pintool теперь собирается отдельно через make (см. src/pintool/Makefile)
# ==============================================================================
add_executable(otel_helper src/otel_helper.cpp)

# shared_struct.h лежит в src/ — эта директория уже в include path
target_include_directories(otel_helper PRIVATE src)

target_link_libraries(otel_helper PRIVATE
    opentelemetry-cpp::api
    opentelemetry-cpp::trace
    opentelemetry-cpp::logs
    opentelemetry-cpp::sdk
    opentelemetry-cpp::otlp_http_exporter
    opentelemetry-cpp::otlp_http_log_record_exporter
    dw       # <-- Добавлено (libdw)
    elf      # <-- Добавлено (libelf)
    pthread
    dl
)