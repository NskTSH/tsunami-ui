# История разработки Qt-приложения NskTSH

Актуальное состояние по модулям и дальнейшая очередь работ на **2026-11-06**:
[UI_ROADMAP.md](UI_ROADMAP.md). Точки входа в код и тесты:
[UI_CODE_MAP.md](UI_CODE_MAP.md).

Ниже сохранены исходный аудит Q0–Q6 и журналы последующих инкрементов.
Их статусы, номера строк и количества тестов относятся к указанным историческим
snapshot. Они не являются общей декларацией текущей production-готовности;
границы подтверждённых проверок и открытой приёмки перечислены в новом roadmap.

Дата аудита и реализации: 2026-09-22. Статус: **Q0–Q5 закрыты на уровне реализации и локальной проверки; Q6 закрыт в репозитории и свежем ZIP, внешняя приёмка остаётся открытой**.

Текущий порядок закрытия:

1. Выполнено: отменяемое чтение ASC/Z и пакетов, асинхронные кадры, лимиты памяти и измерение; producer временной серии.
2. Выполнено: schema 4 проекта, preflight и история/restart, мареографы, береговой контракт и формы RunConfig.
3. Выполнено: синхронизация окон, сравнение, профили и экспорт, инструменты карты и Undo/Redo.
4. Выполнено: общая Release-сборка, 24/24 CTest, Qt/producer/consumer и видео, визуальный контроль.
5. Выполнено: свежий ZIP, статический аудит и пять изолированных packaged smoke. Внешние пункты: чистая Windows и пользовательский пилот; подпись и публикация отдельно.

Итог: канонические CPU и UI Release-сборки PASS; два producer-теста PASS; 24/24 UI CTest PASS, включая реальный CPU→Qt producer/consumer и FFmpeg/ffprobe. Измерение 32 кадров 1024×1024 при кэше 32 MiB прошло; свежий ZIP PASS. Команды и границы evidence приведены в разделе 5.

Разделы 1–3 сохраняют исходный аудит до реализации Q0, включая тогдашние номера
строк и результаты проверок. Журналы Q0/Q1 в разделе 4 фиксируют соответствующие
инкременты: формат schema 2 из Q0 расширен до schema 3 в Q1. Исторические номера
строк и результаты не заменяют проверку текущей реализации.

Цель следующего этапа — надёжный пользовательский цикл: подготовить сценарий,
сохранить проект, проверить входы, запустить расчёт, открыть результат и исследовать
его в согласованных карте, профиле и временных графиках.

## 1. Область и проверка состояния

- Основной проект: `tsunami-ui`, Qt 6 Widgets / C++20.
- UI использует соседний `tsunami-core`, а расчёт запускает через внешние
  `tsunami-config`, `tsunami-run` и backend. Численную семантику оставляем в этих
  компонентах; в Qt добавляем представление, редактирование и диагностику.
- На начало аудита UI: `master`, HEAD `c147b7d`, рабочая копия чистая,
  6 локальных коммитов сверх `origin/master` по локальным Git refs.
- `tsunami-core` был чистым; в `tsunami-simulator` есть значительный текущий WIP.
  Исходники симулятора прочитаны в их рабочем состоянии. Перед межрепозиторной
  реализацией нужно повторно сверить соответствующие producer/consumer contracts.
- Исходники приложения и симулятора в этом проходе не изменялись. Добавлен этот
  план. Старые результаты дорожной карты не считаются сегодняшней проверкой.

Проверено локально:

```powershell
# Из tsunami-ui, существующее каноническое дерево сборки:
cmake --build --preset windows-msvc-x64-release

ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -R '^(TsunamiUiContractTests|PortableReleaseVerifierTests|AppLocalRuntimeAuditTests)$' `
  --output-on-failure --timeout 120

# Повтор только теста, остановившегося на окружении PowerShell:
$env:PSModulePath = 'C:\Windows\System32\WindowsPowerShell\v1.0\Modules'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -R '^PortableReleaseVerifierTests$' --output-on-failure --timeout 120
```

Результат:

| Проверка | Фактический результат |
|---|---|
| Инкрементальная Release-сборка | PASS, exit 0; использован существующий preset/cache |
| Статический аудит зависимостей | PASS: 37 PE, 411 imports, 123 app-local, 288 system, 0 unresolved |
| `TsunamiUiContractTests` | PASS, 0.42 s |
| `AppLocalRuntimeAuditTests` | PASS, 4.04 s |
| `PortableReleaseVerifierTests` | Первоначально ошибка `Get-FileHash` в дочернем PowerShell; после process-local выбора системных модулей PASS, 10 проверок, 12.74 s |

Последний повтор менял только окружение дочернего процесса. Исходники тестов и
системные настройки не менялись. Выбранные три теста в итоге прошли, но это не
полный CTest-прогон: renderer tests, packaged runtime smoke, интерактивный UX,
новый расчёт и установка на чистую машину в этом аудите не выполнялись.

## 2. Что уже реализовано

| Область | Наличие в текущем коде | Точки входа |
|---|---|---|
| Рабочее окно | Карта, dock-панели Layers/Parameters/Profile/Coast/Timeline/Simulation, восстановление layout | `src/ui/MainWindow.cpp:273`, `src/ui/MainWindow.cpp:306` |
| Документ и несколько окон | New/Open/Save/Save As/Recent/New Window; общий Project, отдельные состояния видов; атомарная запись документа | `src/ui/MainWindow.cpp:116`, `src/model/Project.cpp:111`, `src/model/WorkspaceDocument.h:51` |
| Карта и слои | ASC/Z, карта-подложка, поля eta/eta_max/u/v/bathymetry, порядок, видимость, opacity, palette, range и blend | `src/ui/MainWindow.cpp:559`, `src/model/Project.cpp:307`, `src/ui/GridViewerWidget.cpp:619`, `src/ui/MainWindow.cpp:392` |
| Параметры | Редактор основных .par-полей, источников, границ, координат, шагов и оценки CFL | `src/ui/ParameterEditorWidget.cpp:90`, `src/ui/ParameterEditorWidget.cpp:207` |
| Анализ | Проигрыватель кадров, профиль по строке/столбцу, выделение области, береговая гистограмма | `src/ui/AnimationPlayer.cpp:18`, `src/ui/ProfileTool.cpp:14`, `src/ui/CoastHistogramTool.cpp:154` |
| Запуск | Неизменяемый RunRequest V6, snapshot параметров, внешние config/runner/backend, ограничения ресурсов и checkpoints | `src/model/RunRequest.h:18`, `src/ui/SimulationRunnerWidget.cpp:301` |
| Жизненный цикл | Постоянная очередь и история, последовательный dispatch, отмена, recovery/reattach, телеметрия и проверка terminal manifest | `src/ui/SimulationRunnerWidget.cpp:610`, `src/ui/SimulationRunnerWidget.cpp:695`, `src/ui/SimulationRunnerWidget.cpp:771`, `src/ui/SimulationRunnerWidget.cpp:869` |
| Поддержка и поставка | Диагностический bundle, crash dumps, ZIP/MSI, проверка runtime/checksums/SBOM, Windows CI | `src/ui/MainWindow.cpp:225`, `src/app/CrashDumpHandler.cpp`, `CMakeLists.txt:311`, `.github/workflows/windows-ui.yml:41` |

Наличие этих компонентов не означает, что все пользовательские переходы между
ними уже согласованы. Существующие очередь, слои и многооконность нужно развивать,
а не создавать повторно.

## 3. Разрывы, определяющие порядок работ

### A. Сохранение проекта может потерять изменения параметров

Изменение `ParameterSet` делает проект dirty (`src/model/Project.cpp:59`), но
`Project::saveProject` пишет только WorkspaceDocument и сбрасывает dirty
(`src/model/Project.cpp:111`, `src/model/Project.cpp:141`). Документ хранит путь
к .par (`src/model/WorkspaceDocument.h:61`); при открытии этот файл читается заново
(`src/model/Project.cpp:94`). `MainWindow::saveCurrentProject` не сохраняет
ParameterSet (`src/ui/MainWindow.cpp:461`).

Следствие по чтению кода: изменить dt/источник → Save Project → закрыть/открыть
может вернуть значения из прежнего .par. Воспроизводящий тест в этом аудите не
добавлялся; он должен стать первым тестом реализации Q0.

Также `loadProject` не проверяет результаты загрузки .par/сетки
(`src/model/Project.cpp:94`), а Open/Save .par обновляют путь независимо от успеха
операции (`src/ui/MainWindow.cpp:170`, `src/ui/MainWindow.cpp:188`;
`src/ui/ParameterEditorWidget.cpp:371`). Числовые ячейки источника разбираются
без проверки успешности преобразования (`src/ui/ParameterEditorWidget.cpp:329`).

### B. Карта, активный результат и временные инструменты требуют общей модели выбора

Workspace-карта берёт поле по `datasetId` (`src/ui/MainWindow.cpp:422`), тогда
как Timeline/Profile/Coast работают через отдельный `results_` и `frame(timestep)`
(`src/ui/MainWindow.cpp:546`, `src/ui/GridViewerWidget.cpp:1032`). Нужно явно
согласовать выбранные запуск, поле и время, а также probe и легенду.

Наличие проигрывателя не гарантирует полную анимацию production-пакета:
`../tsunami-simulator/simulation-cpu/src/LegacyMacCormackBackend.cpp:57`
индексирует финальные поля и gauge series; временная последовательность снимков
в этом `BuildResultIndex` не перечисляется.

### C. Доступный из Qt расчётный сценарий уже возможностей backend

`RunRequest` допускает только `maccormack` (`src/model/RunRequest.cpp:64`) и
передаёт `propagation_only`/`float64` (`src/model/RunRequest.cpp:186`). В запросе
нет настройки gauges, полного coastal config и `--restart-from`. Большая часть
политик запуска задана defaults (`src/model/RunRequest.h:31`), а не формой.

Автообнаружение инструментов и доступность кнопки опираются на наличие файлов
(`src/model/InstalledToolchainDiscovery.cpp:18`,
`src/ui/SimulationRunnerWidget.cpp:987`). Совместимость выбранного набора должна
проверяться до помещения задачи в очередь.

### D. Береговой результат требует изменения producer и consumer

Qt строго требует `result_index` (`src/model/TerminalResultIndex.cpp:66`).
В текущем `../tsunami-simulator/MacCormackSimulation/LegacyCoastalFvBackend.cpp`
этот артефакт не публикуется. Его final state представлен специальными записями
ячеек (`LegacyCoastalFvBackend.cpp:3560`), а поддержанный raster contract Qt —
двумерная матрица (`src/model/TerminalResultIndex.cpp:183`).

Поэтому одного добавления имени `result_index` недостаточно: нужно согласовать
формат полей, геопривязку и временные ряды. Строгую проверку размеров, чисел,
версий и контрольных сумм сохраняем.

## 4. Последовательность реализации

Q0 завершён в рабочей копии; Q1 выполняется, пункты Q2–Q6 остаются открытыми. Это рекомендуемые
инкременты, без обещания сроков до уточнения форматов и измерения типичных данных.

### Q0 / P0 — надёжный документ и ввод

- [x] Определить документ как владельца редактируемого состояния. Предпочтительный
  вариант: versioned snapshot параметров внутри проекта, .par как импорт/экспорт
  и отдельно материализуемый снимок запуска. Миграция V1 сохраняет совместимость.
- [x] Сбрасывать dirty только после сохранения всего состояния; ошибка записи
  оставляет изменения и прежний путь доступными.
- [x] Сделать загрузку параметров транзакционной; возвращать результат Open/Save
  .par; показывать отсутствующие/испорченные зависимости и предлагать перепривязку.
- [x] Проверять числа, диапазоны и единицы источников; проверить round-trip всех
  поддержанных типов .par. Ошибочный текст не должен превращаться в ноль.
- [x] Разделить оценку CFL в редакторе и окончательный preflight solver;
  предупреждения должны учитывать выбранную систему координат и входную сетку.

Файлы: `src/model/Project.*`, `WorkspaceDocument.*`, `ParameterSet.*`,
`src/ui/MainWindow.*`, `ParameterEditorWidget.*`, соответствующие tests.

Приёмка: изменение dt и источника переживает Save/Close/Open; Cancel при закрытии
сохраняет окно и состояние; отказ записи не очищает dirty; отсутствующий файл
показывается как явная проблема; два окна видят одни и те же параметры.

**Выполнено 2026-09-22:**

- Workspace schema 2 хранит полный versioned snapshot параметров. Save Project
  атомарно сохраняет текущие значения; V1 и старый четырёхпутевой документ
  импортируют `.par` при миграции. Относительные ссылки разрешаются от каталога
  проекта (`src/model/WorkspaceDocument.h:73`, `src/model/Project.cpp:80`,
  `src/model/Project.cpp:167`).
- Недоступные legacy-параметры требуют явного восстановления, чтобы Save не
  заменил их defaults. Добавлены предупреждение и Repair Project Inputs.
  Неразрешённые входы блокируют новый запуск; история и отмена существующего
  расчёта остаются доступны (`src/ui/MainWindow.cpp:534`,
  `src/ui/SimulationRunnerWidget.cpp:134`).
- Импорт `.par` проверяет структуру до legacy-parser и публикует параметры
  целиком после успеха; экспорт использует атомарную запись и полную точность
  double. Проверены версии 1.0.0/1.1.0/1.2.0 и их числовые aliases. Поддержанный
  core тип источника — ellipsoidal, type 0; остальные получают явный отказ
  (`src/model/ParameterSet.cpp:134`, `tests/ParameterSetTests.cpp:233`).
- Редактор отвергает неверный текст/нечисловые значения и недопустимые радиусы,
  сохраняя прежнее значение. Оценка CFL использует загруженные глубины либо явно
  помеченную ручную оценку; сферические и переменные метрики оставлены solver
  (`src/ui/ParameterEditorWidget.cpp:415`, `tests/WorkspaceRendererTests.cpp:480`).
- Синхронный и фоновый импорт ASC/Z проверяют размеры, прямоугольность и конечность
  чисел; отказ не заменяет текущую сетку. NoData учитывается после смены знака.
  Фоновый loader корректно переживает закрытие целевого объекта и ждёт завершения
  потока при уничтожении (`src/model/GridDataset.cpp:170`,
  `src/io/AsyncGridLoader.cpp:22`, `tests/GridDatasetTests.cpp:246`).

Первый regression-тест воспроизвёл потерю dt до исправления: после Save/Open
получалось 0.5 вместо 0.12345678901234566. После исправления этот сценарий и
сохранение источника проходят (`tests/ProjectPersistenceTests.cpp:51`).
Проверены также отказ записи, миграция, пропавшие входы, два редактора общего
Project и Cancel/Save при закрытии последнего окна
(`tests/WorkspaceRendererTests.cpp:439`, `tests/WorkspaceRendererTests.cpp:527`).

Выполненные команды из `tsunami-ui`:

```powershell
$env:QT_ROOT_DIR = 'D:\Qt\6.11.0\msvc2022_64'
cmake --preset windows-msvc-x64
cmake --build --preset windows-msvc-x64-release
# После последних дополнений widget-тестов:
cmake --build --preset windows-msvc-x64-release --target TsunamiUiWorkspaceRendererTests
$env:PSModulePath = 'C:\Windows\System32\WindowsPowerShell\v1.0\Modules'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -R '^(TsunamiUi(Contract|ProjectPersistence|ParameterSet|GridDataset|WorkspaceRenderer)Tests|PortableReleaseVerifierTests|AppLocalRuntimeAuditTests)$' `
  --output-on-failure --timeout 120
```

