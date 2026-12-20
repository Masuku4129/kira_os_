# Forge host: локальный перенос KiraFS (этап H/L/M/N)

Это автономный Java-компонент переноса диска для будущего Android-хоста Forge, а не APK
или лаунчер виртуальной машины. Он не использует Android API, сеть, разрешения на общее
хранилище, файлы другого приложения или APK KIRA Terminal 0.4.0.

## Контракт интеграции

- Хост создаёт приватную папку приложения. Активный диск имеет фиксированное имя
  `kira-arm64.disk`. Системный выбор файла (SAF) находится в будущем UI:
  полученный `ContentResolver` поток передаётся в `importImage` либо `exportImage`.
  Открытие, закрытие и обработка ошибок опубликованного документа остаются у вызывающего.
- Запуск гостя берёт `lockForGuest` перед открытием диска и освобождает после закрытия.
  Импорт и экспорт удерживают тот же эксклюзивный advisory lock. Не удалять sidecar
  `.kira-disk.lock`; произвольный процесс, который не соблюдает этот lock, не защищён.
- Импорт ограничен указанным лимитом, записывает временный файл рядом с целевым, вызывает
  `force(true)`, проверяет через read-only канал и требует атомарную локальную замену.
  Ошибки чтения, превышения лимита, CRC/геометрии или невозможность атомарной операции не
  разрешают перейти на неатомарную замену. После успешной замены возвращается отдельный
  статус, если синхронизацию каталога подтвердить не удалось.
- Проверяется только суперблок v1/v2 (CRC, размер тома, границы и пересечение участков
  инодов), по контракту `kfs.c:read_super`. Это не fsck, не проверка подлинности и не
  проверка, что внутри есть правильный ARM64 guest. Компонент не монтирует и не исправляет
  диск. Импорт должен требовать явный выбор пользователя, а не запускать загруженный диск.
- Экспорт копирует состояние остановленного гостя; атомарности записи внешнего SAF
  документа этот компонент не обещает. UI сообщает ошибку записи/закрытия и предлагает
  удалить частично записанный документ. Сохраните явный внешний снимок до импортной замены.
- При запуске, разрешении системного выбора файлов и подтверждении замены проверяйте работу
  конкретного Android API/провайдера; отдельно проверьте файловый lock, atomic move,
  directory fsync и импорт/экспорт после перезапуска на поддерживаемом устройстве.
  Существующая установка 0.4.0 и её закрытый диск в этот контракт не входят.

## Проверка на хосте

Linux, C-компилятор, JDK 17+:

```sh
bash android/forge-host/run-host-tests.sh
```

Тест создаёт два подлинных образа dev.20 через `tools/kfstool`, проверяет чтение суперблока,
успешный импорт и замену, сохранность предыдущих байтов при отказах, отказ при занятом гостем
диске, точный экспорт и чтение файла `/data/test.txt` через штатный KiraFS-инструмент на копии.
Требования к Android-рантайму будут подтверждаться отдельным инструментированным тестом.

## First-run paired guest bootstrap

Call `KiraGuestBootstrap.prepare(filesDir.toPath(), kernel, seedDisk)` off the main
thread before any VM launch or disk transfers. Both `Asset` instances take the
length, lower-case SHA-256, and an opener for their bundled asset. Resolve the
two expected lengths and hashes from the independently pinned and checked CI
manifest at APK build time; do not generate expected metadata from whatever
bytes happen to be present in the APK staging directory.

The helper does not precreate `guest/`. The permanent sibling
`.kira-guest-init.lock` protects first publication. It publishes only the complete
`guest/{kira-arm64.img,kira-arm64.disk}` pair via a same-directory atomic rename;
there is no non-atomic fallback. The kernel and pristine disk copy must both
match exactly, and the disk must pass KiraFS header validation. A normal failed
attempt cleans its own staging. Staging left after abrupt process exit is
ignored, never adopted. Do not remove active phase/VM lock files.

Later launches require the existing kernel to match the trusted asset and the
disk to be a regular file. They never reread the bundled disk, check the installed
disk against the pristine hash, or replace it. Intentional kernel upgrades need
their own transaction; a missing, mismatched, or incomplete existing guest is an
error, not permission to reseed. After bootstrap, acquire the ordinary
`KiraDiskTransfer.lockForGuest(filesDir.toPath().resolve("guest"))` lease
until the VM has closed the disk. `CREATED_SYNC_UNCONFIRMED` means the complete
pair was published but directory durability was not established.
