# Карта кода UI по модулям

Аудит рабочей копии: **2026-11-07**. Функциональное состояние и очередь работ —
в [UI_ROADMAP.md](UI_ROADMAP.md). Эта карта отвечает на вопросы «где находится
поведение», «какая модель им владеет» и «какие тесты читать при изменении».
Ссылки `path:line` относятся к этому snapshot; после переноса кода ориентироваться
нужно прежде всего на указанное имя класса/метода.
Source/test/CMake и simulator-detail anchors в этой карте требуют соответствующего
checkout. Установленный UI содержит root README, 15 связанных MD guides и SDK;
guide/SDK links работают относительно пакета (SDK находится в
`share/TsunamiSimUI/solver-sdk`), но исходные деревья в пакет не входят.

Активная цель — production по всем пунктам M0–M7, включая P1/P2.
Общий статус **IN_PROGRESS / NOT READY**. Эта карта описывает существующий
код и отсутствующие модули, а не повторяет результаты прогонов.
Единственная [measured matrix](PRODUCTION_READINESS.md#measured-status-and-history)
хранит актуальные CI/resource/installer статусы и прошлые snapshot.
[Полный roadmap](UI_ROADMAP.md) и [приёмка](RELEASE_ACCEPTANCE.md) обязательны.

Прямое source-cell редактирование root/child ROI уже реализовано:
DomainMapTools/DomainMapController → Project::setDomainPreparationDraft → один
workspace history transaction. Оно не является будущей кнопкой. Напротив,
per-child regular raster output отсутствует во всех текущих ABI v1/v2/v3:
v3 добавляет building ports поверх v2 и не вводит child-grid raster port.
Текущий core16 содержит schema6 и проверенные model/storage contracts.
Полный CI14 и Recovery11 относятся к прежнему frozen package, а составной
core16 checkpoint — к новому core без ещё не интегрированных UI adapters.
Полного current-source CI/package PASS нет. Physical-time playback, recorded
building map, native panel и durable queue имеют scoped evidence в readiness.

Новые интегрированные core-точки входа:

| Модуль | Файл / символ | Граница |
|---|---|---|
| M0/M3 | [WorkspaceDocument.h:144](../src/model/WorkspaceDocument.h#L144), [WorkspaceScenarioDraft.h:29](../src/model/WorkspaceScenarioDraft.h#L29) | Workspace6, optional общий scenario; старые schemas читаются без fabricated bindings |
| M1 | [WorkspaceSourceBinding.h:31](../src/model/WorkspaceSourceBinding.h#L31) | Один layer locator, typed quantity/format/SHA/size, original terrain interpretation |
| M0/M3 | [Project.h:66](../src/model/Project.h#L66), [ProjectScenarioAdmission.h:80](../src/model/ProjectScenarioAdmission.h#L80) | Private capture, worker admission и owner CAS; общий Undo/leases/proof |
| M3 | [ModelDraft.h:32](../src/model/ModelDraft.h#L32), [ScenarioDraftMerge.h](../src/model/ScenarioDraftMerge.h) | Bounded authoring projection и pure merge; final accepted model остаётся строгим |
| M7 | [EngineeringAuthoring.h:167](../src/model/EngineeringAuthoring.h#L167), [EngineeringAuthoring.h:189](../src/model/EngineeringAuthoring.h#L189) | Models/plans/cases/combinations/checks и explicit asset visitor с ролью/SHA/size |
| M7 | [EngineeringInterchange.h:47](../src/model/EngineeringInterchange.h#L47), [EngineeringInterchange.h:117](../src/model/EngineeringInterchange.h#L117) | Request/result packages, пять независимых check statuses и completeness |
| M0 | [ProjectStorage.cpp:856](../src/model/ProjectStorage.cpp#L856), [ProjectAssetPromotion.cpp:505](../src/model/ProjectAssetPromotion.cpp#L505) | Typed closure, exact bytes и durable promotion |
| M1 | [RasterSourceSession.h:134](../src/model/RasterSourceSession.h#L134) | Worker session/exact/display API; viewport и application native retirement ещё не интегрированы |

Следующий coherent UI layer: общий ScenarioAuthoringCoordinator и live map
commands, exact native retirement, EngineeringPanel, canonical export ledger и
полный immutable Check/Run adapter. Их task-only sources не являются частью
текущего исполняемого приложения. Prepared original→derived relation и
reentrant grid publication имеют отдельные открытые correctness gates.

Физику и structural/RF algorithms реализует коллега; UI владеет engineering
inputs/interchange, metadata/units/provenance, check statuses, картой и отчётом.
Необходимые недостающие UI-модули перечислены в конце этой карты.
## 1. Архитектура и общие точки входа

```mermaid
flowchart TB
    MW["MainWindow: панели и пользовательские переходы"] --> P["Project + WorkspaceDocument: общий документ"]
    MW --> UI["Widgets: builder, editors, runner, analysis"]
    UI --> IO["Async workers: I/O, построение, анализ"]
    P --> STORAGE["ProjectStorage: ссылки / встроенные данные"]
    IO --> RASTER["RasterSource: positive_up + validity mask + source SHA"]
    RASTER --> GRID["GridDataset: depth для просмотра"]
    RASTER --> DOMAIN
    IO --> DOMAIN["LocalDomainPreparation + LocalPreparedMesh"]
    DOMAIN --> PREP["PreparedDomain / PreparedSolverInput / PreparedSolverPorts"]
    PREP --> JOB["SolverRunJob + SolverRunStore"]
    JOB --> HOST["NskTshSolverHost: application-owned process"]
    HOST --> API["SolverLibrary / публичный C ABI v1, v2, v3"]
    API --> EXT["Внешний численный provider"]
    EXT --> OUTPUT["Callbacks / SolverResultPackage"]
    OUTPUT --> RESULT["ResultDataset / NativeResultIndex"]
    RESULT --> VIEW["GridViewerWidget / AnalysisPanel / Gauges / Timeline"]
```

| Область | Точка входа | Ответственность |
|---|---|---|
| Исполняемое приложение | [src/main.cpp](../src/main.cpp), [src/app/Application.cpp](../src/app/Application.cpp) | Запуск приложения, отдельные bounded smoke-режимы |
| Состав окон | [MainWindow.cpp:554](../src/ui/MainWindow.cpp#L554) — `setupDocks()` | Центральная карта; Layers, Parameters, Profile, Coast, Timeline, Simulation Console, Gauges, Scenario, Analysis, Builder, Buildings/RF |
| Workflow/layout | [MainWindow.cpp:528](../src/ui/MainWindow.cpp#L528), [MainWindow.cpp:629](../src/ui/MainWindow.cpp#L629) | Scrollable tall-form docks без вытеснения карты; five Workflow actions Ctrl+Alt+1…5 |
| Связи панелей | [MainWindow.cpp:1260](../src/ui/MainWindow.cpp#L1260) — `connectModules()` | Передача изменений общего проекта, открытие построенных данных и результатов |
| Close/Discard | [MainWindow.cpp:1127](../src/ui/MainWindow.cpp#L1127), [UiCloseDraftWorkflowTests.cpp:39](../tests/UiCloseDraftWorkflowTests.cpp#L39) | Explicit discard сбрасывает pending ROI/analysis recipe до Save; pending/discard/reopen data-сценарии; фактическая приёмка — в readiness |
| Layout evidence | [UiProductionWorkflowTests.cpp:501](../tests/UiProductionWorkflowTests.cpp#L501), [AnalysisPanelTests.cpp:529](../tests/AnalysisPanelTests.cpp#L529), [DataSourceInspectorTests.cpp:408](../tests/DataSourceInspectorTests.cpp#L408) | 1400×900 Segoe UI 9/five PNG/actual map viewport; 480 px analysis и 240 px metadata columns. Регистрация не равна исполнению; результаты и bindings — в readiness |
| Общий документ | [Project.h:22](../src/model/Project.h#L22), [WorkspaceDocument.h:96](../src/model/WorkspaceDocument.h#L96) | Lifetime, dirty-state, persistent schema и per-view presentation |
| CMake-структура | [CMakeLists.txt:182](../CMakeLists.txt#L182), [CMakeLists.txt:269](../CMakeLists.txt#L269), [CMakeLists.txt:282](../CMakeLists.txt#L282), [CMakeLists.txt:299](../CMakeLists.txt#L299) | Qt Core RunContract/SolverExecution, owned host, Widgets Workspace и приложение |

`TsunamiUiRunContract` остаётся слоем Qt Core: в нём находятся
`PreparedSolverInput`, `PreparedSolverPorts`, `PreparedBuildingGeometry`, точные
snapshots и object-load модели/вывод. Их подготовка и проверка не требуют
Widgets; панели и взаимодействие с окнами находятся в `TsunamiUiWorkspace`.
Физический reference provider собирается отдельно из simulator checkout при
явном CMake option, а не внутри слоя подготовки UI. BUILD=ON даёт локальную DLL
и tests; отдельный default-OFF `TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE`
управляет включением этой отдельно лицензированной DLL и её LICENSE/NOTICE/
README в local install/package. Без BUNDLE DLL выбирается внешним файлом.

`src/model` содержит документы, проверки, геометрическую подготовку и модели
результатов. Наличие вычислений геометрии здесь не означает реализацию
численного solver в Qt. Физическая эволюция находится за публичным API либо
за отдельным legacy CLI-путём.

`NskTshSolverHost` использует Qt Core application entry и `TsunamiUiSolverExecution`.
GUI dispatch/query не загружает provider; explicit query/solve происходит в child.
SDK v3 source example — искусственный conformance signal, не installed DLL и
не numerical/physics qualification. Host/PDB входят в default UI package.

## 2. M0 — проект, сохранение и рабочая сессия

| Код | Что искать |
|---|---|
| [WorkspaceDocument.h:144](../src/model/WorkspaceDocument.h#L144), [WorkspaceDocument.cpp:1086](../src/model/WorkspaceDocument.cpp#L1086) | Schema6 и миграция1–5: scenario/source bindings, параметры, run profile, ModelDraft, gauges, annotations, layers, views |
| [ModelDraft.h:13](../src/model/ModelDraft.h#L13), [ModelDraft.cpp:45](../src/model/ModelDraft.cpp#L45), [ModelDraft.cpp:114](../src/model/ModelDraft.cpp#L114) | Версионированные domain preparation, buildings и RF draft; bounds, JSON и fingerprint |
| [Project.cpp:149](../src/model/Project.cpp#L149) — `adoptProjectStorage()` | Публикация проверенного документа, моделей и зависимостей |
| [Project.cpp:241](../src/model/Project.cpp#L241) — `captureProjectSave()` | Согласованный снимок перед фоновой записью, guards общего сценария и pending model editors |
| [Project.cpp:294](../src/model/Project.cpp#L294) — `publishProjectSave()` | Проверка результата записи/ревизии; сохранение более новых RAM-изменений |
| [Project.cpp:537](../src/model/Project.cpp#L537) — `setModelDraft()` | Owner-thread validation, source lifetime, общий Undo, dirty и modelDraftChanged |
| [ProjectStorage.cpp:186](../src/model/ProjectStorage.cpp#L186), [ProjectStorage.cpp:236](../src/model/ProjectStorage.cpp#L236) | Перенос source/prepared manifest из draft и сбор зависимостей prepared package |
| [ProjectStorage.cpp:768](../src/model/ProjectStorage.cpp#L768) — `prepare()` | Dependency closure, ссылки и включаемые данные |
| [ProjectStorage.cpp:805](../src/model/ProjectStorage.cpp#L805) — `write()`; [ProjectStorage.cpp:884](../src/model/ProjectStorage.cpp#L884) — `read()` | JSON/HDF5/legacy ZIP64, атомарная публикация и ревизии |
| [AsyncProjectStorage.cpp:41](../src/io/AsyncProjectStorage.cpp#L41) — `run()` | Worker-only I/O и отмена |
| [ProjectMountLease.h:11](../src/model/ProjectMountLease.h#L11), [ProjectAssetPromotion.h:16](../src/model/ProjectAssetPromotion.h#L16) | Lifetime распакованных проектов; перенос долгоживущих ссылок в постоянные assets |
| [Hdf5ProjectArchive.h:7](../src/model/Hdf5ProjectArchive.h#L7), [src/model/ProjectArchive.h](../src/model/ProjectArchive.h) | Внутренние контейнеры, manifest, bounded I/O и контроль payload |
| [ProjectStorageDialog.cpp:12](../src/ui/ProjectStorageDialog.cpp#L12) | Выбор состава данных без выбора HDF5/ZIP |
| [MainWindow.cpp:857](../src/ui/MainWindow.cpp#L857), [MainWindow.cpp:945](../src/ui/MainWindow.cpp#L945), [MainWindow.cpp:1034](../src/ui/MainWindow.cpp#L1034), [MainWindow.cpp:1099](../src/ui/MainWindow.cpp#L1099) | Save/Open/close, согласование pending edits всех общих окон и veto конфликтов |

**Различать:** prepared package хранит уже построенную геометрию, а
`ModelDraft::domainPreparation` — ещё не завершённую authoring-форму.
Оба locator/source проходят через ProjectStorage; восстановление draft не
подменяет повторную проверку готового пакета. M0.1/M3.1 реализованы в коде;
проверки P0 Save/Open/Undo/конфликтов пройдены.
Необязательный `domainPreparation.raster_import` содержит source convention,
регистрацию и NODATA; существующие версии schemas не менялись. Старый draft
без поля сохраняет автоматические соглашения и прежний fingerprint до правки.

Тесты: [ProjectStorageTests.cpp:175](../tests/ProjectStorageTests.cpp#L175)
(конфликт сохранения), [ProjectStorageTests.cpp:267](../tests/ProjectStorageTests.cpp#L267)
(перенос), [ProjectStorageWorkflowTests.cpp:169](../tests/ProjectStorageWorkflowTests.cpp#L169)
(UI storage), [ScenarioSaveWorkflowTests.cpp:189](../tests/ScenarioSaveWorkflowTests.cpp#L189)
(новые изменения во время Save), [tests/ProjectMountConsumerTests.cpp](../tests/ProjectMountConsumerTests.cpp)
(lifetime потребителей). Новое P0-покрытие:
[ModelDraftProjectWorkflowTests.cpp:115](../tests/ModelDraftProjectWorkflowTests.cpp#L115)
(JSON/HDF5/ZIP64 и relocation),
[ModelDraftProjectWorkflowTests.cpp:251](../tests/ModelDraftProjectWorkflowTests.cpp#L251)
(migration), [ModelDraftProjectWorkflowTests.cpp:272](../tests/ModelDraftProjectWorkflowTests.cpp#L272)
(pending editors и Undo общих окон).
Закрытие с Save и отмена закрытия с невалидным текстом:
[ModelDraftProjectWorkflowTests.cpp:337](../tests/ModelDraftProjectWorkflowTests.cpp#L337),
[ModelDraftProjectWorkflowTests.cpp:367](../tests/ModelDraftProjectWorkflowTests.cpp#L367).
Измеренная история P0 и последующих изменений — в центральной readiness matrix.

## 3. M1 — загрузка данных

Текущий metadata increment (verification in progress):

| Код | Ответственность |
|---|---|
| [DataSourceInspector.h](../src/ui/DataSourceInspector.h), [DataSourceInspector.cpp:152](../src/ui/DataSourceInspector.cpp#L152) | Bounded source metadata, normalization/registration/coverage/SHA, source-vs-loaded preview comparison, explicit repair/preview/recheck/cancel; narrow two-column layout |
| [DataSourceInspector.cpp:267](../src/ui/DataSourceInspector.cpp#L267) — refresh/watch/state | File/parent watchers, immutable source request, stale/cancel guards и сильные `verifiedDisplayedSource/contextKey` для source-only ROI; Ready/Problems отдельно от numeric identity |

| Код | Что искать |
|---|---|
| [MainWindow.cpp:1301](../src/ui/MainWindow.cpp#L1301) — `loadBathymetry()` | Пользовательский вход, progress/cancel и публикация новой сетки |
| [RasterSource.h:12](../src/model/RasterSource.h#L12), [RasterSource.cpp:451](../src/model/RasterSource.cpp#L451) — `read()` | Общий ASC/Z/HDF5 reader; positive_up, явная маска, регистрация, оригинальный source SHA, bounds и отмена |
| [RasterSource.cpp:355](../src/model/RasterSource.cpp#L355), [RasterSource.cpp:397](../src/model/RasterSource.cpp#L397) | Строгие RasterImportOptions и version-1 normalization record |
| [GridDataset.cpp:69](../src/model/GridDataset.cpp#L69) — `loadRaster()`; [GridDataset.cpp:126](../src/model/GridDataset.cpp#L126) — `loadFile()` | Общий reader и depth-представление для viewer; прежних самостоятельных ASC/Z парсеров здесь больше нет |
| [GridDataset.h:61](../src/model/GridDataset.h#L61) — `RowStorage`; [GridDataset.h:57](../src/model/GridDataset.h#L57) — `isValidCell()` | Полный raster в RAM; маска/NODATA независимо от наличия геопривязки |
| [DomainBuilderWidget.cpp:716](../src/ui/DomainBuilderWidget.cpp#L716), [MainWindow.cpp:1148](../src/ui/MainWindow.cpp#L1148) | Source options, Preview source raster и передача тех же настроек в viewer |
| [Project.cpp:532](../src/model/Project.cpp#L532), [MainWindow.cpp:1117](../src/ui/MainWindow.cpp#L1117) | Настройки источника по совпадающему пути; изменённая интерпретация блокирует legacy-input Run до повторного preview |
| [AsyncGridLoader.cpp:53](../src/io/AsyncGridLoader.cpp#L53) — `run()` | Чтение в staged grid и передача готовой модели |
| [Hdf5Raster.h:27](../src/io/Hdf5Raster.h#L27), [src/io/Hdf5BoundedRead.h](../src/io/Hdf5BoundedRead.h) | Численный raster HDF5; типы, размеры, chunks, bounds |
| [src/model/ParameterSet.cpp](../src/model/ParameterSet.cpp), [src/model/ParameterSnapshot.h](../src/model/ParameterSnapshot.h) | Транзакционный `.par` import/export и authoritative snapshot |
| [MainWindow.cpp:1387](../src/ui/MainWindow.cpp#L1387) — `exportBathymetryHdf5()` | Экспорт численной сетки с отменой |
| [AsyncPackageLoader.h:12](../src/io/AsyncPackageLoader.h#L12), [AsyncPackageLoader.h:49](../src/io/AsyncPackageLoader.h#L49) | Пакеты результатов и отдельные кадры в workers |
| [Project.cpp:1077](../src/model/Project.cpp#L1077) — `requestResultPackage()` | Общая асинхронная загрузка с run ID и manifest SHA |

Проектный контейнер и численный raster — разные HDF5-контракты. Оба читает UI;
из этого не следует требование HDF5 к solver DLL. Схемы:
[HDF5_STORAGE.md](HDF5_STORAGE.md).

ASC по умолчанию содержит высоты вверх и допускает corner/center headers.
Z по умолчанию содержит глубины вниз; регистрация и NODATA задаются явно,
причём отсутствие регистрации не отменяет маску. HDF5 `bathymetry_depth` /
`terrain_elevation` в метрах определяют знак авторитетно. Нормализация не
выполняет перепроецирование и не меняет оригинальные source bytes.

Тесты: [GridDatasetTests.cpp:458](../tests/GridDatasetTests.cpp#L458)
(отмена/сохранение прежних данных), [tests/Hdf5RasterTests.cpp](../tests/Hdf5RasterTests.cpp),
[tests/Hdf5BoundedReadTests.cpp](../tests/Hdf5BoundedReadTests.cpp),
[tests/AsyncPackageLoaderTests.cpp](../tests/AsyncPackageLoaderTests.cpp),
[tests/Hdf5WorkflowTests.cpp](../tests/Hdf5WorkflowTests.cpp).
Новый targeted-контур: [tests/RasterSourceTests.cpp](../tests/RasterSourceTests.cpp),
[tests/RasterImportWorkflowTests.cpp](../tests/RasterImportWorkflowTests.cpp),
[tests/RasterSolverInputTests.cpp](../tests/RasterSolverInputTests.cpp),
[tests/RasterPipelineWorkflowTests.cpp](../tests/RasterPipelineWorkflowTests.cpp).
Эти suites проверяют общий numerical interpretation contract; фактические результаты — в readiness.

## 4. M2 — построение модели, сеток и мешей

Текущие inspector/quality additions: [PreparedDomainInspector.cpp:115](../src/ui/PreparedDomainInspector.cpp#L115)
показывает draft estimates отдельно от admitted manifest, root/child sizes,
parent/ratio/spacing, budget/errors и mesh summary. [DomainBuilderWidget.h](../src/ui/DomainBuilderWidget.h)
связывает source inspection, подготовку, выбор уровней и mesh/hierarchy visibility.
Эти изменения VERIFICATION_IN_PROGRESS, без численной физики.

| Код | Что искать |
|---|---|
| [DomainBuilderWidget.cpp:679](../src/ui/DomainBuilderWidget.cpp#L679), [DomainBuilderWidget.cpp:915](../src/ui/DomainBuilderWidget.cpp#L915) | Полный authoring state и commit общего draft с проверкой конфликтов |
| [DomainBuilderWidget.cpp:1126](../src/ui/DomainBuilderWidget.cpp#L1126) — `startPreparation()` | Подтверждение draft, снимок формы, запуск локального worker и состояние операции |
| [AsyncDomainPreparation.cpp:11](../src/io/AsyncDomainPreparation.cpp#L11) — `run()` | Worker построения без solver executable |
| [LocalDomainPreparation.cpp:176](../src/model/LocalDomainPreparation.cpp#L176) | Проверки source/CRS/datum, crop, регулярные сетки, иерархия, manifest |
| [LocalDomainPreparation.cpp:199](../src/model/LocalDomainPreparation.cpp#L199) | RasterSource с бюджетами подготовки; геопривязка обязательна, NODATA выбранного crop отклоняется до staging |
| [DomainBuilderWidget.cpp:1042](../src/ui/DomainBuilderWidget.cpp#L1042) — `preparationOptions()` | Чистый снимок подтверждённых параметров; исходные raster options передаются worker без CLI flags |
| [DomainPreparationSpec.cpp:46](../src/model/DomainPreparationSpec.cpp#L46) — `validateDefinition()` | Правила parent/child, ROI, ratio, глубины, пересечений и budgets |
| [LocalPreparedMesh.cpp:80](../src/model/LocalPreparedMesh.cpp#L80), [LocalPreparedMesh.cpp:128](../src/model/LocalPreparedMesh.cpp#L128), [LocalPreparedMesh.cpp:196](../src/model/LocalPreparedMesh.cpp#L196) | Базовые треугольники, longest-edge refinement, критерии и границы |
| [PreparedMeshValidation.cpp:211](../src/model/PreparedMeshValidation.cpp#L211) | Строгая проверка Gmsh и supported mesh generator contract |
| [PreparedDomain.cpp:279](../src/model/PreparedDomain.cpp#L279) — `load()` | Admission подготовленного пакета и его зависимостей |
| [PreparedDomain.cpp:585](../src/model/PreparedDomain.cpp#L585) | Ограничения генерируемого runup/DG-профиля |
| [DomainBuilderWidget.cpp:759](../src/ui/DomainBuilderWidget.cpp#L759), [DomainBuilderWidget.cpp:1168](../src/ui/DomainBuilderWidget.cpp#L1168) | Восстановление формы из проекта и отдельное повторное admission prepared manifest |

Поток: **форма → общий `ModelDraft` → `DomainPreparationSpec` → локальная геометрия → файлы и
manifest → `PreparedDomain` → численная подготовка M4**. Не направлять новый
импорт или редактирование напрямую в DLL, минуя проверки модели.
Входная нормализация та же, что у viewer. NODATA вне выбранного crop разрешён;
попавшие в crop masked-клетки дают явную ошибку. Новые V1/V2 manifests имеют
необязательный корневой `normalization`; старые V1/V2 без поля читаются.
Admission проверяет согласованность регистрации normalization/crop/grid.

Тесты: [LocalDomainPreparationTests.cpp:82](../tests/LocalDomainPreparationTests.cpp#L82),
[LocalDomainPreparationTests.cpp:177](../tests/LocalDomainPreparationTests.cpp#L177),
[LocalDomainBuilderWorkflowTests.cpp:48](../tests/LocalDomainBuilderWorkflowTests.cpp#L48)
(построение без solver), [tests/PreparedMeshValidationTests.cpp](../tests/PreparedMeshValidationTests.cpp),
[tests/PreparedDomainTests.cpp](../tests/PreparedDomainTests.cpp).
Рабочий цикл новых Z/HDF5 входов и source-option invalidation описан в
[RasterImportWorkflowTests.cpp:219](../tests/RasterImportWorkflowTests.cpp#L219);
runtime этого инкремента и сохранение полного контекста повтора проверены.

## 5. M3 — редактирование модели

Новый ROI increment (verification in progress):

| Код | Ответственность |
|---|---|
| [DomainMapTools.h](../src/ui/DomainMapTools.h), [DomainMapTools.cpp](../src/ui/DomainMapTools.cpp) | Root/existing child selector, Draw/Move/Resize/Finish/Cancel, source-cell scene geometry и parent-cell snapping; activation veto до mutation и повторный context/pending check после hook |
| [DomainMapController.cpp:103](../src/ui/DomainMapController.cpp#L103), [DomainMapController.cpp:135](../src/ui/DomainMapController.cpp#L135), [DomainMapController.cpp:168](../src/ui/DomainMapController.cpp#L168) | Inspector verified SOURCE only; full definition/extent/NODATA/budget admission; optimistic shared draft commit, one Undo и prepared-manifest invalidation; stale/suspended rectangle retained |

| Код | Что искать |
|---|---|
| [ParameterEditorWidget.cpp:101](../src/ui/ParameterEditorWidget.cpp#L101), [ParameterEditorWidget.cpp:415](../src/ui/ParameterEditorWidget.cpp#L415) | Время/потоки/шаги/источники и проверка числового ввода |
| [ScenarioDocument.h:32](../src/model/ScenarioDocument.h#L32) | Lossless canonical JSON draft, поля, revision/dirty и ссылки на raster |
| [ScenarioEditor.cpp:376](../src/ui/ScenarioEditor.cpp#L376), [ScenarioEditor.cpp:528](../src/ui/ScenarioEditor.cpp#L528) | Редактирование canonical config; обязательный Save/Cancel перед Run |
| [src/ui/AsyncScenarioSave.h](../src/ui/AsyncScenarioSave.h) | Фоновое сохранение сценария с owned assets |
| [DomainHierarchyEditor.cpp:190](../src/ui/DomainHierarchyEditor.cpp#L190), [DomainHierarchyEditor.cpp:210](../src/ui/DomainHierarchyEditor.cpp#L210), [DomainHierarchyEditor.cpp:235](../src/ui/DomainHierarchyEditor.cpp#L235) | Транзакционное изменение JSON иерархии, добавление и удаление ветви |
| [WorkspaceMapTools.h:29](../src/ui/WorkspaceMapTools.h#L29), [WorkspaceMapTools.cpp:313](../src/ui/WorkspaceMapTools.cpp#L313) | Gauge placement, annotations, profile picking и проверка координат |
| [Project.cpp:521](../src/model/Project.cpp#L521), [Project.cpp:564](../src/model/Project.cpp#L564), [Project.cpp:586](../src/model/Project.cpp#L586) | Валидируемая публикация run profile, gauges и полилинии в общий документ |
| [Project.cpp:769](../src/model/Project.cpp#L769), [Project.cpp:809](../src/model/Project.cpp#L809), [Project.cpp:817](../src/model/Project.cpp#L817) | Workspace Undo/Redo; 32 снимка, включая подтверждённый ModelDraft, без отката file/model lifetime |
| [DomainBuilderWidget.cpp:864](../src/ui/DomainBuilderWidget.cpp#L864), [DomainBuilderWidget.cpp:901](../src/ui/DomainBuilderWidget.cpp#L901), [DomainBuilderWidget.cpp:915](../src/ui/DomainBuilderWidget.cpp#L915) | Связь с Project, синхронизация форм, сохранение невалидного/конфликтующего pending текста |
| [BuildingEditor.h:21](../src/ui/BuildingEditor.h#L21), [BuildingEditor.cpp:587](../src/ui/BuildingEditor.cpp#L587) | Редактор объектов и RF draft: atomic apply, duplicate/remove и разрешение конфликтов |
| [MainWindow.cpp:1195](../src/ui/MainWindow.cpp#L1195) | Общий settle guard перед Save, Undo/Redo и запуском; close предлагает Cancel либо явный discard |

Координаты аннотаций и полилинии — samples `(column,row)`. Мареографы используют
физическую регистрацию сетки. Нельзя интерпретировать sample indices как CRS
или метры без явного преобразования.

Тесты: [DomainHierarchyEditorTests.cpp:36](../tests/DomainHierarchyEditorTests.cpp#L36),
[DomainHierarchyEditorTests.cpp:82](../tests/DomainHierarchyEditorTests.cpp#L82),
[WorkspaceMapToolsTests.cpp:58](../tests/WorkspaceMapToolsTests.cpp#L58),
[WorkspaceEditingTests.cpp:218](../tests/WorkspaceEditingTests.cpp#L218),
[ScenarioEditorTests.cpp:43](../tests/ScenarioEditorTests.cpp#L43),
[ScenarioSaveWorkflowTests.cpp:189](../tests/ScenarioSaveWorkflowTests.cpp#L189).
Новое P0-покрытие: [BuildingEditorTests.cpp:58](../tests/BuildingEditorTests.cpp#L58),
[BuildingEditorTests.cpp:122](../tests/BuildingEditorTests.cpp#L122),
[ModelDraftProjectWorkflowTests.cpp:302](../tests/ModelDraftProjectWorkflowTests.cpp#L302),
[tests/DomainDraftWorkflowTests.cpp](../tests/DomainDraftWorkflowTests.cpp)
(восстановление полной формы, pending state и invalidation готовой геометрии).
Эти тесты содержат runtime-сценарии; состояние конкретного исполнения смотрите в readiness.

## 6. M4 — настройка, запуск и история расчёта

Текущий isolated runtime/preflight increment (verification in progress):

| Код | Ответственность |
|---|---|
| [SolverHostProtocol.h](../src/solver/SolverHostProtocol.h), [SolverHostMain.cpp](../src/tools/SolverHostMain.cpp) | App-private bounded control protocol, isolated inspect/run, token/sequence/full process identity, timeout/grace/forced stop, parent liveness |
| [SolverRunJob.cpp:333](../src/solver/SolverRunJob.cpp#L333) — `runIsolated()` | Collision-negative launch, owned journal cancellation/recovery and result admission; чужие owners/directories не присваиваются. Partial staging остаётся диагностикой после crash |
| [SolverModelPreflight.cpp:145](../src/solver/SolverModelPreflight.cpp#L145) | Read-only copied request → numeric/output/building/provider/capability report, no solve/job/results; effective identities, budgets and advisory scope |
| [SimulationRunnerWidget.cpp:224](../src/ui/SimulationRunnerWidget.cpp#L224), [SimulationRunnerWidget.cpp:1989](../src/ui/SimulationRunnerWidget.cpp#L1989) | Async isolated query и `Check Model and Solver`, cancellation/stale guards; actual Run заново захватывает/admit собственные inputs |

| Код | Что искать |
|---|---|
| [RunProfile.h:27](../src/model/RunProfile.h#L27), [RunProfileEditor.cpp:20](../src/ui/RunProfileEditor.cpp#L20) | Engine, provider path, параметры выполнения и вывода |
| [SimulationRunnerWidget.cpp:194](../src/ui/SimulationRunnerWidget.cpp#L194) | Явный выбор/проверка solver library |
| [SimulationRunnerWidget.cpp:559](../src/ui/SimulationRunnerWidget.cpp#L559), [SimulationRunnerWidget.cpp:735](../src/ui/SimulationRunnerWidget.cpp#L735) | Dispatch DLL/legacy CLI и запуск native worker |
| [SimulationRunnerWidget.cpp:1871](../src/ui/SimulationRunnerWidget.cpp#L1871) — `updateLaunchState()` | Недоступный provider и объяснение состояния Run |
| [PreparedSolverInput.cpp:289](../src/solver/PreparedSolverInput.cpp#L289), [PreparedSolverPorts.cpp:101](../src/solver/PreparedSolverPorts.cpp#L101) | Владеющие buffers grid/mesh, наблюдения, output и required capabilities |
| [SolverLibrary.cpp:108](../src/solver/SolverLibrary.cpp#L108), [SolverLibrary.cpp:261](../src/solver/SolverLibrary.cpp#L261) | ABI negotiation, descriptor/capability admission, вызов provider |
| [SolverRunJob.cpp:318](../src/solver/SolverRunJob.cpp#L318) — `run()` | Owned sources, prepared-request/input, progress/log/cancel и terminal outcome |
| [SolverInputSnapshot.h:16](../src/model/SolverInputSnapshot.h#L16) | Точный переносимый снимок численных данных приложения |
| [PreparedSolverInput.cpp:289](../src/solver/PreparedSolverInput.cpp#L289) — `prepare()`; [SolverRunJob.h:29](../src/solver/SolverRunJob.h#L29) | Общий RasterSource для обычного входа DLL; полный ModelDraft и импорт сохраняются в owned History/Repeat |
| [SimulationRunnerWidget.cpp:1856](../src/ui/SimulationRunnerWidget.cpp#L1856) — `rasterLaunchError()` | Legacy CLI с нестандартными import options требует подготовленного canonical scenario |
| [SolverRunStore.cpp:511](../src/model/SolverRunStore.cpp#L511), [SolverRunStore.cpp:813](../src/model/SolverRunStore.cpp#L813), [SolverRunStore.cpp:875](../src/model/SolverRunStore.cpp#L875) | Durable journal, restore и abandoned-owner recovery |
| [SolverResultPackage.cpp:250](../src/solver/SolverResultPackage.cpp#L250), [SolverResultPackage.cpp:474](../src/solver/SolverResultPackage.cpp#L474) | Проверка callbacks, запись и атомарная публикация результата |
| [RunCatalog.cpp:399](../src/model/RunCatalog.cpp#L399), [SimulationRunnerWidget.cpp:1553](../src/ui/SimulationRunnerWidget.cpp#L1553) | Общая история CLI/DLL и действия с выбранным запуском |
| [MainWindow.cpp](../src/ui/MainWindow.cpp) — `prepareCanonicalLaunch()`; [SimulationRunnerWidget.cpp](../src/ui/SimulationRunnerWidget.cpp) | Согласование draft/сценария; каталог передаётся в DLL v3 admission, legacy CLI со зданиями блокируется |
| [PreparedBuildingGeometry.h](../src/solver/PreparedBuildingGeometry.h), [PreparedBuildingGeometry.cpp:361](../src/solver/PreparedBuildingGeometry.cpp#L361) — `prepare()` | Owned sealed-rigid root geometry, owners/faces, CRS/datum и SHA; budgets и отказ неподдержанным моделям |
| [SolverBuildingLoadOutput.h](../src/solver/SolverBuildingLoadOutput.h) | Синхронное копирование объектных callbacks и сохранение result-owned geometry/нагрузок |
| [RunProfileEditor.cpp:172](../src/ui/RunProfileEditor.cpp#L172), [SolverRunJob.cpp:315](../src/solver/SolverRunJob.cpp#L315) | Граница DLL timeout/queue/checkpoint и cooperative cancel + wait |

Публичные заголовки: [API v1](../solver-sdk/include/nsktsh_solver_api.h),
[API v2](../solver-sdk/include/nsktsh_solver_api_v2.h),
[API v3](../solver-sdk/include/nsktsh_solver_api_v3.h). V3 содержит sealed-rigid
геометрию и объектные force/moment callbacks; snapshot schema 3 владеет точными
массивами запроса, schema 1/2 остаются читаемыми. Независимый provider
реализует этот контракт; Qt, C++ STL и проектный контейнер через границу ABI
не передаются. `solver-sdk/examples` — conformance/test-signal примеры,
не квалифицированные физические решатели.
DLL получает depth/mask, вычисленные из того же нормализованного источника,
что viewer/builder. Полный authoring draft удерживается приложением в job
workspace и Repeat; HDF5 и source-import UI не становятся частью ABI.

Legacy CLI: [src/model/RunRequest.h](../src/model/RunRequest.h),
[src/model/TerminalRunManifest.h](../src/model/TerminalRunManifest.h),
[src/model/InstalledToolchainDiscovery.cpp](../src/model/InstalledToolchainDiscovery.cpp)
и CLI-ветви `SimulationRunnerWidget`. DLL имеет собственный durable queue; numerical restart/checkpoint legacy CLI
не следует объявлять поддержанным DLL API без отдельного контракта.

Тесты: [SolverPluginWorkflowTests.cpp:716](../tests/SolverPluginWorkflowTests.cpp#L716)
(нет DLL), [SolverPluginWorkflowTests.cpp:787](../tests/SolverPluginWorkflowTests.cpp#L787)
(HDF5 project → arrays → DLL → viewer),
[SolverPluginWorkflowTests.cpp:891](../tests/SolverPluginWorkflowTests.cpp#L891)
(Cancel), [SolverRunJobTests.cpp:606](../tests/SolverRunJobTests.cpp#L606)
(owned inputs), [SolverRunJobV2Tests.cpp:342](../tests/SolverRunJobV2Tests.cpp#L342)
(epochs/observations/history), [tests/PreparedSolverPortsTests.cpp](../tests/PreparedSolverPortsTests.cpp).

Scoped durable queue интегрируется через
[SolverRunQueue.h:58](../src/model/SolverRunQueue.h#L58),
[SolverRunQueueIndex.h](../src/model/SolverRunQueueIndex.h) и
[SimulationRunnerWidget.cpp:1042](../src/ui/SimulationRunnerWidget.cpp#L1042).
Prepare не решает задачу, Start/пауза явные; metadata scan/open не загружает
provider. Pending entries переживают close/reopen. Queue10 содержит реальные
Windows UI/v2/v3 tests; numerical checkpoint/resume из этого не следует.
Historical11b queue failed; focused Queue13 now passed, Dispatcher13 timed out; common RunNow+Queue dispatcher registry/crash/revoke
changes are post-seal; split14 passed its named groups; full CI remains pending. Earlier Queue10 PASS is historical.

## 7. M5 — анализ результатов

Текущий analysis increment (verification in progress):

| Код | Ответственность |
|---|---|
| [WorkspaceDocument.h:66](../src/model/WorkspaceDocument.h#L66), [AnalysisPanel.cpp:540](../src/ui/AnalysisPanel.cpp#L540), [AnalysisPanel.cpp:573](../src/ui/AnalysisPanel.cpp#L573) | Optional per-view recipe: A/B, reference toggle, interpolation, samples и polyline; shared pending/conflict/Undo и Save/Open |
| [ResultComparison.cpp:214](../src/model/ResultComparison.cpp#L214) — `metricProfileGeometry()` | Admitted numeric root registration/metric CRS → physical profile axes; прочие случаи явно cell-based, без CRS conversion |
| [ResultComparison.cpp:131](../src/model/ResultComparison.cpp#L131), [ResultComparison.cpp:200](../src/model/ResultComparison.cpp#L200) | Exact-grid masked norms L1/L2/RMS/max/support area/counts/mask SHA; units и weights сохраняются |
| [AnalysisPanel.cpp:964](../src/ui/AnalysisPanel.cpp#L964), [ResultComparison.h](../src/model/ResultComparison.h) | Comparison report, source/reference manifest SHA, recipe/grid/distance context и нормы в export; history inputs/DLL для просмотра не нужны |

| Код | Что искать |
|---|---|
| [TerminalRunManifest.h:24](../src/model/TerminalRunManifest.h#L24), [TerminalResultIndex.h:88](../src/model/TerminalResultIndex.h#L88) | Run/artifact ledger и типизированные result datasets |
| [ResultDataset.cpp:364](../src/model/ResultDataset.cpp#L364), [ResultDataset.cpp:879](../src/model/ResultDataset.cpp#L879) | Package admission, frame read requests, LRU и byte budget |
| [GridViewerWidget.cpp:656](../src/ui/GridViewerWidget.cpp#L656) — `selectWorkspaceResult()` | Выбор поля/результата конкретного окна, stale-selection guards |
| [NativeResultIndex.cpp:206](../src/model/NativeResultIndex.cpp#L206), [NativeResultIndex.cpp:230](../src/model/NativeResultIndex.cpp#L230) | Epoch geometry, raw native arrays, verification и root projection |
| [PreparedResultGeometry.h:75](../src/model/PreparedResultGeometry.h#L75), [GridScene.cpp:465](../src/ui/GridScene.cpp#L465) | Timeline геометрии и отображение mesh/hierarchy edges |
| [AnimationPlayer.h:23](../src/ui/AnimationPlayer.h#L23), [AnimationPlayer.cpp](../src/ui/AnimationPlayer.cpp), [AnimationPlaybackSchedule.h:14](../src/ui/AnimationPlaybackSchedule.h#L14) | FrameIndex/PhysicalTime, saved physical time schedule, pause/seek/speed/loop; async source/id/generation acknowledgement, FrameIndex one frame/callback |
| [WorkspaceDocument.h:80](../src/model/WorkspaceDocument.h#L80), [WorkspaceDocument.cpp:573](../src/model/WorkspaceDocument.cpp#L573), [MainWindow.cpp:774](../src/ui/MainWindow.cpp#L774) | Per-view shared mode/speed/loop settings, Project history/SaveOpen, no autoplay on restore |
| [NativeResultAnalysis.h:79](../src/model/NativeResultAnalysis.h#L79), [NativeResultAnalysisTests.cpp:51](../tests/NativeResultAnalysisTests.cpp#L51) | Saved native DOFs: point/element/polyline/exact-time series, epoch/boundary/mask/provenance. Evaluator, panel, shared recipe и exports scoped-проверены; sealed11b UX review пройден; post-seal hidden errors/controls broader runtime admission pending |
| [ProfileTool.cpp:154](../src/ui/ProfileTool.cpp#L154), [CoastHistogramTool.cpp:117](../src/ui/CoastHistogramTool.cpp#L117) | Разрез строки/столбца и береговая выборка |
| [GaugePanel.cpp:229](../src/ui/GaugePanel.cpp#L229), [GaugePanel.cpp:391](../src/ui/GaugePanel.cpp#L391) | Async series, временные графики и CSV |
| [BuildingLoadSeries.h](../src/model/BuildingLoadSeries.h), [BuildingLoadPanel.h](../src/ui/BuildingLoadPanel.h), [AnalysisPanel.cpp](../src/ui/AnalysisPanel.cpp) | Result-owned object-load reader, выбор объекта, графики сил/моментов, CSV и graph export; VERIFIED для bounded hydrostatic cycle |
| [AnalysisPanel.cpp:546](../src/ui/AnalysisPanel.cpp#L546), [AnalysisPanel.cpp:603](../src/ui/AnalysisPanel.cpp#L603) | Сравнение A/B и polyline profile |
| [ResultComparison.cpp:112](../src/model/ResultComparison.cpp#L112) — `subtract()` | Exact-grid/time/context admission, матрица A−B и min/max разности |
| [AnalysisExport.h:28](../src/ui/AnalysisExport.h#L28), [AnalysisPanel.cpp:816](../src/ui/AnalysisPanel.cpp#L816) | PNG/SVG/PDF/CSV, PNG sequence, FFmpeg с actual time intervals |
| [RunDiagnostics.h:13](../src/model/RunDiagnostics.h#L13), [AnalysisPanel.cpp:348](../src/ui/AnalysisPanel.cpp#L348) | CFL, масса, mesh epochs и per-level stepping diagnostics |

Здесь важно различать исходные native DOFs, raster projection и прямые
observations provider. Текущий обычный raster-анализ не равен прямому DG
polynomial sampling. Совпадение checksum подтверждает целостность результата,
а не физическую или научную корректность solver.

Тесты: [ResultSelectionTests.cpp:407](../tests/ResultSelectionTests.cpp#L407),
[ResultComparisonTests.cpp:85](../tests/ResultComparisonTests.cpp#L85),
[AnalysisPanelTests.cpp:228](../tests/AnalysisPanelTests.cpp#L228),
[SolverV2WorkflowTests.cpp:390](../tests/SolverV2WorkflowTests.cpp#L390),
[PreparedResultGeometryTests.cpp:437](../tests/PreparedResultGeometryTests.cpp#L437),
[VideoExportTests.cpp:61](../tests/VideoExportTests.cpp#L61).
Видео-тест может пропускаться без FFmpeg: выполнение MP4-проверки подтверждает
его runtime report, а не одно присутствие в списке CTest.

## 8. M6 — тесты, CI, диагностика и поставка

| Код/артефакт | Назначение |
|---|---|
| [CMakeLists.txt:619](../CMakeLists.txt#L619), [CMakeLists.txt:845](../CMakeLists.txt#L845) | Регистрация Qt model/widget suites через общий wrapper |
| [tests/RunQtTest.cmake](../tests/RunQtTest.cmake) | Offscreen, изоляция окружения и сохранение Qt reports |
| [CMakeLists.txt:784](../CMakeLists.txt#L784) | Условные реальные CPU ProducerConsumer/Runup/HierarchyDg/DynamicRunup tests при заданном `TSUNAMI_CPU_EXECUTABLE` |
| [tests/ProjectStorageResourceProbe.cpp](../tests/ProjectStorageResourceProbe.cpp), [tests/RunStorageDiskFailureProbe.ps1](../tests/RunStorageDiskFailureProbe.ps1) | Измеряемые memory/disk/cancel/heartbeat и ресурсные отказы |
| [scripts/Invoke-WindowsCi.ps1](../scripts/Invoke-WindowsCi.ps1), [.github/workflows/windows-ui.yml](../.github/workflows/windows-ui.yml) | Paired-source CI, exact core SHA, before/after hashes, registry/JUnit/package binding |
| [scripts/Verify-AppLocalRuntime.ps1](../scripts/Verify-AppLocalRuntime.ps1), [scripts/Verify-PortableRelease.ps1](../scripts/Verify-PortableRelease.ps1) | Статические PE imports, checksums/SBOM/provenance и bounded packaged smoke |
| [scripts/Verify-WindowsInstaller.ps1](../scripts/Verify-WindowsInstaller.ps1) | MSI tables и administrative image; не installation lifecycle |
| [scripts/Test-WindowsInstallerLifecycle.ps1](../scripts/Test-WindowsInstallerLifecycle.ps1), [tests/InstallerLifecycleFixture.cpp](../tests/InstallerLifecycleFixture.cpp) | Гостевые install/rollback/replacement/repair/uninstall/reinstall с проверкой данных |
| [scripts/Invoke-InstallerTestVm.ps1](../scripts/Invoke-InstallerTestVm.ps1), [scripts/Reset-InstallerTestVmImage.ps1](../scripts/Reset-InstallerTestVmImage.ps1) | Подготовка и ограниченный запуск собственной тестовой VM, сохранение evidence |
| [src/app/CrashDumpHandler.cpp](../src/app/CrashDumpHandler.cpp), [src/model/DiagnosticBundle.cpp](../src/model/DiagnosticBundle.cpp) | Crash/support диагностика приложения |

Наличие harness или contract-теста не доказывает, что все шесть MSI-транзакций
уже выполнены. Актуальную границу evidence смотреть в
[roadmap, M6](UI_ROADMAP.md#8-m6--проверки-ci-и-поставка) и
[RELEASE_ACCEPTANCE.md](RELEASE_ACCEPTANCE.md).

Оба resource07 профиля завершены и независимо подтверждены для frozen snapshot.
Их runtime/source предшествуют текущим M1/dispatcher followups; это не full
current CI. Числа, identities и negative controls — только в central readiness.
Focused14 mutable-doc scope не распространяется на full CI: все пять guides
должны быть frozen/captured до и после полного текущего CI. CI14 прошёл для
прежнего package; current schema6 требует отдельного полного clean CI.
## 9. Где начинать типовую задачу

| Нужно изменить | Начать с | Затем проверить |
|---|---|---|
| Добавить формат raster | `RasterSource` → `GridDataset` / `LocalDomainPreparation` / `PreparedSolverInput` | Одинаковые units, mask и registration в просмотре, подготовке и owned numeric snapshot |
| Сохранить новое редактируемое свойство | `WorkspaceDocument` → `Project` → редактор | Schema migration, dirty, Save/Open, Undo, несколько окон |
| Добавить правило сгущения/геометрии | `DomainPreparationSpec` → `LocalDomainPreparation` / `LocalPreparedMesh` | Manifest, topology/budget admission, cancellation и отсутствие solver dependency |
| Поддержать возможность DLL | Public SDK → `SolverLibrary` → `PreparedSolverPorts` / input → callbacks | Capability rejection, exact numerical snapshot, protocol failure и result publication |
| Добавить выходное поле/mesh epoch | SDK/result contract → writer/index → `ResultDataset` → viewer | Shape/time/units/geometry/SHA, выбор кадра, reopen и embedded-project closure |
| Добавить инструмент анализа | `AnalysisPanel` / `ResultComparison` / `AnalysisExport` | Источник выбранного окна, единицы, async/cancel, export context и mismatch rejection |

Документы по контрактам: [PROJECT_STORAGE.md](PROJECT_STORAGE.md),
[HDF5_STORAGE.md](HDF5_STORAGE.md), [SOLVER_PLUGIN_ARCHITECTURE.md](SOLVER_PLUGIN_ARCHITECTURE.md),
[DYNAMIC_MESH_LTS_DG.md](DYNAMIC_MESH_LTS_DG.md). Последний содержит историю
численных backend-интеграций; он не заменяет текущую приёмку конкретного DLL provider.

## 10. M7 — застройка, engineering interchange и результаты проверок

| Существующий код | Реализованная семантика / граница |
|---|---|
| [BuildingModel.h:14](../src/model/BuildingModel.h#L14), [BuildingModel.cpp:68](../src/model/BuildingModel.cpp#L68) | Stable ID, Cartesian footprint, отметки/высота/проёмы и descriptive properties. Structural reference — текст, не owned structural asset. |
| [RfDesignProfile.h:12](../src/model/RfDesignProfile.h#L12), [RfDesignProfile.h:32](../src/model/RfDesignProfile.h#L32), [RfDesignProfile.cpp:195](../src/model/RfDesignProfile.cpp#L195) | References/редакции/пункты/applicability; cases только name/description/direction/water level. Draft status не означает выполненную проверку; combinations/typed check result отсутствуют. |
| [BuildingEditor.cpp:119](../src/ui/BuildingEditor.cpp#L119), [BuildingEditor.cpp:275](../src/ui/BuildingEditor.cpp#L275), [BuildingEditor.cpp:587](../src/ui/BuildingEditor.cpp#L587) | Ручной XY preview, каталог и RF authoring, atomic shared commit/conflicts. |
| [BuildingMapTools.h](../src/ui/BuildingMapTools.h), [BuildingMapController.cpp:150](../src/ui/BuildingMapController.cpp#L150), [BuildingMapController.cpp:188](../src/ui/BuildingMapController.cpp#L188) | Terrain authoring: Draw/Finish/Select/Move vertex/Move building/Delete/Cancel; exact source context, suspended pending geometry, shared preview. Это не result-load map. |
| [PreparedBuildingGeometry.cpp:385](../src/solver/PreparedBuildingGeometry.cpp#L385), [PreparedSolverPorts.cpp:101](../src/solver/PreparedSolverPorts.cpp#L101) | Sealed-root owners/faces, units/CRS/datum/SHA и отказ неподдержанному представлению. Hierarchy/mesh/porous требуют новой явной версии контракта. |
| [nsktsh_solver_api_v3.h:60](../solver-sdk/include/nsktsh_solver_api_v3.h#L60), [nsktsh_solver_api_v3.h:78](../solver-sdk/include/nsktsh_solver_api_v3.h#L78) | Building geometry и six-component load callbacks, static root/reference XYZ. Structural response/checks и child-grid raster output не входят в v3. |
| [SolverBuildingLoadOutput.h](../src/solver/SolverBuildingLoadOutput.h), [BuildingLoadSeries.cpp:83](../src/model/BuildingLoadSeries.cpp#L83), [BuildingLoadSeries.cpp:183](../src/model/BuildingLoadSeries.cpp#L183) | Result-owned geometry/loads; strict manifest/artifact/method/units/time/budget admission, immutable original footprint. |
| [BuildingResultMap.h:12](../src/ui/BuildingResultMap.h#L12), [BuildingResultMap.cpp:33](../src/ui/BuildingResultMap.cpp#L33), [BuildingLoadPanel.cpp:147](../src/ui/BuildingLoadPanel.cpp#L147) | Recorded Cartesian map copied from admitted immutable result; up to 65536 vertices, bidirectional object selection, sample/component values/units. Independent of current authoring terrain/catalogue; no engineering check layer yet |
| [BuildingLoadPanel.cpp:327](../src/ui/BuildingLoadPanel.cpp#L327), [BuildingLoadPanel.cpp:334](../src/ui/BuildingLoadPanel.cpp#L334), [AnalysisExport.cpp:229](../src/ui/AnalysisExport.cpp#L229) | CSV/graph exports; существующий comparison JSON report — raster metrics/provenance, не structural engineering report. |
| [ProjectStorage.cpp](../src/model/ProjectStorage.cpp), [ProjectAssetPromotion.cpp](../src/model/ProjectAssetPromotion.cpp) | Проектные assets/dependency closure — точки расширения для structural interchange; текущий structuralReference не импортируется как asset. |

Содержательные тесты, не текущие PASS-счётчики:

- [BuildingEditorTests.cpp:49](../tests/BuildingEditorTests.cpp#L49) и
  [ModelDraftProjectWorkflowTests.cpp:115](../tests/ModelDraftProjectWorkflowTests.cpp#L115):
  реальные формы, общие Undo/conflicts, migration/save/open/relocation.
- [BuildingMapWorkflowTests.cpp](../tests/BuildingMapWorkflowTests.cpp):
  actual toolbar/map gestures, stale contexts/shared windows, source binding.
- [TestPreparedBuildingGeometry.cpp:88](../tests/TestPreparedBuildingGeometry.cpp#L88):
  owners/faces/numeric hashes, polygon/NODATA/capability/cancel/budget negatives.
- [TestSolverBuildingLoadOutput.cpp:204](../tests/TestSolverBuildingLoadOutput.cpp#L204):
  mutated artifact/index/geometry/time/units rejection, budgets/cancellation.
- [BuildingWorkflowTests.cpp:216](../tests/BuildingWorkflowTests.cpp#L216) и
  [BuildingWorkflowTests.cpp:355](../tests/BuildingWorkflowTests.cpp#L355):
  actual Run, result-owned series/exports, History/Repeat, map→numeric→HDF5.
  Recorded-map interaction/values/immutable geometry/portable reopen покрывает
  [BuildingResultMapTests.cpp:95](../tests/BuildingResultMapTests.cpp#L95); это
  не тест ещё отсутствующих combinations/check states/engineering report.

Контрактные требования: [UI_BUILDINGS_RF.md](UI_BUILDINGS_RF.md).
Практический существующий цикл: [BUILDING_WORKFLOW.md](BUILDING_WORKFLOW.md).
Численные/нормативные algorithms и их qualification не реализуются в Qt.

## 11. Обязательный backlog: оставшиеся части и интеграция

Строки разделяют scoped-реализованные части и оставшийся required backlog
полной цели, а не optional release exclusions.
Новые имена модулей ниже — направления реализации, не утверждение существующих файлов.

| Roadmap ID | Недостающее поведение | Существующие точки интеграции и обязательная проверка |
|---|---|---|
| M1.3 | Phase1 bounded inspect/window/crop реализован; viewport/cache и owned arrays followup OPEN | [RasterSource.h:51](../src/model/RasterSource.h#L51), [RasterSource.h:99](../src/model/RasterSource.h#L99), [Hdf5Raster.h:36](../src/io/Hdf5Raster.h#L36), [LocalDomainPreparation.cpp:202](../src/model/LocalDomainPreparation.cpp#L202): original source metadata/hash vs bounded ROI, crop manifest/registration; synthetic logical-HDF proof не является physical large-file/cache test. |
| M1.4 | GIS import/reprojection | [DataSourceInspector.cpp](../src/ui/DataSourceInspector.cpp), [DomainBuilderWidget.cpp](../src/ui/DomainBuilderWidget.cpp): source/target CRS/datum, explicit transform/provenance, datum/axis/units negatives. Current declaration guard не преобразует координаты. |
| M2.4/M3.4/M7.8 | Polygon/holes/tags + mesh/building/structural interchange | [LocalPreparedMesh.h](../src/model/LocalPreparedMesh.h), [PreparedMeshValidation.h](../src/model/PreparedMeshValidation.h), BuildingModel/ProjectStorage: bounded import/export, stable IDs/geometry tags, topology/registration checks и owned assets. |
| M3.2 | Общие scenario/model/bindings transactions | [Project.cpp:787](../src/model/Project.cpp#L787), [ScenarioEditor.cpp:422](../src/ui/ScenarioEditor.cpp#L422), [AsyncScenarioSave.h](../src/ui/AsyncScenarioSave.h): linked assets/pending state, Undo/Redo/SaveOpen; root/child ROI уже использует shared history. |
| M4.4 | Focused14 Queue/Dispatcher PASS; full CI OPEN | [SolverRunQueue.h](../src/model/SolverRunQueue.h), [SolverDispatcher.h:51](../src/solver/SolverDispatcher.h#L51), [SolverDispatcherIndex.h](../src/model/SolverDispatcherIndex.h): split capacity/lifecycle retains both4096 workloads; exact group union independently checked. Terminal broader runtime subset passed; not a full graph/package/MSI PASS. |
| M4.5 | Independent child-grid raster outputs | [nsktsh_solver_api_v3.h](../solver-sdk/include/nsktsh_solver_api_v3.h), [TerminalResultIndex.h](../src/model/TerminalResultIndex.h), [ResultDataset.h](../src/model/ResultDataset.h): new versioned grid/field/time registration, writer/reader and level UI; root raster/global mesh не заменяют child fields. |
| M5.3 | Native workflow scoped-реализован; final UX pending | [NativeAnalysisPanel.h:23](../src/ui/NativeAnalysisPanel.h#L23), [NativeAnalysisPanel.cpp:288](../src/ui/NativeAnalysisPanel.cpp#L288), [WorkspaceDocument.h:91](../src/model/WorkspaceDocument.h#L91), [NativeAnalysisPanelTests.cpp:98](../tests/NativeAnalysisPanelTests.cpp#L98): async query/export, persisted shared recipe/Undo/SaveOpen, explicit gaps/basis/epochs. Sealed11b font/Value/operation rows reviewed; later hidden-error/control changes broader runtime admission pending. |
| M5.4 | Cross-resolution/time-policy comparison — OPEN | [ResultComparison.cpp:146](../src/model/ResultComparison.cpp#L146), [AnalysisPanel.h](../src/ui/AnalysisPanel.h): explicit transfer/time policy, support/mask/provenance and recipe remain required. PhysicalTime playback/settings are implemented; preserve exact-grid comparison. |
| M7.5/M7.7 | Typed engineering request/result/cases/combinations | RfDesignProfile/BuildingModel/public SDK: IDs/coefficients/units/method/provider/assets/manifests; transactional import, per-check statuses и incomplete summary. No numerical strength algorithms in UI. |
| M5.6/M7.6 | Engineering check layer/report — OPEN | BuildingResultMap/BuildingLoadPanel already display immutable footprint/load samples. Add check statuses, cases/combinations, profile/norm/provider/manifests/assumptions report; graph/map alone does not close engineering workflow. |
| M6.5/M6.6 | Version admission реализован, actual higher-version/downgrade OPEN | [ReleaseVersion.cmake:1](../cmake/ReleaseVersion.cmake#L1), [ReleaseVersionTests.cmake](../tests/ReleaseVersionTests.cmake), [Invoke-WindowsCi.ps1:118](../scripts/Invoke-WindowsCi.ps1#L118), [main.cpp:197](../src/main.cpp#L197), [Verify-PortableRelease.ps1:119](../scripts/Verify-PortableRelease.ps1#L119): canonical version/cache/metadata/app token guards. Existing same-version harness ещё не доказывает actual0.1.1package или higher-version lifecycle. |

Полный M6 backlog и все внешние gates — в roadmap; терминальные измерения
и provenance относятся только к центральной readiness matrix.