| Проверка Q0 | Результат |
|---|---|
| Configure и Release build, строгие предупреждения | PASS, exit 0 |
| Post-build статический аудит runtime | PASS: 40 PE, 452 imports, 138 app-local, 314 system, 0 unresolved |
| Contract / ProjectPersistence / ParameterSet / GridDataset | 4/4 PASS |
| WorkspaceRenderer, включая действия редактора и закрытие | PASS, offscreen, изолированные settings и app-data identity |
| PortableReleaseVerifier / AppLocalRuntimeAudit | 2/2 PASS |
| Итог выбранного CTest-прогона | **7/7 PASS, 22.71 s, exit 0** |

Локальный журнал: `out/build/windows-msvc-x64/Testing/Temporary/LastTest.log`.
Обычный UI, новый solver run, packaged runtime smoke и установка не запускались.
Изменены только `tsunami-ui` и этот план; core и текущий WIP симулятора не менялись.

Оставшиеся ограничения загрузки: legacy grid readers core используют узкие пути,
поэтому Unicode-путь к ASC/Z может быть отклонён. Проверка и legacy-чтение пока
выполняются в два прохода; прерывание посреди большого чтения не реализовано,
и закрытие loader может ждать его окончания. Эти улучшения входят в Q1 ниже.

### Q1 / P1 — единый выбранный результат и время

- [x] Ввести состояние выбора result package / field / time для каждого вида.
- [x] Подключить к нему карту, легенду, cursor probe, профиль, береговой анализ
  и Timeline. Сохранять независимость нескольких окон.
- [x] Показывать физическое время и единицы из метаданных; отдельно обозначать
  итоговые максимумы и мгновенные поля.
- [x] Поддержать в consumer последовательность индексированных кадров выбранного
  поля; для единственного кадра и итогового максимума явно показывать ограничение.
- [x] Согласовать и реализовать публикацию полной последовательности временных
  снимков в producer. Текущий `LegacyMacCormackBackend.cpp:57` индексирует
  итоговые поля; готовность consumer на fixture не закрывает этот пункт.
- [x] Проверить потребление памяти на больших пакетах. LRU/prefetch уже есть,
  admission теперь ограничивает промежуточный cache в процессе чтения, а timestep
  и dataset-ID используют один LRU. Это лимит числа кадров, не байтов; прежний
  cache, буферы парсинга и кадры окон могут сосуществовать. Перенести длительную проверку из UI-потока
  с прогрессом/отменой и ограниченным пиком памяти, сохранив строгий допуск пакета.
- [x] Устранить зависимость загрузки ASC/Z от narrow-path legacy API, проверить
  Unicode-пути. Согласовать однопроходное чтение с проверкой и отменой длительного
  ввода, чтобы закрытие не ожидало окончания большого файла.

Файлы: `Project.*`, `ResultDataset.*`, `TerminalResultIndex.*`, `MainWindow.*`,
`GridViewerWidget.*`, `GridScene.*`, `AnimationPlayer.*`, `AsyncResultLoader.*`;
producer: `LegacyMacCormackBackend.cpp` и контракт индекса результатов.

Приёмка: два запуска с заведомо разными полями/временами; переключение слоя
согласованно меняет значения карты, probe и графика; play/seek работают по
индексированным кадрам; повторное окно использует общие данные; отмена загрузки
не публикует частичный dataset. Размер нагрузочной fixture и RAM-бюджет фиксируются
до тестирования, после измерения пользовательских данных.

**Инкремент Q1, 2026-09-22 — выбор и анализ результата:**

- Workspace schema 3 сохраняет `result_selection` отдельно в каждом view:
  слой определяет пакет/поле, dataset ID задаёт точный индексированный кадр.
  V1/V2 мигрируют; embedded-параметры Q0 сохраняются. Удаление выбранного слоя
  или его группы очищает ссылку (`src/model/WorkspaceDocument.h:82`,
  `src/model/WorkspaceDocument.cpp:378`).
- `ResultDataset` сохраняет тип поля, единицы, физическое время и пространственные
  метаданные. В серию попадают только совместимые поля; повторные шаги и обратное
  время отвергаются. Максимум и батиметрия остаются статическими. Timestep и
  dataset ID обращаются к одному cache (`src/model/ResultDataset.cpp:277`,
  `src/model/ResultDataset.cpp:285`).
- Выбранный frame подставляется в соответствующий слой карты, легенду, probe и
  профиль. Береговой анализ допускает elevation/max и очищается для скорости.
  Другие видимые слои сохраняют порядок/прозрачность/blend; подпись явно указывает,
  к какому выбранному полю относятся легенда и анализ
  (`src/ui/MainWindow.cpp:424`, `src/ui/AnimationPlayer.cpp:108`).
- Исправлен alias общего current-results: после загрузки B запрос A проверяет
  фактический источник и возвращает A, а не изменённый объект B
  (`src/model/Project.cpp:522`). Отдельный текстовый файл открывается как локальный
  preview окна и не заменяет общий пакет; единицы/время для него неизвестны.
- Добавлены `ResultDatasetTests` (6 сценариев) и `ResultSelectionTests` (9 сценариев):
  два пакета с различными значениями, sparse-кадры 5/25 при 1.25/8.5 s, eta/u/max,
  независимые окна, Save/Open, скрытие/удаление, неверный выбор, cache alias,
  реальное событие cursor probe, обратная связь playback и standalone preview.
  Основная fixture — 2×2, 6 полей; она проверяет согласованность, а не RAM-бюджет
  большого production-пакета (`tests/ResultSelectionTests.cpp:215`,
  `tests/ResultDatasetTests.cpp:127`).

Проверено после последних исправлений standalone preview:

```powershell
cmake --build --preset windows-msvc-x64-release
$env:PSModulePath = 'C:\Windows\System32\WindowsPowerShell\v1.0\Modules'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -R '^(TsunamiUi(Contract|ProjectPersistence|ParameterSet|GridDataset|ResultDataset|WorkspaceRenderer|ResultSelection)Tests|PortableReleaseVerifierTests|AppLocalRuntimeAuditTests)$' `
  --output-on-failure --timeout 120
