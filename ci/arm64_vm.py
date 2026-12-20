#!/usr/bin/env python3
"""Стенд ARM64: QEMU virt (эмуляция TCG), последовательный порт на stdio. Каждый сценарий - машина с другим
железом (GICv2/GICv3, число ядер, ОЗУ, процессор, вход на EL1 или EL2); ядро обязано найти всё по дереву устройств.
Итог - ci-out/arm64-<имя>/serial.log и result.json."""
import hashlib, json, os, re, select, shutil, socket, struct, subprocess, sys, time, zlib
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mkfiles import SUMS as mkfiles_sums

# Same real RTL8139 recipe as the x86 drvget-rl scenario. Serve it only to
# the QEMU guest through the existing local TLS mirror; no real NIC is used.
DRV_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "drivers", "net"))

def drv_recipe_hash():
    h = hashlib.sha256()
    for name in ("drvget.rec", "rtl8139_kdrv.c", "rtl8139.c", "rtl8139.h"):
        with open(os.path.join(DRV_ROOT, name), "rb") as f:
            data = f.read()
        h.update(name.encode() + b"\0" + struct.pack("<Q", len(data)) + data)
    return h.hexdigest()[:8]

READY = r"\[KIRA ARM64\] Ready\."
COMMON = [r"MMU on: identity map", r"generic timer verified: ([5-9]\d|1[0-4]\d) ticks in 200 ms",
          r"memory manager: \d+ MB free pages; kernel heap and scheduler online"]
NO_ERR = [r"FATAL", r"exception on core", r"did not come up", r"CPU_ON .* failed", r"KERNEL PANIC", r"RESULT: FAIL", r"no thread slot", r"process terminated", r"FAIL"]

