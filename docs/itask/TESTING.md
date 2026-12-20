# Сборка и запуск SMP-тестов JOS

Раннер использует штатный путь загрузки Lab 6. OVMF запускает
X64-загрузчик JOS, а тот загружает ядро из `LoaderPkg/ESP/EFI/BOOT`.
Цель `make qemu-images` собирает и подготавливает эти файлы.

## Зависимости

Для сборки ядра нужны GNU Make, Clang, LLD, LLVM binutils и `xxd`.
Для запуска нужен `qemu-system-x86_64`. Если
`LoaderPkg/Binaries/OVMF-X64.fd` и `LoaderPkg/Binaries/Loader-X64.efi`
отсутствуют, Make использует штатные скрипты `LoaderPkg/build_ovmf.sh`
и `LoaderPkg/build_ldr.sh` со сборочным окружением UDK.

## Запуск

Из корня репозитория:

```sh
scripts/run_smp_tests.sh --smp 2 --qemu-exit
scripts/run_smp_tests.sh --smp 4 --ubsan --qemu-exit
```

Раннер поддерживает от 2 до 8 vCPU. Флаг `--qemu-exit` завершает QEMU
после тестов через `isa-debug-exit`. Без флага ядро остаётся запущенным
и раннер завершает QEMU по таймауту. Таймаут задаётся через
`--timeout SEC` (по умолчанию 120 секунд).

`--no-build` повторно использует `obj/kern/kernel` и подготавливает
файлы для загрузки. Ядро должно быть собрано с флагами, соответствующими
выбранному запуску. `--legacy` включает прежние программы
`prog/test1.c`–`prog/test3.c` и проверяет сообщение `TEST2 LOADED`.

## Результаты и диагностика

Ожидаемая строка обычного прогона:

```text
[SMPTEST] RESULT: PASS (13/13 checks passed)
```

Раннер возвращает 0 при успехе и 1 при провале тестов. Логи пишутся в
`out/smp-tests/`. Если запуск не дошёл до результата, строки
`SMP: N/N CPUs online` и сообщения о запуске каждого AP показывают,
на каком этапе остановилось ядро.

Для ручного запуска с монитором или GDB используются обычные цели Lab 6:

```sh
make JOSLLVM=1 qemu-nox
make JOSLLVM=1 qemu-nox-gdb
```

Команды монитора `cpus` и `threads` показывают состояние CPU и потоков.