```

| Проверка инкремента Q1 | Результат |
|---|---|
| Canonical CMake configure и финальная Release-сборка | PASS, exit 0 |
| Post-build статический аудит runtime | PASS: 43 PE, 487 imports, 154 app-local, 333 system, 0 unresolved |
| Contract / ProjectPersistence / ParameterSet / GridDataset / ResultDataset | 5/5 PASS |
| WorkspaceRenderer / ResultSelection | 2/2 PASS, offscreen с изолированными settings/app-data identity |
| PortableReleaseVerifier / AppLocalRuntimeAudit | 2/2 PASS |
| Финальный выбранный CTest-прогон | **9/9 PASS, 25.20 s, exit 0** |
| `git diff --check` | PASS |

Текущий локальный журнал: `out/build/windows-msvc-x64/Testing/Temporary/LastTest.log`.
Проверка курсора посылает mouse event и сравнивает `cellHovered` с выбранной
скоростью; шаг playback сохраняет воспроизведение после обратной связи view.
Standalone preview проверен в двух окнах, включая отказ некорректного файла и
возврат к тому же сохранённому кадру (`tests/ResultSelectionTests.cpp:479`,
`tests/ResultSelectionTests.cpp:521`, `src/ui/GridViewerWidget.cpp:668`).

Обычный UI, solver run и packaged runtime smoke не запускались. Изменения только
в `tsunami-ui`; core и текущий WIP симулятора не менялись. Q1 целиком пока не закрыт:
публикация временных снимков producer, асинхронный admission с прогрессом/отменой,
измерение пиковой памяти и Unicode/отмена чтения сеток остаются открытыми.

### Q2 / P1 — подготовка запуска и полезная история

- [x] Добавить сохраняемый профиль: output intervals, velocity/bathymetry output,
  checkpoints, CFL, память, staging, timeout и выбранный набор инструментов.
- [x] Вызвать штатные validate/dry-run backend toolchain; показать эффективную
  конфигурацию, ошибки и совместимость до очереди. Не копировать валидатор в Qt.
- [x] Дать истории действия «Открыть результат», «Показать входы и диагностику»,
  «Повторить с изменениями».
- [x] Добавить численное продолжение через `--restart-from`: новый RunRequest,
  новый выходной каталог, ссылка на проверенный родительский пакет/checkpoint.
  Это отдельная функция от существующего reattach к живому процессу.
- [x] Ясно показать политику закрытия приложения во время расчёта. Текущий
  destructor отменяет/завершает дочерний процесс (`SimulationRunnerWidget.cpp:230`);
  сохранённая история не равнозначна фоновому выполнению после нормального закрытия.

Точки backend: `../tsunami-simulator/simulation-config/src/ConfigCli.cpp:39`,
`../tsunami-simulator/simulation-cpu/src/TsunamiRunMain.cpp:76`.
Файлы Qt: `RunRequest.*`, `RunCatalog.*`, `SimulationRunnerWidget.*`,
`InstalledToolchainDiscovery.*`, документ профиля.

Приёмка: preflight отклоняет несовместимый набор; пользовательский профиль
переживает переоткрытие; повтор создаёт новый run id; продолжение проверяет
совместимость checkpoint; состояния очереди, отмены и завершения остаются честными.

### Q3 / P1 — мареографы и временные графики

- [x] Ставить/редактировать/импортировать контрольные точки на карте и сохранять
  их в проекте как vector layer.
- [x] Передавать точки и период наблюдений в конфигурацию. Backend уже принимает
  `--gauge ID:X:Y` (`../tsunami-simulator/simulation-config/src/ConfigCli.cpp:54`).
- [x] Реализовать отдельную модель gauge series и панель графиков. Сейчас
  `ResultDataset` пропускает non-raster datasets (`src/model/ResultDataset.cpp:60`);
  тип `VectorGauges` в документе сам по себе не даёт пользовательский инструмент.
- [x] Сначала поддержать имеющийся ряд eta(t), затем другие величины при наличии
  соответствующего producer contract; выбор нескольких точек и CSV-экспорт.

Приёмка: поставить две точки → сохранить/открыть → короткий расчёт → графики
совпадают с принятым CSV, показывают время/единицы/run id; порченые данные отвергаются.

### Q4 / P1 для береговых задач — подключение современных сценариев

- [x] Сначала определить и реализовать береговой result contract: поля, сетка,
  координаты/vertical datum, wet/dry и gauge series; при необходимости producer
  публикует дополнительные совместимые визуализационные артефакты.
- [x] Открывать, проверять и запускать существующий канонический RunConfig.
  Сохранить `.par` как поддержанный путь импорта.
- [x] Затем добавить формы coastal patch/data, вложенных областей, граничных
  данных и urban drag; визуально показывать геометрию/разрешение сетки.
- [x] Ввести выбор профиля CPU/CUDA/solver только для комбинаций, реально
  поддержанных toolchain и его политикой допуска. Исследовательский режим должен
  иметь явный статус; новая кнопка не является научной приёмкой модели.
- [x] При подключении GeoTIFF/других входов использовать возможности core и
  канонической конфигурации, согласовав CRS, единицы, NoData и datum с картой.

Зависимости: Q0, Q1, Q2; модели gauges из Q3 используются повторно.
Это совместная задача `tsunami-simulator` + `tsunami-ui`.

Приёмка: небольшой реальный береговой расчёт проходит путь RunConfig → runner →
manifest/index → корректные поля и графики в Qt. Проверяется отказ на несовместимом
формате. Получение изображения само по себе не доказывает численную валидацию.

### Q5 / P2 — сравнение и экспорт для исследования

- [x] Синхронизация pan/zoom/time нескольких видов, общий диапазон легенды;
  поля синхронизации в документе уже есть (`WorkspaceDocument.h:42`).
- [x] Сопоставление A/B, разность полей и наложение профилей. Сначала одинаковые
  сетка/CRS/время; перенос между разными сетками — отдельная явно заданная операция.
- [x] CSV профиля/берега/точек; PNG/SVG/PDF графика и карты с легендой, единицами,
  временем, именем поля и run id; видео после надёжной временной серии Q1.
- [x] Источники на карте, произвольная линия профиля, аннотации и Undo/Redo —
  следующий инкремент поверх устойчивого документа.

Приёмка: контрольное A−A равно нулю; несопоставимые данные не вычитаются молча;
CSV соответствует видимому графику; экспорт воспроизводит выбранные поле/время.

### Q6 / P2 — поставка и проверка рабочего места

- [ ] Проверить небольшой типичный пользовательский сценарий с человеком:
  открытие данных, настройка, сохранение, расчёт, отмена, возврат к истории, анализ.
- [x] Проверить свежий packaged runtime на текущем Windows host с пустым PATH,
  изолированным профилем и воспроизводимым составом UI/core/simulator.
- [ ] Проверить установку/обновление/удаление на чистой Windows-машине.
- [x] Определить механизм доставки обновлений и восстановления после неудачного
  обновления; существующий MSI upgrade policy не является полным update channel.
- [x] Уточнить состав notices/licensing для viewer и пакета с backend до выпуска.
  Это пункт подготовки поставки, юридический вывод в этом аудите не делался.
- [x] Устранить расхождения build/test-инструкций; сделать выбор модулей
  PowerShell воспроизводимым в среде запуска тестов.
- [x] После профильного QA убрать неиспользуемый `ResultsPanel` либо документировать
  его отдельное назначение: он не включён в текущий app target (`CMakeLists.txt:197`).

Приёмка: зафиксированный комплект собирается и проверяется на целевой машине,
проект и история переживают поддержанный upgrade, пользователь выполняет основной
сценарий по краткой инструкции. Публикация и подпись — самостоятельные действия.

## 5. Реализация всего плана и окончательная приёмка

Этот раздел описывает итоговую реализацию; журналы Q0 и первого инкремента Q1
выше являются историческими. Архитектура остаётся Qt Widgets + общий Project +
внешний runner. Состояние документа теперь schema 4, RunRequest — schema 7.

| Часть | Реализовано и проверено |
|---|---|
| Q0 | Транзакционные параметры/сетки, сохранённый snapshot, миграция старых проектов, repair inputs и честный CFL estimate |
| Q1 | QFile/Unicode, отмена и chunked progress, асинхронный admission и чтение кадров, защита от устаревших completion, LRU по байтам и количеству кадров; полная временная серия MacCormack |
| Q2 | Сохраняемый профиль, настоящий backend validate/dry-run перед очередью, effective config, диагностика, история, повтор/восстановление входов, отдельный checkpoint restart и ожидаемое завершение процессов при закрытии |
| Q3 | Точки на карте/таблица/CSV, сохранение и передача периода наблюдений, проверенные асинхронные eta(t), выбор нескольких рядов и экспорт |
| Q4 | Канонический RunConfig, формы grid/boundary/coastal/nested/urban/output, геометрия и provenance; CPU MacCormack и legacy coastal FV; семь береговых полей и согласованный datum gauge series |
| Q5 | Камера/время/легенда связанных окон, атомарный Undo/Redo, источники/аннотации/произвольная линия, проверенное A−B, профили A/B, CSV/PNG/SVG/PDF, PNG sequence и необязательный FFmpeg MP4 с физическим временем |
| Q6 | Консолидированный tsunami-cpu в ZIP, provenance schema 2 UI/core/simulator, matching Qt notices/SBOM, детерминированный PowerShell, bounded package verifier, manual update/rollback policy; неиспользуемый ResultsPanel удалён после профильных проверок |

Основные точки реализации: `src/model/Project.cpp`, `src/model/ResultDataset.cpp`,
`src/io/AsyncPackageLoader.cpp`, `src/model/RunProfile.cpp`,
`src/ui/SimulationRunnerWidget.cpp`, `src/model/GaugeSeries.cpp`,
`src/ui/GaugePanel.cpp`, `src/model/ScenarioDocument.cpp`,
`src/ui/ScenarioEditor.cpp`, `src/ui/WorkspaceMapTools.cpp`,
`src/model/ResultComparison.cpp`, `src/ui/AnalysisPanel.cpp`,
`src/ui/AnalysisExport.cpp`. Producer contract описан в
`../tsunami-simulator/docs/Ui_Result_Publication_Contract.md`.

При интеграции исправлены: транспонирование квадратных x-major растров,
северная ориентация береговых полей для обеих зарегистрированных сеток,
перевод coastal eta/gauges к абсолютному datum, нулевая инициализация глубины
MacCormack при отсутствии источников, отмена фонового берегового сканирования,
потеря незавершённого gauge-ввода при смене кадра, атомарность Undo связанных
окон и длительность хвоста неравномерной MP4-последовательности.

Измерение памяти: `out/q1-large-result-memory.json`, console model probe,
32 кадра 1024×1024 float64 (256 MiB всех decoded values, 64 MiB текстовых данных),
кэш 32 MiB, лимит одного кадра 16 MiB, 64 повторных чтения/63 cache misses.
Admission 5.789 s; retained cache 32 MiB; прирост OS peak working set
42 774 528 bytes (40.79 MiB), sampled private usage 42 446 848 bytes (40.48 MiB),
7206 samples; PASS при пороге дополнительного process/private peak 256 MiB.
Это измерение модели на синтетических данных, не обещание общего лимита RAM
для произвольного GUI-проекта или solver.

Итоговый прогон 2026-09-22:

| Проверка | Результат / evidence |
|---|---|
| CPU target `tsunami-cpu`, canonical Release | PASS |
| Producer `simulation-ui-publication` и `simulation-cpu-ui-publication` | 2/2 PASS, 6.50 s; UI publication focused checks: 0 failures |
| Qt canonical configure + Release build | PASS; `out/q0-q6-final-build.log` |
| Статический аудит build tree | PASS: 59 PE, 718 imports, 262 app-local, 456 system, 0 unresolved |
| UI CTest без дублирующего временного package-smoke | **24/24 PASS, 42.96 s**; `out/q0-q6-final-tests.log`, `out/q0-q6-final-tests.xml` |
| Подробные Qt reports | 21 suite reports, 0 skipped/failed; `out/build/windows-msvc-x64/test-reports/` |
| Настоящий CPU→Qt | MacCormack и coastal: raster 3×6, три gauge samples; оба PASS |
| Настоящий FFmpeg + ffprobe | Метки 0/0.4/1.6/2.8 s и полная длительность; отмена не публикует partial MP4; PASS |
| Визуальный offscreen QA | Выбранные velocity/units/time, карта, линия и график; `out/workspace-qa.png` (синтетический fixture, не human pilot) |
| CPack ZIP | PASS; 63 878 988 bytes, 170 files, 167 payload/checksum/SBOM entries |
| Статический аудит ZIP | PASS: 57 PE, 548 imports, 149 app-local, 399 system, 0 unresolved |
| Runtime из ZIP, пустой PATH/изолированный профиль | **5/5 PASS**: CPU config/run/maccormack help, UI release smoke и два скрытых workspace-окна |
| Рабочие копии | UI `git diff --check` PASS; `tsunami-core` чистый; существующий simulator WIP сохранён; commit/stage/push не выполнялись |

ZIP: `out/release-candidate-2026-09-22/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip`.
SHA-256: `B501CEF6FF438AEE3A107D6D6D1E5C0FA8C2E60D405299C343190F6370B7E1B0`.
Проверка: `out/release-candidate-2026-09-22/local-runtime-evidence.json`.
Это локальная неподписанная сборка текущего dirty checkout; версия 0.1.0 сохранена,
релиз не опубликован. Provenance описывает package-time sources и tool hashes.

Воспроизведение UI и package gates из `tsunami-ui`:

```powershell
$env:QT_ROOT_DIR = 'D:/Qt/6.11.0/msvc2022_64'
cmake --preset windows-msvc-x64
cmake --build --preset windows-msvc-x64-release --parallel 6
$env:QT_QPA_FONTDIR = Join-Path $env:WINDIR 'Fonts'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -E '^PortableReleaseRuntimeSmoke$' --output-on-failure `
  --output-junit D:/Data/Code/NskTSH/tsunami-ui/out/q0-q6-final-tests.xml
cpack --config out/build/windows-msvc-x64/CPackConfig.cmake `
  -C Release -G ZIP -B out/release-candidate-2026-09-22
