# Otel-PIN

Проект по трассировке изменения внутри переменных с помощью IntelPin


# Запуск

## Сервер django
```
python3 -m venv .venv

source .venv/bin/activate

pip install django

cd otel_ui

python3 manage.py runserver
```

## Pintool
```
cd src/pintool

make obj-intel64/pintool_memwrite.so TARGET=intel64

EXPORT PIN_ROOT="ваш путь до ./pin"

${PIN_ROOT}/pin -pid <PID> -t ./src/pintool/obj-intel64/pintool_memwrite.so

ИЛИ

${PIN_ROOT}/pin -t ./src/pintool/obj-intel64/pintool_memwrite.so

```

## OTEL-HELPER
```

cmake -B ./build

cd ./build

make

rm -f /tmp/pin_otel_packets.bin

cd ..

./build/otel_helper ./test_app

```
