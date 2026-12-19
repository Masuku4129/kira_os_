# Фактические проверки KIRA OS

| Проверка | Базовая ревизия / состояние | Результат |
|---|---|---|
| Точный `main` | `564b5c6e601b50dc867cbf53e44a3f0fbe2f2f95` | GitHub API не вернул прогон Actions для этого SHA |
| Матрица до слияния #184 | `92d437ac5bd63e8a205ea4e3b761d250116b2d0f` | [Сборки x86-64/ARM64, хостовые тесты, UEFI/OVMF, 10 QEMU-шардов](https://github.com/Masuku4129/kira_os_/actions/runs/43698538562) прошли на **этом** SHA; не подменяют проверку нашей ветки |
| Launcher: хостовый графический регрессионный тест | Первый коммит рабочей ветки | До изменений: 66 127 пикселей не совпали с полным кадром. После исправления: PASS |
| Display preview с ASan/UBSan | Рабочая ветка, первый коммит | PASS на штатном размере, 1280×720 и 1920×1080; это host preview, не QEMU |
| Физическое оборудование / Limbo | Рабочая ветка | Не запускались |
| Производительность | Рабочая ветка | Не измерялась |
| Новые релизные артефакты | Рабочая ветка | Не выпускались |

Команда Launcher:

```sh
cc -O1 -g -Wall -Werror -DKIRA_HOST_TEST -I. -Iarch/x86_64 -no-pie \
  -o /tmp/kira-wm-test tests/wm_test.c wm.c gfxui.c gfx2d.c font8x16.c icons.c brainfx.c
/tmp/kira-wm-test
```

### VFS/USB, G/H/N

- `tests/usb_test.c` с моделью USB и реальным разбором FAT16: RED на исходном коде при проверке имен `usb10` и `usb63`. GREEN после исправления с ASan/UBSan: 64 монтирования, список корня, чтение реального файла через `/usb63`, независимое отмонтирование `/usb10` и полный USB host fixture.
- `cc -Wall -Werror -ffreestanding -I. -Iarch/x86_64 -c fscmd.c`: PASS на хосте. Это не физический USB.

### Обёртка UEFI, L/M/N

- `bash tests/uefi_boot_wrapper_test.sh`: RED на старой обёртке (сбой сборки вернул 0), GREEN на исправленной (ошибка, необязательный пропуск, строгий FAIL и проверка пары OVMF).
- `bash -n` для изменённых shell-скриптов: PASS.
- `bash tests/uefi_boot_test.sh` на рабочем компьютере: **SKIP**, нет пары OVMF CODE/VARS. Модель теста обёртки не заменяет запуск настоящей прошивки.

### KCC, E/N

- Шесть отрицательных файлов (float, short и varargs в двух порядках) и один положительный файл: исходный KCC принимал все шесть некорректных вариантов, исправленный принимает только корректный набор, как GCC 14 `-std=c99 -fsyntax-only`.
- Сборка KCC: GCC, `-fsanitize=address,undefined -no-pie`, PASS. LeakSanitizer отключён только для этого локального процесса: среда не даёт ему завершиться; ASan/UBSan активны. Не подменяет полное self-host / CI.