$env:PSModulePath = Join-Path $env:WINDIR 'System32/WindowsPowerShell/v1.0/Modules'
powershell.exe -NoProfile -ExecutionPolicy Bypass `
  -File scripts/Verify-PortableRelease.ps1 `
  -PackagePath out/release-candidate-2026-09-22/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip `
  -ExpectedSha256 B501CEF6FF438AEE3A107D6D6D1E5C0FA8C2E60D405299C343190F6370B7E1B0 `
  -EvidencePath out/release-candidate-2026-09-22/local-runtime-evidence.json
```

Последний ExpectedSha256 относится именно к сохранённому ZIP, не к новому архиву
после повторного CPack. Зарегистрированный `PortableReleaseRuntimeSmoke` не
дублировался: эквивалентный CPack + verifier выполнен явно, чтобы сохранить архив
и evidence. Qt tests сохраняют файлы reports и передают текст CTest через
`tests/RunQtTest.cmake`, поэтому скрытый Windows stdout не теряет диагностику.

Ограничения приёмки:

- Q4 публикует проверенный контракт для канонического CPU MacCormack и legacy
  coastal FV. CUDA и отдельный coastal-fv-reference executable не объявлены
  готовыми GUI-профилями; получение карты не является научной валидацией solver.
- GeoTIFF и другие специальные входы передаются каноническому backend/provider;
  UI не реализует собственный GeoTIFF parser и не выдумывает CRS/datum.
- Сравнение требует одинаковых доказуемых grid/CRS/datum/field/units/time.
  Перенос данных между различными сетками не входит в этот инкремент.
- Clean Windows install/upgrade/uninstall и сценарий с человеком —
  **NOT EXECUTED**: в доступном окружении нет подготовленной целевой VM/ПК и
  участника пилота. Запрошена целевая машина. Local ZIP smoke их не заменяет.
- Подпись, публикация и юридическое одобрение распространения — отдельные
  действия, не выполнены. Правила и воспроизводимые шаги:
  `docs/RELEASE_ACCEPTANCE.md`, `docs/UPDATE_POLICY.md`.

## 6. Связь с существующей дорожной картой

`../tsunami-simulator/docs/PRODUCTION_ROADMAP.md:1213` описывает уже выполненный
P10 для документа/слоёв/окон; исторические проверки приведены на строке 1248.
Одновременно строка 398 сохраняет ограничение coastal contour not reachable.
`../tsunami-simulator/docs/PRODUCTION_WORK_PLAN_2026-08-28.md:591` фиксирует
result-index, coastal UI и update gaps. Настоящий план продолжает эту основу,
добавляя найденные сейчас вопросы сохранения, согласованности анализа и UX.

## 7. Рабочий прототип наката и подготовки сеток — 2026-10-22

Новый запрос расширяет прежний Q0–Q6: нужны подготовка расчётной области,
построение сеток/мешей и удобный запуск решателей наката. Результаты сентября
выше сохраняются как историческая проверка, а не подтверждение новых изменений.
Порядок выбран по зависимостям: исходные данные → геометрия → сценарий → расчёт.

- [x] N1. Backend `prepare-domain`: строгий ASC, вырезка по исходным ячейкам,
  сгущение с явным методом, согласованные координаты/CRS/datum, хеши и атомарная
  публикация. Отдельный экспорт валидного треугольного Gmsh 2.2 mesh с границами.
- [x] N2. Qt-конструктор области: исходный файл/вырезка/сгущение, отменяемая
  подготовка, проверка manifest, предварительный просмотр и открытие сетки.
- [x] N3. Профили legacy FV и reference FV, волновой источник, параметры времени,
  штатный backend preflight; результаты reference FV доступны в Qt.
- [x] N4. Конструктор реально поддержанного coupled coastal patch: вертикальный
  стык, пространственное сгущение, временные подшаги, проверка геометрии и воды
  в offshore-части, сохранение целостного RunConfig.
- [x] N5. Сквозные малые расчёты: подготовленная область → оба FV-профиля →
  проверенные результаты; отдельный coupled-patch запуск, mesh round-trip,
  отмена и отказ повреждённых/несогласованных входов. Сборка и обновлённый ZIP.

Выявленные границы backend: `coastal_patch` schema 1 — две соседние полосы,
не произвольная иерархия внутренних ROI. `dg-export-mesh`/`dg-simulate` привязаны
к JapanSea и не подходят как универсальный путь наката по пользовательскому
Cartesian ASC. Новый generic mesh строится как геометрический asset; подключение
произвольного mesh к canonical DG runtime требует отдельного контракта, адаптера
и численной проверки. Сгущение исходного растрового значения не добавляет
отсутствующих измерений рельефа. Эти ограничения должны быть видны в интерфейсе.

Оставшееся развитие после N1–N5: общая иерархия вложенных ROI с exchange/reflux,
адаптивные меши по берегу/склону, общий DG runtime adapter, mesh-result rendering,
импорт/перепроецирование реальных DEM-покрытий и валидация на опорных runup cases.
Научная приёмка не заменяется успешной сборкой или изображением результата.

### Проверка нового инкремента

Windows Release CPU и Qt собраны в канонических деревьях. Qt использует `/W4 /WX`.
Свежий post-build аудит: 63 PE, 781 imports, 0 unresolved; обычный GUI не запускался.

| Проверка | Результат |
|---|---|
| Backend domain preparation + native MeshReader round-trip | PASS |
| UI publication + reference admitted session/whole-run quota | PASS |
| Registered reference package, GeoTIFF publication, restart, actual-path reflux ratio 2 | 4/4 PASS |
| Qt PreparedDomain, PreparedMeshValidation, ResultDataset | 3/3 CTest PASS |
| Остальные Qt regression/static package suites | 24/24 CTest PASS |
| Реальный RunupWorkflowTests через `RunQtTest.cmake` | Все 3 solver cases PASS; 5 QtTest rows с init/cleanup |
| Новый ZIP и packaged runtime | PASS: 170 files, 167 checksums/SBOM entries; 5/5 runtime checks |

Сквозной fixture: 20×10 ячеек, шаг 1 m, 400 треугольников/231 узел, начальный
эллипс в (11,5), полуоси (3,4) m, амплитуда 1 m, 200×0.01 s. Проверка требует
затопления хотя бы одной первоначально сухой ячейки с отметкой земли >0 m.
Она также проверяет hashes, восемь reference-полей или семь legacy-полей,
ориентацию, единицы, terminal horizon и отказ после повреждения растра.

| Профиль | Затопленные положительные ячейки | Максимальная глубина в проверяемом поле |
|---|---:|---:|
| Legacy FV | 8 | 0.0764259 m (конечное состояние) |
| Reference FV | 10 | 0.0651111 m (накопленный максимум) |
| Legacy coupled patch 2:1 | 10 | 0.105163 m (конечное состояние) |

Эти разные поля не являются сравнением точности решателей. Первый fixture
с амплитудой 0.25 m не достиг положительных ячеек и правильно не прошёл
проверку наката; порог/условие затопления не ослаблялись. Исходный неуспешный
прогон сохранён отдельно в `out/runup-prototype-2026-10-22`.

Проверенные входы, `runup-scenario.json`, `prepared-domain.json`, mesh и полные
run packages сохранены в `out/runup-prototype-2026-10-22-verified/` под именами
`legacy-coastal-fv`, `reference-coastal-fv`, `coupled-offshore-coastal-patch`.
После проверки tamper rejection тест восстановил свои изменённые raster bytes;
пакеты снова проходят manifest admission и пригодны для открытия в Qt.
Чтобы повторно запустить демонстрацию из CLI, задайте новый output directory/run ID;
GUI назначает их каждому запуску автоматически.

Отчёты:

- `out/runup-model-tests-2026-10-22.xml`
- `out/runup-regressions-2026-10-22.xml`
- `out/runup-workflow-2026-10-22-verified.txt`
- `../tsunami-simulator/out/build/windows-msvc-x64/domain-ui-publication-2026-10-22.xml`
- `../tsunami-simulator/out/runup-native-2026-10-22.xml`
- `../tsunami-simulator/out/runup-storage-2026-10-22.xml`

Полная научная матрица, CUDA и Linux в этот инкремент не запускались.

N1–N5 закрыты как локальный рабочий прототип 2026-10-22. Проверенный ZIP:
`out/release-candidate-2026-10-22/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip`
(64 902 884 bytes), SHA-256:
`06C085837F72CD4024C3F1981FF8B7BE20C2E9F7201B6DDC1E46C6261AB20105`.
Evidence: `out/release-candidate-2026-10-22/local-runtime-evidence.json`.
Package audit: 57 PE, 550 imports, 150 app-local, 400 system, 0 unresolved.
Изолированный runtime с пустым PATH проверил CPU config/run/maccormack help,
release smoke и два скрытых workspace-окна; обычный интерактивный GUI не запускался.
Архив содержит актуальный CPU и Qt, сборка неподписанная из dirty checkout;
публикация, установка на целевой машине и научная приёмка не выполнялись.
`tsunami-core` остался чистым. Другие изменения рабочих копий сохранены;
stage/commit/push не выполнялись.

Воспроизведение новых focused checks:

```powershell
# Из tsunami-simulator после сборки канонического CPU:
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -R '^(simulation-domain-preparation|simulation-ui-publication|simulation-coastal-ui-bridge|simulation-cpu-coastal-registered-package-smoke|simulation-cpu-coastal-geotiff-package-smoke|simulation-cpu-coastal-registered-restart-smoke|simulation-coastal-actual-path-reflux-ratio-2)$' `
  --output-on-failure

# Из tsunami-ui после сборки:
$env:QT_QPA_FONTDIR = Join-Path $env:WINDIR 'Fonts'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -E '^PortableReleaseRuntimeSmoke$' --output-on-failure
```

Проверенный ZIP не требует пересборки для открытия сохранённых демонстрационных
результатов. В Qt открыть пакет `prepared/runup-output` из выбранного case;
конструктор принимает его соседний `prepared/prepared-domain.json`.

## 8. Иерархия областей, адаптивная геометрия и DG — 2026-10-22

Статус: H1–H6 закрыты как локальный рабочий прототип 2026-10-22.
Проверенные пакеты N1–N5 сохранены отдельно.