SC = [
    dict(name="arm64-gicv3", m="virt,gic-version=3", cpu="cortex-a72", smp=4, mem="1G", disk="virtio-blk-pci",
         must=[r"GICv3", r"Processors online: 4 of 4 \(PSCI via hvc\)", r"working timer interrupt: 4 of 4", r"entered at EL1", r"RAM: 1024 MB",
               r"\[KIRA PCI\] ECAM at .*BAR\(s\) assigned", r"virtio-blk", r"\[KIRA FS\] KiraFS mounted", r"\[KIRA MIND\] Mind online", r"\[KIRA SYSCALL\] SVC from EL0",
               r"\[KIRA GIC\] ITS at .*PCI interrupts by message", r"virtio-blk, .*completion by MSI-X interrupt"],
         net=True,
         cmds=[("smp", [r"core 3: MPIDR 0x0+3, online, ticks [1-9]"]),
               ("mem", [r"RAM 0x0+40000000 \.\. 0x0+80000000 \(1024 MB\)", r"kernel heap: \d+ bytes"]),
               ("test smp", [r"RESULT: PASS", r"preempted by tick", r"kernel mutex .*: 8000 of 8000 ok"]),
               ("ps", [r"core\s+RUNNING", r"idle", r"mind-tact"]),
               ("disk", [r"\[системный\]", r"прерываний устройств \(MSI\): [1-9]"]), ("df", [r"KiraFS"]),
               ("write /hello.txt kira-arm64", []), ("cat /hello.txt", [r"kira-arm64"]), ("ls /", [r"hello.txt"]),
               ("ai", [r"предвидение: риск опоздания экрана", r"здоровье \d+"]), ("ai model", [r"обучено на \d+ с"]),
               # Live tuning can select any configured tactical period; its reported default is fixed.
               ("ai levers", [r"13\. вес окна в фокусе: 6 /4 \(обычно 6\)", r"16\. период тактики: (?:25|40|60|100) мс \(обычно 25\)", r"21\. предел одного запроса к диску: 256 блоков", r"23\. окно предела доли процессора: 50 тиков", r"смен значений за запуск \d+"]),
               ("ai save", [r"опыт записан"]),
               ("ai cap 70", [r"70%"]),
               ("ls /bin", [r"mt", r"ipc"]),
               ("mt", [r"mt: .* - PASS"]),
               ("ipc", []), ("ipc", [r"ipc server: .* - PASS", r"ipc client: .* - PASS"]),
               ("ps", [r"core\s+RUNNING"]),
               ("help", [r"status", r"hw", r"progs", r"telemetry"]),            # общая консоль - те же команды, что у x86-64
               ("status", [r"interrupts: GICv3"]), ("hw", [r"\[KIRA HW\] CPU MIDR"]), ("progs", [r"mt", r"edit"]),
               ("net", [r"канал есть", r"адрес 10\.0\.2\.15"]), ("ping 10.0.2.2 3", [r"ответ от 10\.0\.2\.2", r"получено [1-3]"]),
               ("http 10.0.2.100 /arm", [r"kira-tcp-ok GET /arm HTTP/1\.0", r"получено 3\d\d\d байт .*сервер закрыл соединение"]),
               ("dns example.com", [r"example\.com -> \d+\.\d+\.\d+\.\d+"]),
               ("fetch 10.0.2.100 /prog", [r"fetch: 10\.0\.2\.100/prog - HTTP/1\.0 200 OK - 3\d\d\d bytes .*server closed"]),
               ("cat /data/fetch/last.txt", [r"kira-tcp-ok GET /prog HTTP/1\.0"]),
               ]),
    dict(name="arm64-gicv2", m="virt,gic-version=2", cpu="cortex-a53", smp=2, mem="512M", disk="nvme", net="virtio",
         must=[r"GICv2", r"Processors online: 2 of 2", r"working timer interrupt: 2 of 2", r"RAM: 512 MB",
               r"\[KIRA NVMe\] nvme0n1", r"\[KIRA FS\] KiraFS mounted", r"NVMe .*completion by interrupt"],
         cmds=[("smp", [r"core 1: .*online"]), ("test smp", [r"RESULT: PASS"]),
               ("write /irq.txt kira-v2m", []), ("cat /irq.txt", [r"kira-v2m"]),
               ("disk", [r"прерываний устройств \(MSI\): [1-9]"]),
               ("@sleep 4", []), ("net", [r"карта virtio-net, канал есть", r"адрес 10\.0\.2\.15"]),
               ("fetch 10.0.2.100 /v2m", [r"fetch: 10\.0\.2\.100/v2m - HTTP/1\.0 200 OK - 3\d\d\d bytes .*server closed"]),
               ("fetch https://10.0.2.100:8443/self", [r"fetch: TLS failed: issuer is not trusted"]),
               ("fetch https://10.0.2.100/arm-tls", [r"fetch: TLS 1\.3, X25519 \+ ChaCha20-Poly1305; certificate verified \(chain to a root, name, dates\)",
                 r"fetch: 10\.0\.2\.100/arm-tls - HTTP/1\.0 200 OK - 2\d\d\d\d bytes .*server closed"]),
               ("random", [r"источники - .*interrupt timing", r"проба: [0-9a-f]{32}"]),
               ("udpecho 9000 1", [r"udpecho: listening on UDP port 9000"]),
               ("@udp 18083 arm-ping", [r"\[HOST\] udp reply 'kira-udp: arm-ping'"]), ("@sleep 2", []),
               ("serve", [r"serve: listening on port 8080"]),
               ("@http 18081 /arm-server", [r"\[HOST\] http /arm-server: 19\d\d\d bytes, first line 'kira-server-ok /arm-server', window lines 900"])]),
    # Inventory must resolve QEMU's actual PCI iommu-map without enabling DMA translation.
    dict(name="arm64-smmu-inventory", m="virt,gic-version=3,iommu=smmuv3", cpu="cortex-a72", smp=2,
         mem="512M", disk="virtio-blk-pci",
         must=[r"\[KIRA SMMU\] [1-9]\d* PCI function\(s\) have explicit stream routes; discovery only, no DMA authorization",
               r"\[KIRA FS\] KiraFS mounted"],
         cmds=[("df", [r"KiraFS"]), ("status", [r"interrupts: GICv3"])]),
    # kcc на Кире ARM64 (дорожка M4): /bin/kcc (EL0, только CAP_FS) собирает программы из /data/kcc с target aarch64, runlocal запускает их без прав
    dict(name="arm64-cc", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="1G", disk="virtio-blk-pci",
         put={"/data/kcc/hello.c": "tests/kcc/native/hello.c", "/data/kcc/bad.c": "tests/kcc/native/bad.c",
              "/data/kcc/net.c": "tests/kcc/native/net.c", "/data/kcc/lang.c": "tests/kcc/native/lang.c",
              "/data/kcc/vgpu.c": "tests/virtio_gpu_wire_test.c",
              "/data/kcc/virtio_gpu_wire.h": "virtio_gpu_wire.h"},
         must=[r"\[KIRA FS\] KiraFS mounted", r"\[KIRA SYSCALL\] SVC from EL0"],
         cmds=[("ls /etc/kcc/include", [r"kira\.h", r"stdio\.h", r"stdlib\.h", r"string\.h"]),
               ("cc hello.c", [r"использование: cc исходник результат"]),
               ("cc hello.c hello", [r"kcc: ok: hello\.c -> hello, \d+ байт"]),
               ("ls /data/kcc", [r"hello\.c", r"\d+\s+hello\s"]),
               ("runlocal hello", [r"\[LOCAL\] /data/kcc/hello запускается по явной команде пользователя как 'local-hello' без прав",
                                  r"native: hello from kcc on Kira", r"native: total=240", r"native: fib20=6765", r"native: sorted gear bolt nut",
                                  r"native: reversed=so-arik", r"native: hex=c0ffee", r"native: clock ok", r"native: done"]),
               ("cc bad.c bad", [r"bad\.c:9: error: "]),
               ("runlocal bad", [r"\[LOCAL\] /data/kcc/bad: "]),
               ("cc net.c net", [r"kcc: ok: net\.c -> net, \d+ байт"]),
               ("runlocal net", [r"net: dns=-12 connect=-12 file=-100", r"net: refused \(PASS\)", r"\[KIRA CAPS\] process 'local-net' .* denied, no right CAP_NET"]),
               ("cc lang.c lang", [r"kcc: ok: lang\.c -> lang, \d+ байт"]),
               ("runlocal lang", [r"atomic: counter=9 ok1=1 ok2=0 seen=100 xchg=100 sync=42", r"struct: 526 42 -5", r"varargs: 60 45",
                                  r"case: zero digit two-digit big", r"elvis: 11 6", r"fmt: \[   42\]\[ab   \]\[000ff\]\[k\]"]),
               ("@sleep 1", []),
               ("cc vgpu.c vgpu", [r"kcc: ok: vgpu\.c -> vgpu, \d+ байт"]),
               ("@sleep 1", []),
               ("runlocal vgpu", [r"virtio-gpu-wire: PASS", r"'local-vgpu' finished, exit code 0,"]),
               ("runlocal ../bin/plasma", [r"\[LOCAL\] недопустимое имя файла"]),
               ("status", [r"."])]),
    dict(name="arm64-el2-8cpu", m="virt,gic-version=3,virtualization=on", cpu="cortex-a57", smp=8, mem="3G",
         must=[r"entered at EL2, running at EL1", r"Processors online: 8 of 8", r"working timer interrupt: 8 of 8", r"RAM: 3072 MB"],
         cmds=[("test smp", [r"RESULT: PASS", r"worker 8: core 0"])]),
    # Экран и ввод как в Limbo ARM: virtio-gpu, virtio-клавиатура и планшет. Команды "@keys ..." набираются на
    # клавиатуре virtio (QMP send-key), "@tap X Y" - касание планшета (0..32767), "@shot имя" - снимок экрана.
    dict(name="arm64-gui", m="virt,gic-version=3", cpu="cortex-a72", smp=4, mem="1G", disk="virtio-blk-pci", gui=True, files=True,
         must=[r"\[KIRA GPU\] virtio-gpu: \d+x\d+ 2D scanout", r"\[KIRA INPUT\] virtio-input: .*[Kk]eyboard.*, MSI-X interrupt",
               r"\[KIRA INPUT\] virtio-input: .*\(absolute pointer\), MSI-X interrupt", r"\[KIRA DISPLAY\] Shell online",
               r"\[KIRA RTC\] Real-time clock \(PL031, UTC\): "],
         cmds=[("@sleep 3", []), ("@shot desktop", []),
               ("@keys smp", [r"core 3: MPIDR 0x0+3, online"]),              # клавиатура virtio -> консоль
               ("@tap 16000 16000", []),
               ("plasma", []), ("cube3d", []), ("@sleep 10", []), ("@shot apps", []),
               ("ps", [r"plasma", r"cube3d", r"display"]),
               ("ai", [r"композитор: ", r"тактика"]),
               ("beep 440 300", [r"DMA прошёл [1-9]\d* байт - карта играет"]),
               ("melody", [r"melody: 8 notes, 76800 frames queued"]), ("sound", [r"от программ смешано (7[6-9]|[89]\d)\d\d\d"]),
               ("melody 22050", [r"melody: 8 notes, 35280 frames queued at 22050 Hz stereo"]), ("@sleep 2", []),
               ("sound", [r"от программ смешано 15[2-4]\d\d\d"]),
               ("record 200", [r"запись: (microphone|line in), 9600 кадров за \d+ мс"]),
               ("edit", []), ("@sleep 3", []), ("@type hello kira", []), ("@key f2", []), ("@sleep 2", []), ("@shot edit", []),
               ("cat /data/edit/note.txt", [r"hello kira"]),
               ("view /pic.png", [r"view: /pic\.png - PNG 97x61, .* sum %08x" % mkfiles_sums["/pic.png"]]), ("@sleep 2", []), ("@shot view", []),
               ("@log \\[KIRA DOCK\\] открыта: plasma «Плазма» \\(временный значок\\)", []), ("@log \\[KIRA DOCK\\] открыта: cube3d «3D-куб» \\(закреплена\\)", []),
               ("@log \\[KIRA DOCK\\] открыта: view «Просмотр» \\(временный значок\\)", []), ("@shot dock-view", []),
               ("@key q", []), ("@sleep 2", []), ("@log \\[KIRA DOCK\\] закрыта: view «Просмотр» \\(значок убран\\)", []),
               ("view /pic.jpg", [r"view: /pic\.jpg - JPEG 97x61, YCbCr 2x2"]), ("@sleep 2", []), ("@shot view-jpeg", []),
               ("ps", [r"core\s+RUNNING"])]),
    # Двухпанельный проводник на ARM64: те же клавиши, что на x86-64 (virtio-клавиатура), затем файлы проверяются командами
    dict(name="arm64-explorer2", m="virt,gic-version=3", cpu="cortex-a72", smp=4, mem="1G", disk="virtio-blk-pci", gui=True,
         must=[r"\[KIRA DISPLAY\] Shell online", r"\[KIRA INPUT\] virtio-input: .*[Kk]eyboard.*, MSI-X interrupt"],
         cmds=[("@sleep 2", []), ("mkdir /fm-a", []), ("mkdir /fm-b", []), ("write /fm-a/one.txt kira-one", []), ("write /fm-a/two.txt kira-two", []),
               ("files /fm-a /fm-b", [r"\[KIRA FILES\] explorer: /fm-a \| /fm-b"]), ("@sleep 3", []), ("@shot explorer2-open", []),
               ("@key down", []), ("@key f5", []), ("@sleep 2", []), ("@shot explorer2-copy", []),
               ("@log \\[KIRA FILES\\] copy /fm-a/one\\.txt -> /fm-b/one\\.txt: 9 байт", []),
               ("cat /fm-b/one.txt", [r"kira-one"]),
               ("@key down", []), ("@key f6", []), ("@sleep 2", []),
               ("@log \\[KIRA FILES\\] move /fm-a/two\\.txt -> /fm-b/two\\.txt: 9 байт", []),
               ("cat /fm-b/two.txt", [r"kira-two"]), ("ls /fm-a", [r"one\.txt"]),
               ("@key tab", []), ("@key f7", []), ("@sleep 1", []), ("@shot explorer2-mkdir", []), ("@type sub", []), ("@key ret", []), ("@sleep 2", []),
               ("@log \\[KIRA FILES\\] mkdir /fm-b/sub", []),
               ("@key down", []), ("@key f8", []), ("@sleep 1", []), ("@shot explorer2-delete", []), ("@key ret", []), ("@sleep 2", []),
               ("@log \\[KIRA FILES\\] delete /fm-b/one\\.txt", []),
               ("ls /fm-b", [r"sub", r"two\.txt"])]),
    # Изоляция, как сценарий isolation у x86-64: враждебные программы останавливаются, ядро живо
    dict(name="arm64-isolation", m="virt,gic-version=3", cpu="cortex-a72", smp=4, mem="1G", disk="virtio-blk-pci",
         allow=[r"process terminated", r"exception on core"],
         must=[r"Processors online: 4 of 4"],
         cmds=[("test isolation", [r"address spaces are isolated \(PASS\)", r"address spaces are isolated \(PASS\)[\s\S]*address spaces are isolated \(PASS\)"]),
               ("test atk", [r"kernel pointer passed to write\(\) was rejected \(PASS\)", r"jumping into kernel memory"]),
               ("@sleep 3", []),
               ("test caps", [r"atk-cap: 16 calls without rights refused, harmless calls work \(PASS\)", r"\[KIRA CAPS\] process 'atk-cap' .* denied, no right CAP_GFX"]),
               ("test fpu", [r"fpu: rounds \d+, mismatches 0 - PASS[\s\S]*- PASS[\s\S]*- PASS"]),
               ("test threads", [r"mt: .* - PASS"]),
               ("status", [r"interrupts: GICv3"]),
               ("wasm /wasm/wtest.wasm", [r"wtest:\ fib\(24\)=46368\ primes<20000=2262\ sort=ad642057dcc4b702\ switch=4148393079\ ops=ba422c8d525a9aea\ sext=269715", r"wasm: finished with code 0"]),
               ("wasm /wasm/ftest.wasm", [r"ftest: mandel inside=662 iters=146978 pi=400921f61616ca3a f32sum=000000004004dfe3 hash=225e25f3d90cf161"]),
               ("wasm /wasm/wmix0.wasm", [
                    r"\[USER pid (?P<wmix0_pid>[1-9]\d*)\] wasm: /wasm/wmix0\.wasm - \d+ functions, \d+ imports, memory \d+ KB\r?\n"
                    r"\[USER pid (?P=wmix0_pid)\] wasm: interpreter mode\r?\n"
                    r"\[USER pid (?P=wmix0_pid)\] wmix: rec=d5041c4ef1eb0478 ind=0bdc8491374efd99"
                    r" i64=df263e1ee75e2d7f sw=607fb6e15329d3f1 loop=7ba9ad70769b882d mem=bed6ff5566642000 f64=ea044c2d18dea474\r?\n"
                    r"\[USER pid (?P=wmix0_pid)\] wasm: finished with code 0 in \d+ ms\r?\n"
                    r"\[KIRA PROC\] pid (?P=wmix0_pid) 'wasm' finished, exit code 0, address space destroyed"
                    r" \([1-9]\d* pages returned to PMM\)\.\r?\n"]),
               ("wasm /wasm/wasitest.wasm", [
                    r"write closed stdout rc 8", r"stderr still open rc 0", r"wasi: stdio close lifecycle done",
                    r"\[KIRA PROC\] pid \d+ 'wasm' finished, exit code 3, address space destroyed \([1-9]\d* pages returned to PMM\)"])]),
    dict(name="arm64-drv", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M", disk="virtio-blk-pci",
         allow=[r"process terminated", r"exception on core"], extra=["-device", "edu"],
         must=[r"Processors online: 2 of 2"],
         cmds=[("@sleep 6", []),
               ("@log \\[KIRA DRV\\] abad: SHA-256 не совпал с записью /drv/abad\\.rec - драйвер НЕ запущен", []),
               ("@log \\[KIRA DRV\\] eduun: пакет отклонён \\(установка не подтверждена пользователем\\)", []),
               ("@log \\[KIRA DRV\\] edu: устройство .* 1234:11e8 -> драйвер запущен как drv-edu", []),
               ("@log drvedu: DMA denied: CAP_DMA not granted \\(least-privilege PASS\\)", []),
               ("@log drvedu: IRQ/MSI capability not granted \\(least-privilege PASS\\)", []),
               ("@log drvedu: PASS", []),
               ("drv stop edu", []), ("@sleep 2", []),
               # MMIO-only пакет может стартовать; попытки DMA/MSI обязаны получить отказ.
               ("drv start edunc", [r"драйвер запущен как drv-edunc"]), ("@sleep 3", []),
               ("@log drvedu: dma rc=-12", []), ("@log \\[KIRA CAPS\\] process 'drv-edunc' .* denied, no right CAP_DMA", []),
               ("drv stop edunc", []), ("@sleep 2", []),
               ("drv start edu", [r"драйвер запущен как drv-edu"]),
               ("@log drvedu: PASS", []),
               ("status", [r"interrupts: GICv3"])]),
    # KCC has to build a genuine AArch64 driver inside the OS. An emulated RTL8139
    # is present only to verify that activation stays blocked without DMA isolation.
    dict(name="arm64-drvget", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="1G",
         disk="virtio-blk-pci", net="virtio", driver_recipe=True, timeout=240,
         extra=["-netdev", "user,id=rl0,restrict=on", "-device", "rtl8139,netdev=rl0,romfile="],
         must=[r"Processors online: 2 of 2"],
         forbid=[r"драйвер запущен как drv-rl", r"drv-rl pid", r"rl: network interface registered"],
         cmds=[("@sleep 6", []),
               ("drvget install https://10.0.2.100/drvget.rec",
                [r"лицензия:   заявлена BSD-3-Clause", r"Установка НЕ выполнена", r"drvget confirm rl @DRV_SET@"]),
               ("@sleep 2", []),
               ("drvget confirm rl @DRV_SET@", [r"встроенным kcc \(aarch64\)", r"собрано, образ ELF \d+ байт",
                                                 r"установлено: /drv/rl\.kdrv и /drv/rl\.rec"]),
               ("@sleep 2", []), ("drvget verify rl", [r"verify rl: OK"]),
               ("drv start rl", [r"DMA/MSI запрещены — изоляция IOMMU для устройства не настроена; драйвер НЕ запущен"]),
               ("df", [r"KiraFS"]), ("@exit poweroff", [])]),
    # Окно «Драйверы» (drvman) на ARM64: список PCI читается вызовом ядра (CAP_PCILIST), пакеты /drv и итог сверки, остановка и запуск драйвера edu
    # через менеджер ядра; экран virtio-gpu, чтобы окно действительно создавалось. Строки drvman печатает тот же код, что рисует окно.
    dict(name="arm64-drvman", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M", disk="virtio-blk-pci", gui=True,
         allow=[r"process terminated", r"exception on core"], extra=["-device", "edu"],
         must=[r"Processors online: 2 of 2"],
         cmds=[("@sleep 8", []),
               ("@log \\[KIRA DRV\\] edu: устройство .* 1234:11e8 -> драйвер запущен как drv-edu", []),
               ("drvman do pci;pkgs", []), ("@sleep 10", []), ("@shot drvman", []),
               ("@log drvman: окно создано 640x560", []),
               ("@log drvman: кадр: строк в списках [1-9]\\d*, устройств [1-9]\\d*, пакетов 4", []),
               ("@log drvman: pci \\d\\d:\\d\\d\\.\\d\\s+1234:11e8\\s+[0-9a-f]{6}\\s+.*драйвер Ring 3 drv-edu запущен", []),
               ("@log drvman: pci \\d\\d:\\d\\d\\.\\d\\s+[0-9a-f]{4}:[0-9a-f]{4}\\s+[0-9a-f]{6}\\s+.*встроенный драйвер ядра", []),
               ("@log drvman: пакет edu \\| edu\\s+v\\d+\\s+лицензия: не записана\\s+ЗАПУЩЕН\\s+сверка: SHA-256 (?:сходится|OK, локально)", []),
               ("@log drvman: пакет abad \\| abad\\s+v\\d+\\s+лицензия: не записана\\s+не запущен\\s+сверка: НЕ СОВПАДАЕТ", []),
               ("@log drvman: пакет eduun \\| eduun\\s+v\\d+\\s+лицензия: не записана\\s+не запущен\\s+сверка: не подтверждён", []),
               ("@log drvman: готово", []),
               ("drvman do stop edu;pci", []), ("@sleep 8", []),
               ("@log drvman: драйвер edu остановлен, устройство возвращено ядру", []),
               ("@log drvman: pci \\d\\d:\\d\\d\\.\\d\\s+1234:11e8\\s+[0-9a-f]{6}\\s+.*пакет edu установлен, не запущен", []),
               ("drvman do start edu", []), ("@sleep 8", []),
               ("@log drvman: драйвер edu запущен на устройстве \\d\\d:\\d\\d\\.\\d \\(1234:11e8\\)", []),
               ("drv", [r"drv-edu pid \d+"])]),
    dict(name="arm64-fault", m="virt,gic-version=3", cpu="cortex-a72", smp=1, mem="256M",
         must=[r"Processors online: 1 of 1"],
         cmds=[("fault", [r"data abort", r"FAR 0x0000600000000000"])], fault=True, allow=[r"kernel-mode fault"]),
    dict(name="arm64-crash", m="virt,gic-version=3", cpu="cortex-a72", smp=4, mem="512M",
         allow=[r"kernel-mode fault"], must=[r"Processors online: 4 of 4"],
         cmds=[("test crash thread", [r"\[KIRA CORE \d+\] kernel-mode fault \(data abort\) at PC 0x[0-9A-Fa-f]+, FAR 0x0000600000000000, thread 'smpcrash'\. Thread terminated"]),
               ("test crash 1", [r"cannot raise SError from software"]),
               ("test smp", [r"PASS"]),
               ("status", [r"interrupts: GICv3"])]),
    dict(name="arm64-overflow", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M", fault=True,
         allow=[r"stack overflow"], must=[r"Processors online: 2 of 2"],
         cmds=[("test crash stack", [r"Kernel thread stack overflow: guard area hit at SP 0x00007[0-9A-Fa-f]+ \(PC 0x[0-9A-Fa-f]+\), now on the spare stack",
                                     r"Not isolated: kernel thread stack overflow"])]),
    dict(name="arm64-ramfb", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M", qmp=True, shot_size=(1024, 768),
         extra=["-device", "ramfb", "-device", "virtio-keyboard-pci"],
         must=[r"\[KIRA FB\] ramfb: 1024x768 XRGB8888 frame in RAM, configured through fw_cfg DMA", r"\[KIRA DISPLAY\] Shell online",
               r"\[KIRA INPUT\] virtio-input: .*, MSI-X interrupt"],
         cmds=[("@sleep 3", []), ("@shot ramfb", [])]),
    dict(name="arm64-console-ramfb", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M",
         qmp=True, shot_size=(1024, 768), shot_min_colors=2, shot_compare=("console-before", "console-after"),
         extra=["-append", "kira.boot=console", "-device", "ramfb", "-device", "virtio-keyboard-pci"],
         must=[r"ramfb: 1024x768", r"Local framebuffer console online", r"virtio-input"],
         forbid=[r"Shell online", r"\[KIRA GPU\]"],
         cmds=[("status", [r"interrupts: GICv3"]), ("@shot console-before", []),
               ("@keys smp", [r"core 1: MPIDR 0x0+1, online"]), ("@shot console-after", [])]),
    dict(name="arm64-console-headless", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M",
         extra=["-append", "kira.boot=console"],
         must=[r"Console boot: serial only \(no usable platform framebuffer\)"],
         forbid=[r"Shell online", r"\[KIRA GPU\]"],
         cmds=[("status", [r"interrupts: GICv3"])]),
    dict(name="arm64-usb", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M", disk="virtio-blk-pci",
         extra=["-device", "qemu-xhci,id=xhci", "-device", "usb-hub,bus=xhci.0,port=1",
                "-device", "usb-kbd,bus=xhci.0,port=1.2", "-device", "usb-tablet,bus=xhci.0,port=2",
                "-device", "usb-storage,bus=xhci.0,port=3,drive=stick,removable=on"], flash=True,
         must=[r"Processors online: 2 of 2"],
         cmds=[("@sleep 4", []),
               ("usb", [r"xHCI", r"хаб", r"клавиатура", r"планшет"]),
               ("df", [r"usb0"]),
               ("cat /usb0/hello.txt", [r"kira-ci"]),
               ("cp /bin/plasma /usb0/plasma.bin", [r"том подключён только для чтения"]),
               ("ls /usb0", [r"hello\.txt", r"big\.bin"]),
               ("umount usb0", [])]),
    dict(name="arm64-power", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="512M", disk="virtio-blk-pci",
         must=[r"Processors online: 2 of 2"],
         # Keep the first guest alive long enough for an architectural counter that
         # survives SYSTEM_RESET to exceed the software watchdog's timeout.
         cmds=[("write /reboot.txt kira-before-reboot", []), ("@sleep 8", []),
               ("reboot", [r"\[KIRA PSCI\] rebooting \(SYSTEM_RESET\)", READY]), ("@sleep 2", []),
               ("cat /reboot.txt", [r"kira-before-reboot"]),
               ("@exit poweroff", [r"\[KIRA PSCI\] powering off \(SYSTEM_OFF\)"])]),
    # Устройства без согласованности кэша: kira.dma=noncoherent включает пул DMA без кэша (на настоящей плате решает дерево
    # устройств). QEMU согласован всегда, поэтому стенд проверяет отображение пула, выдачу буферов и работу драйверов
    # поверх него; сама некогерентность на кремнии здесь не проверяется.
    dict(name="arm64-dma-nc", m="virt,gic-version=3", cpu="cortex-a72", smp=2, mem="1G", disk="virtio-blk-pci", gui=True, files=True, flash=True,
         net="virtio",
         extra=["-append", "kira.dma=noncoherent", "-device", "qemu-xhci,id=xhci", "-device", "usb-storage,bus=xhci.0,port=3,drive=stick,removable=on"],
         must=[r"DMA: devices are NOT cache-coherent: \d+ MB pool at 0x[0-9A-Fa-f]+", r"\[KIRA GPU\] virtio-gpu: \d+x\d+ 2D scanout",
               r"\[KIRA DISPLAY\] Shell online", r"Processors online: 2 of 2"],
         cmds=[("@sleep 3", []), ("@shot dma-nc", []),
               ("df", [r"usb0"]), ("cat /usb0/hello.txt", [r"kira-ci"]),
               ("write /nc.txt dma-pool-ok", []), ("cat /nc.txt", [r"dma-pool-ok"]),
               ("beep 440 300", [r"DMA прошёл [1-9]\d* байт - карта играет"]),
               ("ps", [r"core\s+RUNNING"])]),
]


