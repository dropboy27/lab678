# Лабораторные работы № 6–8 по ОС. Вариант 46

## Установка зависимостей в Ubuntu

```bash
sudo apt update
sudo apt install build-essential cmake libzmq3-dev strace
```

## Сборка

В папке с `CMakeLists.txt` 

```bash
mkdir -p build
cd build
cmake ..
make
```

## Запуск

Из папки `build`, где лежат оба исполняемых файл

```bash
./controller
```

Контроллер сам запускает `./worker` при создании каждого узла. Приглашение для ввода не выводится.

## Пример работы


```text
create 10
create 20
create 30
create 40
pingall
exec 40
abracadabra
abra
```


```text
remove 20
pingall
exec 40
aaaa
aa
```

Ожидаемые ответы — `Ok`, `Ok: -1` и `Ok:40:0;1;2`. После удаления узла 20 контроллер перестраивает дерево.

Для выхода дождись ответов и нажми **Ctrl+D** на пустой строке.

## Проверка отказа узла

Запусти программу заново и создай 10, 20, 30 и 40 в том же порядке. Запиши PID из ответа на `create 20`. Команду `remove` в этом сеансе не выполняй.

Во втором терминале проверь PID рабочего процесса и подставь его вместо `PID_УЗЛА_20`.

```bash
ps -C controller,worker -o pid,ppid,stat,args
kill -9 PID_УЗЛА_20
```

В первом терминале введи `pingall`. Ожидается `Ok: 20;40`. Маршрут к 40 проходил через 20. Узлы 10 и 30 остаются доступны.

## Пересборка после изменения кода

Из папки `build` после выхода из программы

```bash
make
./controller
```

## strace

Для отслеживания создания процессов и обмена сообщениями запусти из `build`

```bash
strace -f -e trace=process,network -o trace.log ./controller
```

Создай узлы, выполни поиск и выйди через Ctrl+D. Вызовы будут записаны в `build/trace.log`.