| Шаг | Реализация и условие завершения | Статус |
|---|---|---|
| H1 | Prepared-domain v2: root, siblings, grandchildren; родительские cell-index ROI, hashes всех уровней, строгая загрузка геометрии; v1 продолжает открываться | PASS |
| H2 | Реальный FV на неперекрывающихся активных ячейках дерева; единый поток на coarse/fine сегменте, area-weighted restriction, общий устойчивый шаг; lake-at-rest и conservation tests | PASS |
| H3 | Согласованное сгущение треугольников по ROI, береговой полосе и уклону; отсутствие hanging nodes, сохранение площади и внешних меток; отказ при исчерпании бюджета до достижения цели | PASS |
| H4 | Канонический `prepared-mesh-dg-cpu` читает выбранный mesh asset и исполняет P2 DG; admission, convergence/positivity checks, native state и raster projection в run package | PASS |
| H5 | Qt: редактирование дерева и критериев, фактическая геометрия, создание сценария, штатный запуск, чтение результата; воспроизводимый сквозной тест | PASS |
| H6 | Windows Release build, focused и regression tests, сохранённые новые примеры и обновлённые сведения о фактически проверенных возможностях | PASS; ZIP и packaged runtime проверены |

Явные границы инкремента: Cartesian metres, целочисленные выровненные ROI,
ratio 2–8, не более 32 сеток вместе с root и 6 уровней глубины. Дочерний ROI
задан в ячейках непосредственного родителя, с северной строкой первой;
siblings не перекрываются, до границы родителя остаётся одна его ячейка.
Сгущение строит начальный mesh, не означает перестроения во времени.
Новый FV использует синхронный шаг и общий flux для обеих сторон интерфейса;
он не выдаётся за уже реализованную локальную субциклизацию.
Новый DG допускает только полностью затопленное дно и отражающие внешние
границы. Накат сохраняется в FV-профилях. Неподдержанные режимы должны
отклоняться, а не преобразовываться молча.

`prepare-domain --definition <JSON>` дополняет существующие параметры.
Definition schema 1 содержит `levels` (без неявного root) с `id`, `parent`,
`row`, `column`, `rows`, `columns`, `ratio` и `adaptation` с `enabled`,
`max_passes`, `max_triangles`, `coast_band_m`, `slope_threshold`, `target_size`.
Нулевой порог выключает соответствующий критерий. Дочерние сетки дополнительно
задают локальный целевой размер. Пределы проверяются до выделения памяти.

Manifest v2 сохраняет базовые `grid`, `source`, `provenance`, `mesh` и добавляет
`hierarchy.model=aligned_integer_tree_v1`, `hierarchy.levels`, описание адаптации;
`solver_binding=prepared_domain_v2`. Каждый child содержит собственный полный
grid descriptor. В RunConfig файлы являются входами: `prepared_domain`,
`bathymetry`, `prepared_grid_<id>`, `prepared_mesh`. Runtime сверяет содержимое
с hashes и metadata, используя пути canonical inputs после staging.

Новые профили `prepared-hierarchy-fv-cpu` и `prepared-mesh-dg-cpu` имеют version
`1`, developer execution и scope `propagation_only`; это исполняемые прототипы,
а не новая научная квалификация наката. Карта Qt показывает явно описанную
проекцию на зарегистрированную root grid. Native mesh/level state сохраняются
отдельно и не подменяются растровыми пикселями.

