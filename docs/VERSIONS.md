# Версии разработки KIRA OS

Номера `dev-ГГГГ.ММ.ДД.N` обозначают проверяемые контрольные точки `main`, а не релизы. Для воспроизведения используйте полный SHA из строки версии, не текущее состояние ветки. Номер не переносится на другой коммит. Не присваивайте версию непроверенному дереву: сначала CI общего PR, затем слияние, затем запись SHA и ссылок на CI. Публикация релиза проходит отдельно по [релизным критериям](RELEASE_GAPS.md).

## dev-2026.12.19.4

- Код в `main`: [`4d939f1eb7bf37fddb45452ee2e757177ae6a3ca`](https://github.com/Masuku4129/kira_os_/commit/4d939f1eb7bf37fddb45452ee2e757177ae6a3ca); файлы идентичны проверенному дереву `4dd2d35ca0a52ee31ba4f68a635c23ddd000f6bc`.
- [PR #194](https://github.com/Masuku4129/kira_os_/pull/194), [CI до слияния](https://github.com/Masuku4129/kira_os_/actions/runs/50519214219): 21 успешная задача, 2 условных пропуска упаковки. [CI после слияния](https://github.com/Masuku4129/kira_os_/actions/runs/50522298901).
- Инвентаризация SMMUv3 отвергает окно регистров, пересекающее память загрузки, ядро, модули, кадровый буфер или DTB. Хостовые проверки границ и штатная загрузка ARM64 QEMU прошли. Проверка не отображает MMIO и не разрешает DMA.

## dev-2026.12.19.3

- Код в `main`: [`c6eca4edcf882cb5616c21b37993809f29708d01`](https://github.com/Masuku4129/kira_os_/commit/c6eca4edcf882cb5616c21b37993809f29708d01). Файлы идентичны проверенному дереву `004d1a862dade4bea4f325a7834c25f752a6a8d8`.
- [PR #193](https://github.com/Masuku4129/kira_os_/pull/193), [CI до слияния](https://github.com/Masuku4129/kira_os_/actions/runs/50516377649): 21 успешная задача, 2 условных пропуска упаковки. [CI коммита в main](https://github.com/Masuku4129/kira_os_/commit/c6eca4edcf882cb5616c21b37993809f29708d01/checks).
- ARM64 отклоняет неоднозначное или некорректное окно регистров SMMUv3. ARM64 QEMU подтвердил инвентаризацию и работу записи, запрещающей доступ. Физические устройства, отображение этого ресурса и разрешение DMA не проверялись.

## dev-2026.12.19.2

- Код в `main`: [`63fce9f1ce66f8fb39baf7478256ef58687302df`](https://github.com/Masuku4129/kira_os_/commit/63fce9f1ce66f8fb39baf7478256ef58687302df), без различий в файлах с проверенным деревом [`a7dd41577f27df6dfa818c76d7779d5adebf5e15`](https://github.com/Masuku4129/kira_os_/commit/a7dd41577f27df6dfa818c76d7779d5adebf5e15).
- [PR #192](https://github.com/Masuku4129/kira_os_/pull/192), [прошедший CI](https://github.com/Masuku4129/kira_os_/actions/runs/50514826469), [CI после слияния](https://github.com/Masuku4129/kira_os_/actions/runs/50516099086).
- Образы x86‑64 для QEMU, обновления x86‑64 и ARM64 для QEMU теперь получают [манифест сборки](BUILD_PROVENANCE.md) с точным SHA исходного checkout и контрольными суммами файлов. Перед x86 QEMU CI сверяет комплект образов. Код ядра и релизная политика не изменились.

## dev-2026.12.19.1

- Код в `main`: [`90e538a6dd1588733df6be477dd45a40eefa0c30`](https://github.com/Masuku4129/kira_os_/commit/90e538a6dd1588733df6be477dd45a40eefa0c30). Точное проверенное дерево: [`94a16c22dac9e6ba528ff923210b21f6927d7560`](https://github.com/Masuku4129/kira_os_/commit/94a16c22dac9e6ba528ff923210b21f6927d7560). После слияния GitHub не показывает различий файлов между этими SHA.
- Объединение: [#191](https://github.com/Masuku4129/kira_os_/pull/191) включает #188, #189 и #190, история коммитов сохранена.
- [Интеграционный CI](https://github.com/Masuku4129/kira_os_/actions/runs/50512376530): 21 задача прошла, 2 условных задачи упаковки пропущены. [CI после слияния](https://github.com/Masuku4129/kira_os_/actions/runs/50514364158) отслеживается отдельно.
- Изменения: сохранение подтверждённого разрешения VirtIO и откат, консольный и графический запуск, выбор режима в запасном GRUB, текстовый экран ARM64; защитные проверки VirtIO, VT-d и очереди SMMUv3. [Локальная матрица](INTEGRATION_RUNDOWN_2026-12-19.md).
- Ограничения: не релиз; физический GPU, 3D, доступ GPU к памяти через ARM64 SMMUv3 и отдельный GPU KDRV не подтверждены.