def ppm_to_png(ppm, png):
    """PPM (P6) от screendump -> PNG без сторонних библиотек."""
    data = open(ppm, "rb").read()
    parts = data.split(maxsplit=4)
    w, h = int(parts[1]), int(parts[2])
    px = parts[4][: w * h * 3]
    raw = b"".join(b"\x00" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, b): return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    open(png, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                          chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    return w, h, len({px[i:i + 3] for i in range(0, len(px), 3 * 97)})   # размер и число разных цветов (выборка)


class Qmp:
    def __init__(self, path):
        for _ in range(100):
            try:
                self.s = socket.socket(socket.AF_UNIX); self.s.connect(path); break
            except OSError:
                time.sleep(0.1)
        self.s.settimeout(10); self.buf = b""
        self.read(); self.cmd("qmp_capabilities")

    def read(self):
        while b"\n" not in self.buf:
            chunk = self.s.recv(65536)
            if not chunk:
                raise ConnectionError("QMP connection closed before a complete response")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return json.loads(line)

    def cmd(self, name, **a):
        self.s.sendall(json.dumps({"execute": name, "arguments": a} if a else {"execute": name}).encode() + b"\n")
        while True:
            m = self.read()
            if "return" in m or "error" in m: return m


def host_http(port, path):
    """Запрос с машины-хозяина к серверу в гостевой системе (hostfwd): строка итога для журнала."""
    import urllib.request
    try:
        body = urllib.request.urlopen(f"http://127.0.0.1:{port}{path}", timeout=30).read()
        first = body.split(b"\n", 1)[0].decode(errors="replace")
        lines = body.count(b" kira tcp window\n")
        return f"[HOST] http {path}: {len(body)} bytes, first line '{first}', window lines {lines}\n"
    except Exception as e:
        return f"[HOST] http {path}: error {e}\n"


QCODE = {" ": "spc", "\r": "ret", "-": "minus", "/": "slash", ".": "dot"}


def run(sc, out):
    d = os.path.join(out, sc["name"]); os.makedirs(d, exist_ok=True)
    args = ["qemu-system-aarch64", "-M", sc["m"], "-cpu", sc["cpu"], "-smp", str(sc["smp"]), "-m", sc["mem"],
            "-display", "none", "-monitor", "none", "-serial", "stdio", "-kernel", "kira-arm64.img",
            "-d", "guest_errors,unimp", "-D", os.path.join(d, "qemu-debug.log")]
    if sc.get("disk"):                              # свежая копия диска с KiraFS на каждую машину
        img = os.path.join(d, "disk.img"); shutil.copyfile("kira-arm64.disk", img)
        if sc.get("files"):                         # тестовые файлы (ci/mkfiles.py) - на диск машины
            sys.path.insert(0, os.path.dirname(__file__)); import mkfiles
            for dst, src in mkfiles.make(os.path.join(d, "files")).items():
                subprocess.run(["tools/kfstool", img, "put", dst, src], check=True, stdout=subprocess.DEVNULL)
        if sc.get("net"):                           # тестовая цепочка TLS: её корневой - единственный доверенный на этом диске
            chain = os.path.abspath("ci-out/tlschain")
            subprocess.run([sys.executable, "-I", "ci/mkchain.py", chain], check=True, stdout=subprocess.DEVNULL)
            subprocess.run(["tools/kfstool", img, "put", "/etc/ssl/roots.der", os.path.join(chain, "root.der")], check=True, stdout=subprocess.DEVNULL)
        for dst, src in sc.get("put", {}).items():  # отдельные файлы на диск машины
            subprocess.run(["tools/kfstool", img, "put", dst, src], check=True, stdout=subprocess.DEVNULL)
        args += ["-drive", f"file={img},if=none,id=d0,format=raw"]
        args += ["-device", "nvme,drive=d0,serial=KIRA0001" if sc["disk"] == "nvme" else f"{sc['disk']},drive=d0"]
    if sc.get("net"):
        srv = os.path.abspath(os.path.join(os.path.dirname(__file__), "http_once.py"))
        nic = "virtio-net-pci" if sc["net"] == "virtio" else "e1000"
        tls = os.path.abspath(os.path.join(os.path.dirname(__file__), "https_once.py"))
        mirror = f" --serve {DRV_ROOT}" if sc.get("driver_recipe") else ""
        hostfwd = "" if sc.get("driver_recipe") else ",hostfwd=tcp:127.0.0.1:18081-:8080,hostfwd=udp:127.0.0.1:18083-:9000"
        net_rom = ",romfile=" if sc.get("driver_recipe") else ""
        restrict = ",restrict=on" if sc.get("driver_recipe") else ""
        args += ["-netdev", f"user,id=n0{restrict},guestfwd=tcp:10.0.2.100:80-cmd:python3 {srv},guestfwd=tcp:10.0.2.100:443-cmd:python3 {tls} --chain {os.path.abspath("ci-out/tlschain")}{mirror},guestfwd=tcp:10.0.2.100:8443-cmd:python3 {tls} --self {os.path.abspath("ci-out/tlschain")}{hostfwd}",
                 "-device", f"{nic},netdev=n0{net_rom}"]
    else:
        args += ["-nic", "none"]
    qmp_path = os.path.join(d, "qmp.sock")
    if sc.get("flash"):                             # флешка FAT32 (ci/make_flash.sh) - свежая копия
        fl = os.path.join(d, "flash.img"); shutil.copyfile("ci-out/flash.img", fl)
        args += ["-drive", f"if=none,id=stick,format=raw,file={fl}"]
    args += sc.get("extra", [])
    if sc.get("gui") or sc.get("qmp"):
        if os.path.exists(qmp_path): os.unlink(qmp_path)
    if sc.get("qmp") and not sc.get("gui"):
        args += ["-qmp", f"unix:{qmp_path},server=on,wait=off"]
    if sc.get("gui"):
        args += ["-audiodev", "none,id=snd0", "-device", "intel-hda", "-device", "hda-duplex,audiodev=snd0"]
        args += ["-device", "virtio-gpu-pci", "-device", "virtio-keyboard-pci", "-device", "virtio-tablet-pci",
                 "-qmp", f"unix:{qmp_path},server=on,wait=off"]
    p = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    log = b""; t0 = time.time(); err = None
    print("[ARM64] scenario starting: " + sc["name"], flush=True)

    def pump(sec):
        nonlocal log
        end = time.time() + sec
        while time.time() < end:
            r, _, _ = select.select([p.stdout], [], [], 0.1)
            if r:
                b = os.read(p.stdout.fileno(), 65536)
                if not b: break
                log += b

    def wait(rx, sec):
        end = time.time() + sec
        while time.time() < end:
            if re.search(rx.encode(), log): return True
            pump(0.2)
        return False

    try:
        if not wait(READY, 60):
            err = "не дождались готовности"
        else:
            text = log.decode(errors="replace")
            for rx in COMMON + sc["must"]:
                if not re.search(rx, text): err = f"нет «{rx}»"; break
            q = Qmp(qmp_path) if (sc.get("gui") or sc.get("qmp")) and not err else None
            if not err:
                recipe_hash = drv_recipe_hash() if sc.get("driver_recipe") else ""
                for cmd, must in sc["cmds"]:
                    cmd = cmd.replace("@DRV_SET@", recipe_hash)
                    must = [rx.replace("@DRV_SET@", recipe_hash) for rx in must]
                    start = len(log)
                    if cmd.startswith("@sleep "):
                        pump(float(cmd[7:])); continue
                    if cmd.startswith("@log "):                  # проверка всего журнала с начала
                        if not re.search(cmd[5:], log.decode(errors="replace")): err = f"{cmd}: нет в журнале"; break
                        continue
                    if cmd.startswith("@http "):                 # запрос с хозяина к серверу в гостевой (hostfwd)
                        port, path = cmd[6:].split()
                        log += host_http(int(port), path).encode()
                        part = log[start:].decode(errors="replace")
                        for rx in must:
                            if not re.search(rx, part): err = f"{cmd}: нет «{rx}»"; break
                        if err: break
                        continue
                    if cmd.startswith("@exit "):                 # команда выключает машину: QEMU завершается сам с кодом 0
                        for ch in cmd[6:] + "\r":
                            p.stdin.write(ch.encode()); p.stdin.flush(); time.sleep(0.01)
                        end = time.time() + 20
                        while p.poll() is None and time.time() < end: pump(0.3)
                        pump(0.3)
                        part = log[start:].decode(errors="replace")
                        if p.poll() is None: err = f"{cmd}: машина не выключилась за 20 с"; break
                        if p.returncode != 0: err = f"{cmd}: QEMU завершился с кодом {p.returncode}"; break
                        for rx in must:
                            if not re.search(rx, part): err = f"{cmd}: нет «{rx}»"; break
                        if err: break
                        continue
                    if cmd.startswith("@udp "):                  # датаграмма с хозяина программе в гостевой (hostfwd udp)
                        port, msg = cmd[5:].split(None, 1)
                        s_ = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s_.settimeout(10)
                        try:
                            s_.sendto(msg.encode(), ("127.0.0.1", int(port))); data, _ = s_.recvfrom(2048)
                            log += f"[HOST] udp reply '{data.decode(errors='replace')}'\n".encode()
                        except Exception as e:
                            log += f"[HOST] udp error {e}\n".encode()
                        s_.close()
                        part = log[start:].decode(errors="replace")
                        for rx in must:
                            if not re.search(rx, part): err = f"{cmd}: нет «{rx}»"; break
                        if err: break
                        continue
                    if cmd.startswith("@shot "):
                        ppm = os.path.abspath(os.path.join(d, cmd[6:] + ".ppm"))
                        q.cmd("screendump", filename=ppm); time.sleep(0.5)
                        if os.path.exists(ppm):
                            w, h, colors = ppm_to_png(ppm, ppm[:-4] + ".png"); os.unlink(ppm)
                            if sc.get("shot_size") and ((w, h) != sc["shot_size"] or colors < sc.get("shot_min_colors", 8)):
                                err = f"снимок {cmd[6:]}: {w}x{h}, цветов {colors} - экран не нарисован"; break
                        else: err = f"снимок {cmd[6:]} не получен"; break
                        continue
                    if cmd.startswith("@tap "):
                        x, y = (int(v) for v in cmd[5:].split())
                        ev = [{"type": "abs", "data": {"axis": "x", "value": x}}, {"type": "abs", "data": {"axis": "y", "value": y}}]
                        q.cmd("input-send-event", events=ev)
                        q.cmd("input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": True}}])
                        q.cmd("input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": False}}])
                        pump(0.5); continue
                    if cmd.startswith("@key "):
                        q.cmd("send-key", keys=[{"type": "qcode", "data": cmd[5:]}]); pump(0.5); continue
                    if cmd.startswith("@type "):                 # набор без Enter в конце
                        for ch in cmd[6:]:
                            q.cmd("send-key", keys=[{"type": "qcode", "data": QCODE.get(ch, ch)}]); time.sleep(0.05)
                        pump(0.3); continue
                    if cmd.startswith("@keys "):
                        for ch in cmd[6:] + "\r":
                            q.cmd("send-key", keys=[{"type": "qcode", "data": QCODE.get(ch, ch)}]); time.sleep(0.05)
                    else:
                        for ch in cmd + "\r":
                            p.stdin.write(ch.encode()); p.stdin.flush(); time.sleep(0.01)
                    end = time.time() + sc.get("timeout", 60)
                    while time.time() < end:                 # ждать, пока сбудется всё нужное
                        part = log[start:].decode(errors="replace")
                        if all(re.search(rx, part) for rx in must) or re.search(r"RESULT: FAIL|exception on core", part): break
                        pump(0.3)
                    pump(0.5)
                    part = log[start:].decode(errors="replace")
                    for rx in must:
                        if not re.search(rx, part): err = f"{cmd}: нет «{rx}»"; break
                    if err: break
            if not err:
                text = log.decode(errors="replace")
                forbid = [x for x in NO_ERR if not (sc.get("fault") and x == r"exception on core") and x not in sc.get("allow", [])]
                forbid += sc.get("forbid", [])
                for rx in forbid:
                    if re.search(rx, text): err = f"в журнале «{rx}»"; break
                if not err and sc.get("shot_compare"):
                    a, b = [os.path.join(d, name + ".png") for name in sc["shot_compare"]]
                    if open(a, "rb").read() == open(b, "rb").read():
                        err = "экран консоли не изменился после команды с клавиатуры"
            if not err and sc.get("driver_recipe"):
                # The guest has powered off, so the disk contents are stable.
                try:
                    pkg = subprocess.check_output(["tools/kfstool", img, "cat", "/drv/rl.kdrv"], timeout=10)
                    if len(pkg) < 8:
                        raise ValueError("short package")
                    magic, fmt, off = struct.unpack_from("<4sHH", pkg)
                    elf = pkg[off:]
                    if (magic, fmt, off) != (b"KDRV", 1, 136) or len(elf) < 64 or elf[:6] != b"\x7fELF\x02\x01":
                        raise ValueError("invalid KDRV v1 / ELF64 LE header")
                    if struct.unpack_from("<H", elf, 18)[0] != 183:   # EM_AARCH64
                        raise ValueError("ELF e_machine is not AArch64")
                    log += b"[HOST] guest-built KDRV contains an AArch64 ELF64 (EM_AARCH64)\n"
                except (ValueError, subprocess.SubprocessError) as exc:
                    err = f"проверка собранного KDRV: {exc}"
    finally:
        p.kill(); p.wait()
        open(os.path.join(d, "serial.log"), "wb").write(log)
        for im in ("disk.img", "flash.img"):
            if os.path.exists(os.path.join(d, im)): os.unlink(os.path.join(d, im))
        dbg = os.path.join(d, "qemu-debug.log")
        if os.path.exists(dbg):                     # начало журнала исключений QEMU - самое ценное, остальное - тики
            with open(dbg, "rb") as f: head = f.read(200000)
            with open(dbg, "wb") as f: f.write(head)
    res = {"name": sc["name"], "ok": err is None, "error": err, "seconds": round(time.time() - t0, 1)}
    json.dump(res, open(os.path.join(d, "result.json"), "w"), ensure_ascii=False)
    print(("OK  " if res["ok"] else "FAIL"), sc["name"], res["seconds"], "с", err or "", flush=True)
    # Optional host-only progress for the retaining runner, never guest log text.
    if os.environ.get("KIRA_COLLECT_ARM64_PROGRESS") == "1":
        state = "OK" if res["ok"] else "FAIL"
        print(f"KIRA_ARM64_RESULT {state} {sc['name']} {res['seconds']:.1f}", flush=True)
    return res["ok"]


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "ci-out"
    ok = all([run(s, out) for s in SC])
    sys.exit(0 if ok else 1)