Численная основа FV: существующие Audusse hydrostatic reconstruction и HLL.
Общий flux на каждом сегменте coarse/fine исключает рассогласование потоков
между уровнями при синхронном шаге. Источники для проверки проектного решения:
[Audusse et al., hydrostatic reconstruction](https://perso.math.u-pem.fr/bouchut.francois/publications/hydroproj.pdf),
[Clawpack, conservation at refinement interfaces](https://www.clawpack.org/amr_algorithm.html).
Эти ссылки не заменяют проверки фактической реализации.

### Реализация и проверка H1–H6

Основные точки реализации:

- `../tsunami-simulator/simulation-cpu/src/DomainPreparation.cpp:474` — v2
  подготовка; `../tsunami-core/include/nsktsh/io/PreparedTriangleMesh.h` —
  общий строгий reader геометрии для Qt и CPU.
- `../tsunami-simulator/simulation-cpu/src/PreparedHierarchySolver.cpp:403` —
  атомарный SSPRK2 шаг; `:469` — restriction H/Hu/Hv.
- `../tsunami-simulator/simulation-cpu/src/PreparedMeshDgBackend.cpp:423` —
  загрузка конкретного mesh; `:536` — реальный шаг DGImplicitCN.
- `src/ui/DomainHierarchyEditor.cpp:208` — дерево областей;
  `src/model/PreparedDomain.cpp:564` — новые RunConfig;
  `src/model/PreparedResultGeometry.cpp` и `src/ui/GridScene.cpp` —
  проверка и отображение геометрии результата.

| Проверка | Фактический результат |
|---|---|
| Канонические CPU и Qt Windows Release | PASS; CMake CPU solution содержит 5 проектов, все 6 prepared suites зарегистрированы |
| Новые native suites + прежний adaptive-mesh gate + JSON self-test | 8/8 CTest PASS |
| Publication, coastal bridge, registered ASC/GeoTIFF/restart, actual-path reflux 2:1 | 6/6 CTest PASS |
| Qt regression, renderer, package/static suites и прежние producer/runup integration | 30/30 CTest PASS |
| Новая сквозная цепочка FV, DG и отказ DG для суши | 3/3 сценария PASS; 5 QtTest rows с init/cleanup |
| Статический аудит Qt build tree | 66 PE, 835 imports, 0 unresolved |
| Новый portable ZIP | 170 files, 167 payload/checksum/SBOM entries; 57 PE, 550 imports, 0 unresolved |
| Изолированный packaged runtime, пустой PATH | 5/5 PASS: CPU config/run/maccormack help, release smoke, два скрытых workspace-окна |

Численные unit tests покрывают мокро-сухой lake-at-rest, разные отношения
сгущения в соседних ветвях, перенос волны через интерфейс за 120 шагов,
независимое интегрирование всех покрытых родителей, атомарный отказ шага,
DG на адаптивном меше и ненулевой SWL. Дополнительное независимое статическое
ревью flux/restriction, SWL/projection и rollback не выявило конкретных
дефектов. Оно не заменяет численные тесты или научную валидацию.

Сквозной fixture: root 10×10, 1 m, отметка −2 m; root + две соседние ветви +
внук, 3 уровня (максимальная глубина 2 при root=0), 168 хранимых / 151 активная
ячейка. Меш после сгущения: 270 узлов, 498 треугольников вместо исходных 200.
Источник: эллипс (2.5, 7.5) m, полуоси 2 m, амплитуда 0.05 m;
10 шагов по 0.0005 s, горизонт 0.005 s. Асимметричное положение источника
проверяет ориентацию карты; сравнение кадров требует реального изменения.

| Профиль | Максимальная скорость на root-проекции, m/s | Изменение поверхности, m | Относительная ошибка конечного объёма |
|---|---:|---:|---:|
| Hierarchy FV | 0.00157819 | 0.000536607 | 0 в double arithmetic |
| Prepared mesh DG | 0.00198076 | 0.000126056 | 8.51855e-16 |

Это короткая инженерная проверка связности расчётного цикла. Разные способы
дискретизации/проекции и начальные интегралы не позволяют трактовать таблицу
как сравнение точности. Полная научная матрица, mesh convergence, реальные
DEM-покрытия, CUDA и Linux в H1–H6 не выполнялись.

Также проверены точный отказ `verified_input_snapshot_hash_mismatch` после
изменения файла внука, восстановление входа после negative test, транзакционный
отказ Qt при повреждении геометрии результата и native `prepared_dg_dry_domain`
при обходе UI admission. Сквозная проверка выявила и устранила несовпадение
`devices=[]` / `devices=["cpu"]`; другие устройства по-прежнему отклоняются.

Сохранённые примеры: `out/hierarchy-dg-2026-10-22-verified-v2/`.
Внутри каждого case находятся `сетки и меш/сценарий.json`, definition,
`prepared/prepared-domain.json`, все grid assets и исходный mesh.
Для **Load Dir...** выбрать каталог с `run_manifest.json`:

- `hierarchy-fv/сетки и меш/prepared/hierarchy-output`;
- `adaptive-mesh-dg/сетки и меш/prepared/dg-output`.

Кнопка **Mesh / grid** включает фактические границы ячеек/треугольников.
Prepared domain открывается через **File → Prepare Domain and Runup… →
Open prepared domain…**. Сценарий — через **Canonical Scenario → Open RunConfig…**.
Повторный расчёт должен получить новый output directory/run ID; Qt задаёт их
при штатном запуске. Первый неполный E2E сохранён отдельно в
`out/hierarchy-dg-2026-10-22-verified/`; итоговым свидетельством является `-v2`.

Отчёты:

- `../tsunami-simulator/out/hierarchy-dg-native-verified.xml`;
- `../tsunami-simulator/out/hierarchy-dg-native-regressions.xml`;
- `out/hierarchy-dg-ui-final-regressions.xml`;
- `out/hierarchy-dg-workflow-2026-10-22-verified-v2.txt`;
- `out/release-candidate-hierarchy-dg-2026-10-22/local-runtime-evidence.json`;
- `out/release-candidate-hierarchy-dg-2026-10-22/verified-example-binary-binding.json`.

Проверенный ZIP:
`out/release-candidate-hierarchy-dg-2026-10-22/NskTSH-TsunamiSimUI-0.1.0-Windows-AMD64.zip`,
68,524,685 bytes; SHA-256
`4BA8834C1BBA6493DCFC611C3AA5F30915BE7991B38D6342446BD87880957D22`.
CPU внутри ZIP побайтно соответствует executable SHA-256 обоих успешных
сквозных run manifests:
`25e8fe044d226a5950ebe8b2363e851e3210e2125c75c08bf6ce9de594b7bf8e`.
Это неподписанный локальный пакет из dirty checkout; публикация, установка
на целевую машину и научная приёмка не заявлены. Обычный GUI автоматически
не запускался. Существующие изменения сохранены, stage/commit/push не выполнялись.

Для повторения новых focused checks после сборки:

```powershell
# Из tsunami-simulator:
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -R '^(simulation-domain-preparation|simulation-prepared-.*|verification-dg-adaptive-mesh|simulation-json-canonical)$' `
  --output-on-failure

# Из tsunami-ui:
$env:QT_QPA_FONTDIR = Join-Path $env:WINDIR 'Fonts'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -E '^PortableReleaseRuntimeSmoke$' --output-on-failure
```

## 9. Адаптация во времени, локальные шаги и DG wet/dry — 2026-10-22

Статус на 25.10.2026: **PARTIAL / BLOCKED**. Пакет P1 от 24.10 оставил
DG wet/dry красным: 0/1 CTest, 10 внутренних отказов; nx160/320 прерываются
до конечного времени, сходимость фронта не принята. По условию хэндоффа P2
полная UI-регрессия и четыре simulator integration suites на этом бинарнике
**NOT EXECUTED**. Исторические результаты ниже не заменяют проверку нового ядра.

| Шаг | Условие завершения | Статус |
|---|---|---|
| D1 | Локальные шаги иерархии: различные счётчики уровней, согласованные интегралы потоков, синхронизация, CFL, атомарный отказ и отмена | Исторические native/Qt 1:2:4:2 есть; на итоговом P1 не повторено, BLOCKED |
| D2 | DG wet/dry с реальным движением береговой линии, неотрицательной глубиной, балансом воды и проверкой равновесия | FAILED / NO-GO: wet/dry P1 0/1, 10 отказов; фронт Риттера не сходится, nx160/320 ABORT |
| D3 | Адаптация меша по текущему состоянию, сгущение/огрубление и консервативный перенос состояния с фиксированной дискретизацией дна | Исторические forest/P1/L2 checks есть; итоговый adaptive P1 NOT EXECUTED после STOP |
| D4 | Канонический backend, ограничения ресурсов, сохранение геометрии по эпохам, диагностик и полей наката | PARTIAL: initial_depth 0/0 реализован P1, но adaptive/backend regression и UI E2E нового ядра NOT EXECUTED |
| D5 | Qt: параметры режимов, сценарий, запуск, геометрия выбранного временного кадра и результаты наката | PARTIAL: P2 №2–№6 исправлены, focused CTest 2/2 и повторный renderer 1/1 (итоговые QtTest 69/69); №7 воспроизведён, ParameterSet 51/52, BLOCKED API core; четыре real-process suites NOT EXECUTED |
| D6 | Численные проверки и независимое ревью, сквозные сценарии, регрессии, новый ZIP и packaged runtime | BLOCKED: численная приёмка P1 красная; независимое ревью частичного P2 выявило support-mask дефект №5, исправление прошло повторный renderer suite; полная регрессия/ZIP/runtime NOT EXECUTED |

Свидетельства P1/P2: `E:/NskTSH/claude-day/handoff-exec-20261024/`:
`P1_REPORT.md`, `P1_REVIEW.md`, `P2_REPORT.md`, `P2_REVIEW.md`.
SHA-256 сохранённого P1 `tsunami-cpu.exe` проверен P2:
`baa8e7cc10dc0528fefbf9ceb65edcf45159db521d9b3f7bacb33562580d1740`;
этот бинарник P2 не запускал. Focused configure/build/test P2 выполнены
последовательно в собственном `build-ui`, один logical CPU (mask 4), BelowNormal,
MSBuild `-m:1`, `_CL_=/MP1`, OMP/MKL/OPENBLAS=1, Qt 6.11.0; результаты и
списки FAIL/SKIP зафиксированы в `P2_REPORT.md`. Общая UI-библиотека и три
focused exe собраны против чистого core `ba0a10a`; полная сборка приложения и
её runtime audit не выполнялись. В итоговых трёх QtTest suites: 120 passed, 1 failed,
0 skipped (включая lifecycle cases). Единственный FAIL — успешный импорт
`.par` при Unicode TEMP; тест сохраняет требование успеха. VideoExportTests
с потенциальным FFmpeg QSKIP в этой сессии **NOT EXECUTED**.
Замечание независимого ревью №5 исправлено явными land/extent masks для
накопленных полей, с проверкой регистрации и эпохи. Повторный renderer suite:
24/24, включая нулевой наблюдённый arrival time, missing/ambiguous/wrong-epoch
маски и async handoff при нулевом cache budget. Подтверждены mask 4/BelowNormal
самого QtTest-процесса: `p2-renderer-01-processes.json`.

Для №7 текущий `DefaultParametersParser::Read(std::string filename)` открывает
собственный narrow-path `std::ifstream`. Полного bytes/stream/Unicode-path API
нет. Правка core запрещена хэндоффом; требуется отдельный `Read(std::istream&)`
с передачей проверенных байтов из UI. Регрессия успешного импорта с Unicode TEMP
добавлена без QEXPECT_FAIL/QSKIP. Внешняя приёмка Q6 — **NOT EXECUTED**.
Новый ZIP P2 не собирает по прямому указанию владельца; прежний ZIP H1–H6 не
доказывает закрытие D1–D6. Production admission остаётся закрыт.

Production readiness оценивается отдельно от успешного smoke: нужны
количественные проверки ошибки/сходимости, сохранения и поведения береговой
линии, ограничения памяти/времени, отказ без публикации ложного успеха.
Модификация полностью мокрого P2/CN путём снятия запрета на сушу не принимается:
текущая bathymetry projection ограничивает положительную глубину и меняет сушу.
Новый wet/dry путь должен сохранять знак отметок рельефа и воспроизводимый
численный профиль; прежний P2 профиль остаётся совместимым.

## 10. Продолжение UI — 2026-10-28

Статус: **U1–U5 выполнены и проверены локально 28.10.2026**. Исправления P2
от 24–25 октября сохраняются. Численный гейт P1 из §9 этой UI-итерацией
не закрывается и не перепроверялся.

| Шаг | Результат | Статус |
|---|---|---|
| U1 | Проверить актуальные исходники, отчёты P1/P2, тестовые цели и состояние процессов | Выполнено |
| U2 | Устранить Unicode TEMP blocker импорта `.par` через потоковый вход общего парсера без копирования грамматики в UI | Выполнено; ParameterSet 56/56, включая Unicode subprocess и три версии формата |
| U3 | Предварительная проверка сценария в конструкторе области, понятная причина недоступности сохранения | Выполнено; DomainBuilder 17/17 |
| U4 | Проверенная диагностика результата в UI: локальные шаги, CFL, перестроения и баланс воды с явным отсутствием неизвестных значений | Выполнено; ResultDataset 33/33, AnalysisPanel 11/11 |
| U5 | Сборка Qt, focused и UI-регрессии, независимое ревью, запись фактических результатов и ограничений | Выполнено; приложение собрано, runtime DLL audit PASS, выбранные CTest 28/28 |

В `DefaultParametersParser` добавлен `Read(std::istream&)`; прежний filename
overload делегирует ему. UI передаёт байты после preflight через поток с classic
locale, без временного narrow-path файла. Грамматика и виртуальный интерфейс
`IBaseParametersParser` сохранены. Таким образом, исторический API blocker №7
из §9 устранён текущим небольшим расширением общего I/O-фундамента.

Конструктор области использует `PreparedDomain::buildRunupConfiguration`
для предварительной проверки после паузы 150 ms. Изменение параметров сразу
отключает Save; отдельная строка показывает причину отказа либо готовность.
Проверка не открывает файлы и не хеширует assets при вводе. Авторитетная
валидация при сохранении сохранена.

`RunDiagnostics` принимает summary из проверенного terminal ledger, ограничивает
чтение 1 MiB и повторно проверяет SHA-256 именно прочитанных байтов. Типы,
конечность, счётчики и идентификаторы уровней проверяются до транзакционной
публикации вместе с `ResultDataset`. Панель **Run diagnostics** показывает
снимок из памяти. Отсутствующее/null измерение не превращается в ноль; новая
неподдерживаемая схема явно недоступна. Смена результата, adoption, clear,
standalone preview и отмена проверены регрессиями.

Общая регрессия также согласовала старый workspace test с принятой логикой P2:
после неудачного восстановления доступность возвращается к действительному
исходному состоянию. Проверены три baseline: корректные прежние входы,
незагруженная сетка и недоступные параметры legacy workspace без snapshot.
Проверяются реальная кнопка запуска, блокировка во время worker и сохранность
параметров/путей. `WorkspaceWorkflowTests`: 9/9; `WorkspaceRendererTests`: 24/24.

Каноническая сборка Windows MSVC x64 Release и post-build audit прошли:
67 PE, 848 imports, 330 app-local, 518 system, unresolved=0. В сгенерированном
CTest registry 33 набора; выбраны и прошли **28/28 за 68.29 s**. В сохранённых
QtTest reports нет FAIL или SKIP. `VideoExportTests`: 4/4, включая настоящий
FFmpeg, неравномерное физическое время кадров и отмену без публикации.
Независимое статическое ревью U2–U4 и уточнённых regression fixtures не оставило
подтверждённых замечаний. Оно не заменяет исполненные проверки.

Свидетельства: `out/ui-2026-10-28/verification-summary.json`, `build.txt`,
`ui-regressions.xml`, `ui-regressions.txt`, `test-reports/`, `review.md`.
Первый неполный прогон сохранён как `ui-regressions-first.*`; он выявил
неверные id новых test fixtures и устаревшее требование sticky failure.
Оба исправлены без изменения гарантий транзакционности и блокировки
действительно недоступных входов. Итоговые отчёты — без суффикса `first`.

Повторение UI-проверок после сборки:

```powershell
$env:QT_ROOT_DIR = 'D:/Qt/6.11.0/msvc2022_64'
cmake --preset windows-msvc-x64 -DCMAKE_AUTOGEN_PARALLEL=2
cmake --build out/build/windows-msvc-x64 --config Release --parallel 2
$env:QT_QPA_FONTDIR = Join-Path $env:WINDIR 'Fonts'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -E '^(TsunamiUi(ProducerConsumer|RunupWorkflow|HierarchyDgWorkflow|DynamicRunupWorkflow)Tests|PortableReleaseRuntimeSmoke)$' `
  --output-on-failure
```

Численные алгоритмы решателя в этой итерации не изменялись. Четыре simulator
integration suites, новый ZIP, packaged runtime и production admission здесь
**NOT EXECUTED**: для них требуется отдельный зелёный гейт P1. Исторический
статус D1–D6 из §9 и прежний ZIP не подменяются результатами U1–U5.

## 11. Проект со связанными или встроенными данными — 2026-10-28

Статус: **S1–S5 выполнены и проверены в Windows UI-контуре**. Существующий
JSON workspace schema 4 и старые проекты
сохраняют совместимость. Контейнер проекта не меняет численные форматы.

| Шаг | Проверяемый результат | Статус |
|---|---|---|
| S1 | Аудит путей, зависимостей, существующего сохранения и жизненного цикла очереди | Выполнено |
| S2 | Версионированный ZIP64-контейнер, потоковое сжатие, SHA-256, атомарная запись, отмена и ограниченная распаковка | Выполнено |
| S3 | Сбор зависимостей и перенос путей: внешние ссылки, встроенные входы, встроенные входы и результаты | Выполнено |
| S4 | Qt: выбор хранения, открытие обоих форматов, прогресс/отмена и сохранность текущего проекта при отказе | Выполнено |
| S5 | Round-trip, перенос без оригиналов, смешанный режим, повреждение, ограничения, отмена, совместимость и UI-регрессия | Выполнено: 5/5 focused, 31/31 общая регрессия |

ZIP64 выбран для упаковки разнородных исходных файлов без изменения байтов
проверенных mesh/prepared/result artifacts. HDF5 остаётся возможным отдельным
форматом численных массивов; он не требуется для первого контейнера проекта.
Исполняемые файлы и произвольное содержимое каталогов автоматически не включаются.
Манифесты результатов и prepared domain сохраняют собственные контрольные суммы.
Кэш встроенных файлов должен переживать закрытие окон: сохранённая очередь
расчётов может ссылаться на эти входы и после перезапуска UI.

Рабочий цикл: **File → Save Project As…** предлагает внешние ссылки,
встроенные входные данные с внешними результатами либо входы вместе со всеми
подключёнными результатами. Обычный Save сохраняет выбранный режим; Open
и recent projects определяют JSON/ZIP по содержимому. Внешние ссылки
относительны файлу контейнера; встроенные данные доступны существующим
читателям через проверенный постоянный mount. Описание формата и правил —
[PROJECT_STORAGE.md](PROJECT_STORAGE.md).

Файловая работа выполняется в worker с прогрессом и отменой. Снимок документа
и публикация остаются на GUI-потоке; более новые правки после снимка остаются
dirty. Перед сохранением проекта каждое окно сохраняет dirty RunConfig либо
отменяет операцию. Конфликт со сценарием, сохранённым другим редактором,
оставляет черновик несохранённым вместо перезаписи нового файла старой копией.
Это оптимистическая проверка, без обещания межпроцессного compare-and-swap.

Каноническая MSVC x64 Release сборка прошла. Статический post-build PE audit:
70 PE, 891 imports, 350 app-local, 541 system, unresolved=0. Общая регрессия
выбрала **31 из 36** зарегистрированных CTest suites и прошла **31/31 за 55.94 s**.
28 полных QtTest reports содержат 535 PASS entries, включая init/cleanup;
FAIL, SKIP и blacklisted — 0. Остальные 3 выбранных набора проверяют
release/tooling scripts. Настоящий FFmpeg также выполнен.

Пять focused suites прошли: ProjectArchive 40/40, ProjectStorage 12/12,
ProjectPersistence 19/19, ProjectStorageWorkflow 9/9 и ScenarioDocument 26/26
(QtTest totals включают init/cleanup). Проверены перенос с удалёнными
оригиналами, prepared hierarchy/mesh и result ledger без изменения байтов,
смешанные ссылки, независимые datum reports, грязные/конфликтующие редакторы,
отмена и неизменность прежнего проекта при отказе. Проверки reader отклоняют
небезопасные пути, коллизии, SHA/CRC/truncation и превышение budgets;
растущие источники отвергаются ограниченным чтением. Положительные ZIP32/64
fixtures не дают отрицательным тестам пройти из-за общего отказа чтения.

Оба retained контейнера независимо прочитаны через .NET ZipArchive с проверкой
размеров и SHA-256 каждого payload. Пригодный для открытия пример с 2×2 ASC:
`out/project-storage-2026-10-28/portable-examples-final/example-embedded-terrain.tsunamiproj`.
Тест сохранил его после переноса, удаления исходного рельефа, повторного открытия
и сохранения через Project. Это функциональный пример, не научный benchmark.

Итоговые свидетельства: `out/project-storage-2026-10-28/verification-summary.json`,
`build-fourth.txt`, `build-persistence-final.txt`, `storage-focused-verified.*`,
`ui-regressions.*`, `test-reports/`, `*-standard-zip.json`, `review.md`.
Независимое статическое ревью окончательного снимка — без подтверждённых
замечаний; оно не заменяет исполненные проверки. Неуспешные предыдущие
прогоны сохранены с их исходными отчётами и описаны в `review.md`.

Повторение общей регрессии после configure:

```powershell
cmake --build out/build/windows-msvc-x64 --config Release --parallel 1
$env:QT_QPA_FONTDIR = Join-Path $env:WINDIR 'Fonts'
ctest --test-dir out/build/windows-msvc-x64 -C Release `
  -E '^(TsunamiUi(ProducerConsumer|RunupWorkflow|HierarchyDgWorkflow|DynamicRunupWorkflow)Tests|PortableReleaseRuntimeSmoke)$' `
  --output-on-failure
```

Ограничения S1–S5: повторное использование/автоочистка mount пока не реализованы;
каждое открытие архива требует дополнительного места. Проверены ограничения
приёма и ZIP64 metadata на небольших fixtures, но не 16/64 GiB stress.
HDF5-reader, Linux/macOS, четыре real-simulator integration suites, новый ZIP
и packaged runtime — **NOT EXECUTED / вне этой итерации**. Численные алгоритмы
не изменены; гейт P1 и исторический статус D1–D6 не закрываются тестами хранения.

## 12. HDF5 в проектах и численных сетках — 2026-10-28

Статус: **H1–H6 выполнены и проверены в Windows UI-контуре**. Дополнение
к S1–S5; прежние JSON/ZIP64 проекты сохраняются.

| Шаг | Проверяемый результат | Статус |
|---|---|---|
| H1 | Зафиксированные HDF5/zlib, статическая сборка и лицензии | Выполнено |
| H2 | HDF5-контейнер проекта, сжатие, SHA-256, потоковое чтение, атомарная запись и отмена | Выполнено |
| H3 | Прозрачное хранение в UI: только состав данных, формат контейнера выбирает приложение | Выполнено |
| H4 | Типизированный raster HDF5, импорт/экспорт сетки и восстановление из проекта | Выполнено |
| H5 | Round-trip, Unicode, перенос без оригиналов, повреждения и отмена | Выполнено: 8/8 focused suites |
| H6 | Общая сборка, CTest registry/регрессия, независимая проверка HDF5 и свидетельства | Выполнено: 35/35, 5 независимых примеров |

Контейнер хранит исходные artifacts как сжатые byte datasets, чтобы не менять
существующие форматы и bindings. Отдельная raster-схема хранит float64 массив
с размерностью и геопривязкой; чтение выполняется ограниченными hyperslabs.
Используются native VOL/sec2 и встроенные фильтры; внешние HDF5 зависимости
и плагины не допускаются. Срок жизни mounted assets остаётся прежним.
По уточнению пользователя формат контейнера не показывается и не выбирается
в диалоге: новые встроенные проекты используют HDF5 автоматически, старые
контейнеры распознаются по содержимому. Пользователь управляет составом данных.

Приложение подключает статические HDF5 2.2.0 и zlib 1.3.2 из проверяемых по
SHA-256 исходных архивов. CMake теперь требует 3.26+. Upstream не допускает
сочетание thread-safe/static на Windows; все обращения приложения, включая
уничтожение handles, сериализованы общим Guard. Дополнительные runtime DLL
для HDF5/zlib не требуются; licenses включены в install rules и notices.

Полный цикл проверен через model и настоящие Qt widgets: экспорт ASC-рельефа
в HDF5, фоновый импорт, сохранение проекта, удаление оригиналов, перенос и
повторное открытие с совпадением значений, NODATA и координат. Экспорт держит
immutable shared snapshot, поэтому замена live grid во время записи не меняет
сохраняемый массив; реальная кнопка Cancel сохраняет прежний destination.
Проектные mesh/prepared/result artifacts сохраняют прежние байты и SHA bindings.
Тест диалога проверяет 3 варианта состава данных и отсутствие ZIP/HDF5 в options
и labels. Формат хранения не является пользовательской настройкой.

Ревью выявило и помогло закрыть ограничение стандартного HDF5 decoder:
декларируемый размер chunk не ограничивает автоматически растущий DEFLATE buffer.
Приложение читает chunked datasets через raw chunk API с ограничением stored
bytes и fixed-size inflater, затем проверяет checksum, точные размеры и полное
потребление потока. Тесты включают поддельные маленькие chunks с многомегабайтным
распакованным потоком, oversized stored bytes, endian/filter combinations,
sparse fill и неполные окна. Исправлены также проверки свободного места между
записями и отрицательные fixtures внешних ссылок: они имеют настоящие валидные
цели и независимый C API probe. Окончательное статическое ревью — без новых
подтверждённых замечаний.

Каноническая MSVC x64 Release сборка прошла с первого общего прогона. После
сборки всех test executables выполнен повторный статический PE audit: 74 PE,
1067 imports, 375 app-local, 692 system, unresolved=0. В CTest registry **40**
наборов; выбраны и прошли **35/35 за 64.04 s**. Полные 32 QtTest reports:
**662 PASS entries**, включая init/cleanup; FAIL, SKIP, blacklisted — 0.
Три других выбранных набора — release/tooling scripts. Настоящий FFmpeg прошёл.

Focused suites: Hdf5ProjectArchive 41/41, Hdf5Raster 25/25,
Hdf5BoundedRead 43/43, Hdf5Workflow 6/6, GridDataset 48/48,
ProjectPersistence 21/21, ProjectStorage 18/18, ProjectStorageWorkflow 10/10
(QtTest totals включают init/cleanup). Все 8 прошли за 9.90 s.

Независимый h5py 3.16.0 использует собственную HDF5 2.0.0 и прочитал **5/5**
сохранённых примеров, включая вложенную HDF5-сетку внутри HDF5-проекта.
Проверены типы, формы, gzip/shuffle/Fletcher32, каждый manifest-bound SHA-256,
значения и геопривязка. Примеры: `out/hdf5-2026-10-28/examples-first/`.
Пригодный для Open Project файл — `example-hdf5-project.tsunamiproj`;
отдельная сетка — `example-terrain.h5`. Это функциональные fixtures.

Свидетельства: `out/hdf5-2026-10-28/verification-summary.json`, `configure.txt`,
`build-first.txt`, `focused-first.*`, `ui-regressions.*`, `test-reports/`,
`app-local-audit.*`, `independent-hdf5-verification.json`, `review.md`.
Первый dependency configure с отклонённой upstream thread-safe/static
комбинацией сохранён отдельно как `configure-dependency.txt`; исправленный
configure и успешная сборка зависимости также сохранены.

Ограничения: reader поддерживает NskTSH raster schema, а не произвольный HDF5
browser. Full-grid adapter временно держит flat array и новые row vectors
плюс прежний live grid; 512 MiB — лимит decoded raster, не всей памяти процесса.
Автоочистка mount не добавлена. Нативный решатель принимает ASC/Z; контейнер
сохраняет эти входы без изменения формата. Direct HDF5 solver input, 16/64 GiB
stress, Linux/macOS, четыре real-simulator integration suites, новый release ZIP
и packaged runtime — **NOT EXECUTED / вне этой итерации**. Научный гейт P1
этими UI/storage проверками не закрывается.

## 13. Открытый API подключаемых решателей — 2026-10-28

Статус: **L1–L7 выполнены и проверены в Windows UI-контуре**.
Пользователь уточнил целевую архитектуру: приложение
владеет подготовкой данных, загружает совместимую DLL, передаёт подготовленные
численные структуры и принимает результаты для хранения/визуализации.
При отсутствии нужного решателя запуск недоступен с явным объяснением.
HDF5, исходные форматы и устройство проекта остаются в приложении.

| Шаг | Проверяемый результат | Статус |
|---|---|---|
| L1 | Публичный версионированный C ABI: массивы/сетки/меши, ownership, результаты, прогресс и отмена | Выполнено |
| L2 | Загрузка DLL, проверка ABI, identity и capabilities, понятное отсутствие решателя | Выполнено, loader QtTest 33/33 |
| L3 | Подготовка численных входов в приложении и выполнение DLL в worker | Выполнено, input 11/11, host 21/21 |
| L4 | Приём результатов, проверяемый package и существующая визуализация | Выполнено, widget cycle и независимое чтение |
| L5 | Qt UI, сохранение выбора решателя, миграция прежних CLI-проектов | Выполнено, новые профили DLL, старые CLI |
| L6 | Сторонний пример без Qt/HDF5, негативные ABI/данные/отмена и полный рабочий цикл | Выполнено, standalone C SDK build PASS |
| L7 | Локальное построение области/иерархии/меша в приложении без установленного solver CLI | Выполнено, model 7/7, widgets 7/7 |

Граница DLL не содержит Qt/STL/C++ ABI и не передаёт пути к файлам как
расчётные данные. Совместимость определяется версией публичного контракта
и capabilities, а не принадлежностью решателя этому репозиторию.
Подготовка области реализуется локально в UI с переиспользованием открытых
I/O/geometry-компонентов core. Сборка/работа открытого UI не должна требовать
закрытый simulator checkout или установленный solver executable. Закрытые
исходники simulator не переносятся в открытые репозитории.

Новые проекты используют Solver library. Старые RunProfile schema 1 и
workspaces без профиля явно мигрируют на Command line. Существующие CLI
RunRequest wire schemas 6/7 не изменены. Открытие проекта и восстановление
пути к DLL не загружают нативный код: загрузка происходит при явной проверке
или запуске. Отсутствующая библиотека не включает неявный fallback на CLI.

Рабочий цикл проверен настоящими DLL и Qt widgets: импорт HDF5-рельефа,
подготовка массивов, расчёт SDK-примером, приём четырёх кадров с физическим
временем, показ в MainWindow, сохранение входов/результатов в проект и повторное
открытие после удаления исходной сетки. Результаты восстановлены из встроенных
слоёв проекта; DLL остаётся настройкой машины и не встраивается в контейнер.
Тесты отказов включают неверный ABI/export/descriptor, identity/capabilities,
ошибочные поля, обратные/несогласованные времена, чужой callback thread,
отмену, удержание загруженной библиотеки и ограничение повторных progress.

Конструктор области больше не запускает tsunami-config: локальный worker
строит crop/refined root, дерево целочисленно согласованных сеток и conforming
triangle mesh. Адаптация до расчёта использует общие midpoints рёбер и проверку
публичным reader. Опубликованная папка появляется только после проверки всех
артефактов и SHA-256; ошибки/отмена не публикуют частичный результат.
Это новая реализация подготовки в UI на открытых parsers/geometry core,
без переноса закрытого кода simulator. Подготовка не содержит эволюции решения.

Каноническая MSVC x64 Release сборка прошла. Первый общий build выявил /WX
ошибку в искусственном UTF-8 fixture; исправлен способ задания байта 0xff.
Focused проверки выявили неверный stamp схемы в проекции CLI RunRequest:
сохраняется schema 1 для прежнего набора полей, затем применяется миграция.
Дополнительная проверка проекта уточнена для чтения result layers вместо
legacy single resultDirectory. Первый общий CTest выявил старое ожидание
нового default-профиля при миграции workspace V3; тест теперь проверяет
сохранение CLI-режима и после повторного открытия. История прогонов сохранена.

Итоговые проверки: **8/8 focused за 8.47 s**, **41/41 CTest за 62.35 s**
из **46** зарегистрированных. Сохранены полные **38** QtTest reports:
**750 PASS entries**, включая init/cleanup; FAIL/SKIP/blacklisted — 0.
Три остальных выбранных набора проверяют release/tooling scripts.
Повторный статический PE audit после сборки всех executables: **86 PE,
1207 imports, 434 app-local, 773 system, unresolved=0**.

Независимый Python/h5py 3.16.0 с отдельной HDF5 2.0.0 проверил два result
package, встроенный проект из восьми файлов и два prepared-domain package.
Проверены SHA/размеры каждого связанного артефакта, значения и время кадров,
HDF5-рельеф внутри проекта, отсутствие встроенной DLL, формы сеток,
CCW/площади/смежность/границы мешей. Пример с уровнями bay → harbour содержит
121 узел и 208 треугольников. Оба result package также приняты штатным
tsunami-ui-package-inspect, включая чтение всех кадров.

Описание архитектуры: `docs/SOLVER_PLUGIN_ARCHITECTURE.md`; контракт и
сторонний пример: `solver-sdk/README.md`. Свидетельства:
`out/solver-dll-2026-10-28/verification-summary.json`, `review.md`,
`ctest-registry.txt`, `focused-final.*`, `ui-regressions.*`, `test-reports/`,
`app-local-audit.*`, `independent-examples-verification.*`, `package-inspections.txt`.
Сохранённый проект: `examples-verified/ui-calculated-project.tsunamiproj`;
иерархия/mesh: `local-preparation-verified/hierarchy/prepared-domain.json`.

Ограничения: ABI v1 — Cartesian metres и root-grid raster output (`grid_index=0`).
Native child-grid/unstructured/adaptive topology output требует расширения API.
Непредставимые в v1 coastal-data/CRS входы отклоняются явно. SDK-пример —
детерминированный API signal, **не физический решатель**. Перевод существующих
физических алгоритмов в DLL этим шагом не выполнен. Нативные библиотеки доверены,
отмена кооперативная; безопасного force-kill внутри процесса нет. Четыре
real-simulator integration suites, новый release ZIP, packaged runtime,
Linux/macOS, maximum-size stress и научный гейт P1 — **NOT EXECUTED**.
Локальное завершение относится к текущему dirty tree и UI/API-контуру.

## 14. Полная готовность UI к эксплуатации — 2026-10-29

Статус: **IN PROGRESS**. Пользователь поставил цель довести UI до production
по всем пунктам. Матрица требований того времени — прежняя редакция
`docs/PRODUCTION_READINESS.md` в истории git до 28.12.2026; текущий план —
`docs/UI_ROADMAP.md`. Закрытие L1–L7, HDF5 или отдельного CTest-прогона
не заменяет общую приёмку Q0–Q6. На первом шаге повторно проверяются текущие
рабочие сценарии DLL и самостоятельная поставка UI без обязательного CLI.

Первый production-инкремент проверен: исправлены stale-save для независимых
проектов (JSON/ZIP64/HDF5), Close→Save с новыми RAM-правками, запуск устаревшего
canonical JSON, политика snapshot `0`/canonical cadence и переключение engine
из соседнего окна во время DLL job. Все записи проекта сериализуются cooperative
lock; same-path Save проверяет точный source hash, публикация требует writer token.
Для постороннего writer без lock действует optimistic hash непосредственно перед
atomic commit, filesystem CAS не заявляется. Первая регрессия выявила Windows
handle retention у временного имени; исправлено private-directory staging.

Сборка MSVC x64 Release прошла. **9/9 focused за 14.08 s**, затем весь UI-only
CTest graph **42/42 за 114.43 s**; 38 QtTest reports, **781 PASS**, FAIL/SKIP — 0.
Четыре real-simulator suites не регистрируются без выбранного CLI и не выполнялись.
Свежий самостоятельный ZIP прошёл 2 UI smokes с пустым PATH, изолированным
профилем и намеренно ошибочными внешними Qt overrides. Static package audit:
34 PE, 380 imports, unresolved=0. Публичный SDK из самого ZIP собран отдельно
без Qt/HDF5 и вызван Python/ctypes: 4 sampling modes и отмена PASS. Проверки
ZIP/SBOM/provenance/SDK/Qt configuration — 24 fixtures PASS. CI обновлён под
фиксированный Qt с документацией и сохранение package evidence; GitHub run
этими локальными проверками не доказан.

Подробности и оставшиеся требования того времени: прежняя редакция
`docs/PRODUCTION_READINESS.md` в истории git; текущий план — `docs/UI_ROADMAP.md`.
Свидетельства: `out/production-2026-10-29/`. Остаются открытыми долговечная
история DLL, typed observations и native geometry/result ports, сопоставление
DLL-пакетов, realistic resource/lifetime проверка, чистая установка/upgrade и
human pilot. Общая цель остаётся активной; P1 scientific admission не менялась.

## 15. Долговременная история DLL и повтор расчёта, 2026-10-29

Этап R2 локально проверен. Приложение сохраняет intent до подготовки и загрузки
DLL, собственный HDF5 input bundle и точный численный snapshot с LE float64,
масками и uint64 connectivity. Worker сохраняет прогресс/log/единственный outcome;
пакет связан с исходными данными, подготовленным manifest и фактической DLL.
CLI request schemas 6/7 не менялись; история различает CLI и DLL и отвергает
конфликт владельцев общего каталога результата.

Inspect/Recover/Open/Repeat работают в фоне с отменой. История не загружает DLL.
Повтор открывает отдельный несохранённый Project из собственных входов и требует
собственного имени файла при Save. Проверены удаление оригиналов, канонического
JSON, старого mount и выбранной DLL. Для просмотра завершённого результата
входы и установленная DLL не требуются. Известное DLL-завершение без корректного
журнала не открывается через незакреплённый loader.

Дополнительно закрыты подмена пакета при том же run ID и ABA между чтениями
manifest: SHA закрепляет именно разобранные байты и проходит до Project cache,
pending loader и ResultDataset. Поздняя отмена и отказ финального append в log
не переписывают опубликованный успешный результат; отказ terminal outcome
сохраняет пакет для явного recovery. Recovery требует доказанного завершения
owner process, а не устаревшего heartbeat.

MSVC x64 Release: build PASS; focused **11/11, 65.44 s**; полный UI-only CTest
**44/44, 167.18 s**; 40 Qt reports, **860 PASS**, FAIL/SKIP/BLACKLIST — 0.
Build audit: 88 PE / 1236 imports; viewer package: 34 PE / 380 imports;
unresolved=0. Оба скрытых packaged UI smokes с пустым PATH прошли. Независимая
Python/h5py-проверка retained job подтверждает входной архив, численные массивы,
hashes и binding результата. Свидетельства: `out/dll-history-2026-10-29/`.

Общая production-цель остаётся активной: typed observations/native geometry API,
DLL comparison provenance, realistic resource/mount lifetime, CI execution,
чистая установка/upgrade и human pilot ещё не закрыты. Пример SDK не подтверждает
физическую модель. Четыре real-simulator suites в UI-only graph не регистрировались
и не выполнялись; научная приёмка P1 не менялась.

## 16. API v2: наблюдения, результаты на меше и сравнение, 2026-10-29

Локально проверен следующий этап открытого UI. Приложение владеет подготовкой,
HDF5, проектами, журналом и визуализацией. Необязательная DLL получает численные
массивы и настройки через публичный C ABI. Сохранена поддержка ABI v1, добавлены
независимый query v2, согласование возможностей и отдельные снимки полного
запроса до загрузки DLL и фактически переданного входа после согласования.

Мареграфы имеют собственное расписание и поступают из состояния провайдера.
Native stream сохраняет исходные поля P0/P1/P2 и полную геометрию каждой эпохи;
UI строит объявленную проекцию на корневой растр и повторно проверяет её при
открытии. Истинная численная сетка, глубины, маска, регистрация, CRS и datum
связаны отдельной provenance, которая используется при сравнении расчётов.
Детали упаковки не входят в API решателя и не требуют выбора в обычном UI.

Проверены запуск/отмена, недопустимые callbacks и неполные потоки, независимая
частота мареграфов, смена меша 32 → 128 треугольников, exact-grid A−A,
отказ при несовместимых входах, повтор из собственных данных и открытие
переносимых проектов после удаления оригиналов и DLL. Дополнительно закрыты
подмена A→B/ABA между SHA и декодированием кадра и неограниченное чтение
растущего файла; прежние данные при отказе сохраняются.

Windows MSVC x64 Release: build PASS; focused **24/24, 192.05 s**; полный
UI-only CTest **52/52, 269.08 s**. В 48 актуальных Qt reports — **1197 PASS**,
FAIL/SKIP/BLACKLIST — 0. Build audit: 98 PE / 1381 imports, unresolved=0;
viewer package: 34 PE / 380 imports и два скрытых runtime smoke с пустым PATH.
Независимая проверка трёх HDF5-архивов и двух численных снимков подтверждает
hashes/bindings, 12 native fields, четыре эпохи, девять проекций и три серии
мареграфов. Standalone C SDK dual/v2-only проходит по 14 ctypes-сценариев.
Итоговые package/SDK/source records: `out/solver-api-v2-2026-10-29/verification-summary.json`.

Граница этапа: native output — единый треугольный меш и root projection;
отдельные native поля дочерних регулярных сеток этим API не определены.
SDK-примеры проверяют обмен данными и не являются физическими решателями.
Общая production-цель активна: остаются realistic resource/mount lifetime,
hosted CI, чистая установка/upgrade/recovery/uninstall, human pilot и отдельная
квалификация физических DLL. Четыре real-simulator suites не регистрировались
и не выполнялись; научная приёмка P1 не менялась.
