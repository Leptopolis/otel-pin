##############################################################
#
# User configurable options
#
##############################################################

# Имя вашего инструмента (без расширения .so)
TEST_TOOL_ROOTS := pintool_memwrite 
TEST_ROOTS :=

##############################################################
#
# Internal variables
#
##############################################################

# Укажите путь к вашему Intel PIN
PIN_ROOT ?= /home/ilia/pin-otel/pin-3.30-98830-g1d7b601b3-gcc-linux
CONFIG_ROOT := $(PIN_ROOT)/source/tools/Config
include $(CONFIG_ROOT)/makefile.config

# Добавляем путь к shared_struct.h, который лежит на уровень выше
TOOL_CXXFLAGS += -I$(CURDIR)/..

# Никаких внешних библиотек больше не нужно, PIN сам подтянет всё необходимое
include $(TOOLS_ROOT)/Config/makefile.default.rules