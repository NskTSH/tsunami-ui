# Roadmap UI: состояние, обязательный backlog и приёмка

Аудит рабочей копии: **2026-11-07**. Активная цель — довести UI до production
**по всем пунктам**, включая P1/P2. Приоритет определяет порядок, а не право
исключить функцию из цели. Общий статус — **IN_PROGRESS / NOT READY**.
[Карта кода](UI_CODE_MAP.md) связывает требования с исходниками и тестами;
[центральная measured matrix](PRODUCTION_READINESS.md) содержит фактические
результаты, историю failed/superseded runs и текущие gates. Здесь нет копии
истории счётчиков: наличие реализации и текущая приёмка обозначаются отдельно.

UI отвечает за загрузку/проверку данных, проект, модель, публичные численные
контракты, запуск, наблюдение, сохранность и анализ. Физические и конструктивные/
нормативные алгоритмы реализует коллега в provider. Это не снимает с UI задачи
структурного interchange, settings/metadata, сочетаний, статусов проверок,
карты воздействий и инженерного отчёта. Профиль нормы не становится выполненным
расчётом после заполнения редакции или имени reviewer.

Текущая платформа поставки — Windows x64 standalone UI, собственный isolated
host и optional external ABI v1/v2/v3 DLL. Без DLL доступны подготовка, проект
и сохранённые результаты; Check/Run явно обращаются к host. Default package
не включает физический provider. Это описание текущей архитектуры, а не
ограничение полного backlog: GIS, out-of-core, geometry/mesh interchange, native
analysis UX, per-child outputs и provider checkpoints остаются обязательными задачами.

Статусы ниже: IMPLEMENTED — код существует; NEEDS_VERIFICATION — текущая
source-bound приёмка не завершена; OPEN — недостающая функциональность.
Результаты прежних bounded increments применимы только к их snapshot.
CI03, large05/06 и installer07 завершились FAILED; nominal05 относится к прежнему runtime.
Frozen CI14 прошёл полный локальный CI и отдельный same-version installer
cycle Recovery11 для schema5/0.1.0. Текущий core16 уже содержит Workspace6,
typed scenario/source bindings, Project CAS и engineering contracts; его
составная регрессия пройдена в явно ограниченном scope. Это не полный CI
нового UI. Общий редактор, native retirement, инженерная панель и export/launch
ещё требуют согласованной интеграции. Оба frozen resource07 профиля также
относятся к своему прежнему runtime. Точные результаты и исходные отказы —
в readiness. Current clean CI, свежая упаковка, exact-source hosted CI,
human pilot, signing и publication остаются OPEN.
Старый [Q0–Q6 план](QT_DEVELOPMENT_PLAN_2026-09-22.md) сохраняет историю.
## 1. Модули и границы приложения

```mermaid
flowchart LR
    M1["M1. Загрузка данных"] --> M2["M2. Построение модели"]
    M2 --> M3["M3. Редактирование модели"]
    M3 --> M4["M4. Настройка и запуск"]
    M4 --> DLL["Подключённый решатель: DLL / public API"]
    DLL --> M5["M5. Анализ результатов"]
    M5 --> M3
    M0["M0. Проект и рабочая сессия"] -.-> M1
    M0 -.-> M2
    M0 -.-> M3
    M0 -.-> M4
    M0 -.-> M5
    M0 --> B["M7 P0: каталог зданий и RF draft"]
    DLL --> L["M7: ограниченный цикл сил/моментов проверен"]
    L -.-> R["Конструктивный provider и проверки РФ"]
```

Это логические модули продукта, а не утверждение, что они уже выделены в
независимые CMake-библиотеки. Сейчас код распределён по `src/ui`, `src/model`,
`src/io`, `src/solver`; `MainWindow` связывает панели.

UI открывает проект, разрешает внешние/встроенные данные, строит сетки и меши,
готовит численные объекты, вызывает решатель и отображает результаты.
HDF5 — внутренняя деталь хранения проекта. Решателю передаются подготовленные
массивы и метаданные через API. Если совместимого решателя нет, запуск
недоступен с объяснением; подготовка и просмотр остаются доступны.
Legacy CLI сохранён как отдельный явно выбираемый engine.

| Модуль | Что есть сейчас | Главная следующая работа |
|---|---|---|
| M0. Проект и сессия | Workspace6, typed scenario/source bindings, private compound CAS/history, ModelDraft с optional engineering, внешние и встроенные данные; core16 storage/Undo/migration проверены | Довести общий editor и lifecycle до пользовательского цикла, затем свежие CI/package/recovery проверки |
| M1. Загрузка данных | Общий reader; новый DataSourceInspector показывает metadata/coverage/problems и verified source identity | Завершить текущую UI приёмку source repair/stale/cancel; out-of-core/GIS — обязательный следующий backlog |
| M2. Построение модели | Подготовка grid/hierarchy/mesh; новый PreparedDomainInspector и quality/selection/visibility controls | Завершить inspection/diagnostics приёмку без solver |
| M3. Редактирование модели | Общий draft, building map; новый cell-aligned source crop/child ROI с конфликтами и Undo | Завершить текущие shared-window/Save/Open/ROI проверки |
| M4. Настройка и запуск | ABI v1/v2/v3; новый advisory preflight и application-owned isolated host, timeout/cancel/history | Завершить crash/hang/ownership/protocol приёмку и свежую поставку host |
| M5. Анализ результатов | Новый saved analysis recipe, admitted metric distances, masked norms и export provenance | Native panel/persistence/export и sealed11b UX scoped-проверены; post-seal control/error followups, comparison transfer и current-source приёмка обязательны |
| M6. Проверки и поставка | Локальный CI, ZIP/MSI, runtime audit, ресурсные проверки | Завершить реальный installer lifecycle, hosted CI и пользовательский пилот |
| M7. Застройка, нагрузки и нормы РФ | Каталог, terrain authoring, ABI v3 и load presentation; RF draft хранится как постановка | UI contracts/metadata/отображение — наш scope; physics/structural qualification — внешний provider |

## 2. M0 — проект и рабочая сессия

**Реализовано.** `Project` и workspace schema6 хранят снимок параметров,
профиль запуска, слои, окна, мареографы, аннотации и выбранные результаты,
а также версионированный `ModelDraft`: форму построителя, здания и RF-постановку.
Проекты схем1–5 мигрируют без выдуманных source bindings или геометрии;
версии до5 получают пустой authoring ModelDraft. Optional engineering и
scenario data проходят строгие отдельные codecs. Core16 добавил private
capture → worker admission → owner CAS с общими document/leases/proof и
существующей историей32 шагов. Общая UI-публикация всех pending форм,
связь original terrain с prepared root, Export/Run и native shutdown ещё
проходят интеграцию; core-проверка не закрывает эти пользовательские циклы.
Окна используют общую модель данных и отдельное состояние представления.
Сохранение проверяет ревизию файла, удерживает исходные данные и не должно
сбрасывать более новые изменения, появившиеся во время фоновой записи.

Пользователь выбирает состав проекта: внешние ссылки, входы внутри проекта
либо входы и результаты внутри проекта. Формат упаковки не выбирается.
Новые проекты со встроенными данными используют HDF5; JSON и прежние ZIP64
проекты читаются. Есть перенос зависимостей, repair входов, leases временных
рабочих копий и постоянные assets. Подробности: [хранение](PROJECT_STORAGE.md).

**M0.1 / P0 — реализовано и проверено.** `domainPreparation`
сохраняет вход, выходной каталог, CRS/datum, crop, сгущение, иерархию,
опции меша/runup и locator prepared manifest. Builder связан с `Project`;
Save, Undo/Redo и закрытие согласуют pending edits, а конфликт двух окон
не затирает локальный текст. Ссылки на источник и prepared package входят
в dependency closure. Готовый пакет и authoring draft остаются отдельными
сущностями: изменение геометрических настроек сбрасывает прежнюю ссылку на пакет
и требует нового построения или явного открытия подходящего артефакта.
Новый необязательный `raster_import` сохраняет направление вертикальных
значений, явную регистрацию и NODATA. Версии workspace 5 и domain draft 1
сохранены: отсутствие поля означает прежние автоматические соглашения и
не меняет старый draft само по себе. Новые поля участвуют в общих Undo/Redo.

**Приёмка M0.1 пройдена:** изменить ещё не построенную модель → Save → закрыть
→ открыть; поля черновика и каталог восстанавливаются. Два окна видят один
подтверждённый draft, конфликтующие правки блокируют commit. Ошибка записи
не делает документ чистым, более новые правки не теряются при фоновой записи.

Для направления M7 в этой же модели хранятся каталог зданий, описательный
выбор будущего представления в потоке, конструктивные заметки и RF-постановка.
Это входит в реализованный authoring P0; здания хранятся в общем документе,
а не во временном overlay окна. Ограниченное terrain-map размещение и общий prepared-geometry preview реализованы; измеренная история — в readiness; CAD/import и новые геометрические представления остаются обязательным backlog.

Точки проверки: [WorkspaceDocument.h:99](../src/model/WorkspaceDocument.h#L99),
[ModelDraft.h:13](../src/model/ModelDraft.h#L13),
[Project.cpp:537](../src/model/Project.cpp#L537),
[MainWindow.cpp:1099](../src/ui/MainWindow.cpp#L1099),
[DomainBuilderWidget.cpp:679](../src/ui/DomainBuilderWidget.cpp#L679).

## 3. M1 — загрузка и подготовка исходных данных

**Реализовано в коде.** Просмотрщик, локальный построитель и подготовка
обычного raster-входа DLL используют один `RasterSource`. Нормализованный
результат — высоты `positive_up` в метрах, северная строка первой, отдельная
маска валидности, регистрация и SHA-256 исходных байтов. Viewer и ABI получают
нужное им depth-представление из этих значений; замаскированные клетки не
становятся физическими глубинами. Фоновые загрузчики сообщают
прогресс и отменяются; новая сетка публикуется после успешного чтения.
Проекты, подготовленные области и результаты открываются через свои строгие
контракты, а не как произвольные наборы файлов. Есть импорт/экспорт `.par`
и экспорт raster в HDF5.

ASC поддерживает согласованные пары `xllcorner/yllcorner` и
`xllcenter/yllcenter`; центры переводятся в угловую регистрацию. По умолчанию
ASC содержит высоты вверх, а Z — глубины вниз. Для Z просмотр в индексных
координатах доступен, но для построения нужны явно заданные нижний левый угол
и положительный размер квадратной ячейки. NODATA для Z задаётся отдельно;
без него конечное число не становится маской по совпадению с условным sentinel.
HDF5 принимает `bathymetry_depth` или `terrain_elevation` в метрах: quantity и
встроенная регистрация авторитетны, конфликтующие overrides отклоняются.

**Текущие границы.** Ordinary full-load grid остаётся RAM-based с прежними
512 MiB/64M-cell limits. Phase1 source inspection/window/crop использует bounded
ROI и сохраняет original dimensions/SHA/registration; это не viewport cache.
Text проходит все tokens/full hash; HDF5 — metadata + window payload + full
encoded-file hash. Source 72 GiB/4G cells и ROI 1M/16 MiB — разные бюджеты.
Post-seal solver-owned arrays ещё broad-runtime admission pending; GIS/reprojection отдельно OPEN.

| ID / приоритет | Следующая работа | Критерий завершения |
|---|---|---|
| M1.1 / P0 — закрыто | Общий нормализованный raster-вход viewer / builder / DLL input | Совпадение координат, маски, физических величин и owned snapshot для ASC/Z/HDF5 подтверждено четырьмя новыми suites и полной регрессией |
| M1.2 / P1 — IMPLEMENTED, verification in progress | Единый экран метаданных и проблем входа | DataSourceInspector показывает формат/единицы/CRS/datum/покрытие/NODATA/SHA, source-vs-preview identity, repair/preview/recheck/cancel; сильный source key инвалидируется при смене данных |
| M1.3 / P2 — PHASE1 IMPLEMENTED/SCOPED VERIFIED, REQUIRED | Bounded source inspect/window/crop, затем tiled/cache UI | Original metadata/SHA/registration отделены от ROI; source 72 GiB/4G cells, ROI 1M/16 MiB, cold bounded root. Full text scan/full encoded hash остаются; viewport cache, downstream owned-array post-seal integration и дальнейшая UI-приёмка OPEN |
| M1.4 / P2 | Отдельный GIS import/reprojection workflow | Конвертация имеет явные исходные/целевые системы, вертикальные соглашения и provenance; отсутствие преобразования не подменяется подписью CRS |

Основания: [RasterSource.cpp:451](../src/model/RasterSource.cpp#L451),
[GridDataset.cpp:69](../src/model/GridDataset.cpp#L69),
[GridDataset.h:61](../src/model/GridDataset.h#L61),
[LocalDomainPreparation.cpp:176](../src/model/LocalDomainPreparation.cpp#L176).

## 4. M2 — построение модели для симуляции

**Реализовано.** Domain and Runup Builder запускает локальный worker приложения,
не требует DLL/CLI решателя для построения. Он вырезает прямоугольную область,
сгущает регулярную сетку, строит дерево вложенных сеток и треугольный меш.
Адаптивная подготовка использует размеры вложенных областей, береговую полосу
и уклон; создаётся конформная longest-edge геометрия. Публикуются Gmsh 2.2,
сетки и manifest с SHA/provenance; readers проверяют полученный пакет.
Подготовка читает ASC/Z/HDF5 через тот же нормализатор, что и просмотр.
Выбранный crop должен состоять из валидных клеток; NODATA за его пределами
допускается. Новый необязательный корневой `normalization` фиксирует исходное
соглашение и преобразование, а `source.sha256` связывает оригинальные байты.
Prepared manifest V1/V2 без этого поля продолжает читаться.

В UI есть настройки иерархии, локальных временных шагов, DG, wet/dry и адаптации
во время расчёта. **Построение исходной геометрии выполняет UI; численную
эволюцию, LTS, адаптацию во времени и накат выполняет выбранный solver provider.**
Исторические CLI-интеграции и ABI-примеры не подтверждают физическую готовность
любой DLL, которую пользователь подключит позднее.

**Границы текущего прототипа:** уже Cartesian CRS/datum; прямоугольная root
область; nearest-cell replication при сгущении. Phase1 подготовки использует
`RasterSource::inspect` с отдельными source defaults: до 72 GiB encoded bytes
и 4G исходных ячеек; затем `readWindow` удерживает только выбранный ROI до
1 000 000 ячеек / 16 MiB decoded values+mask. После refinement root также
ограничен 1 000 000 ячеек. Это bounded crop, не viewport cache. Отдельный dense
viewer/full-read сохраняет прежние caps 512 MiB / 64M ячеек. Source/ROI defaults
не расширяют более узкие hierarchy/run/mesh budgets. Иерархия: до 32 сеток с root,
глубина до 6, ratio 2…8, внутренний отступ и непересекающиеся siblings,
общий бюджет до 1 000 000 ячеек. Принимаются подготовленные меши
`regular_triangles_v1` / `conforming_longest_edge_v1`; это не универсальный
редактор произвольной CAD/GIS-геометрии. Подготовка и запуск имеют разные
лимиты: hierarchy-профиль запуска допускает до 200 000 активных и 300 000
хранимых ячеек. При формировании сценария запуска DG меш ограничен 20 000
треугольников; у adaptive DG дополнительно действует выбранный предел до
20 000. Это не общий предел генератора мешей. Подготовленные hierarchy/DG
сценарии сейчас требуют reflective boundaries и не принимают legacy strip patch.

| ID / приоритет | Следующая работа | Критерий завершения |
|---|---|---|
| M2.1 / P0 — закрыто | Сохраняемый draft и общий нормализованный raster-вход подключены к worker | ASC/Z/HDF5 Preview → Prepare → Save/Open/Undo → scenario/DLL input проверен; изменение импорта/геометрии сбрасывает прежний prepared artifact |
| M2.2 / P1 — IMPLEMENTED, verification in progress | Проверки качества и ограничений до генерации | Source inspection/quality report и существующий geometry admission показывают budgets/причины отказа; estimates отделены от проверенного prepared artifact |
| M2.3 / P1 — IMPLEMENTED, verification in progress | Просмотр уровней и меша до запуска | PreparedDomainInspector показывает root/child dimensions/spacing/parent/ratio и admitted mesh summary; выбор уровня/mesh/hierarchy visibility проверяется без solver |
| M2.4 / P2 | Полигональные границы, отверстия и расширяемый mesh import | Определены поддержанные геометрии и теги; импортированный меш проходит те же проверки ориентации, связности и регистрации |
| M2.5 / P1 — IMPLEMENTED bounded | Постройки и сооружения в расчётной области | `sealed_rigid_cells_v1` компилирует каталог в owners/faces одного static root с SHA; barrier/porous, вложенность и mesh-представление остаются открытыми |

Основания: [LocalDomainPreparation.cpp:176](../src/model/LocalDomainPreparation.cpp#L176),
[DomainPreparationSpec.cpp:46](../src/model/DomainPreparationSpec.cpp#L46),
[LocalPreparedMesh.cpp:80](../src/model/LocalPreparedMesh.cpp#L80),
[PreparedDomain.cpp:585](../src/model/PreparedDomain.cpp#L585).

## 5. M3 — редактирование модели

**Реализовано.** Parameters редактирует параметры и источники `.par` с числовой
проверкой и оценкой CFL. Canonical Scenario редактирует поддержанные поля
RunConfig, входы и provenance, сохраняет неизвестные поля документа и блокирует
запуск со старыми/невалидными изменениями. Domain Hierarchy Editor позволяет
добавить, изменить, переименовать, переподчинить и удалить ветвь сеток.
Карта позволяет поставить мареограф, добавить/изменить аннотацию и выбрать
полилинию профиля. Есть общий Undo/Redo изменений workspace, ограниченный
32 снимками, и синхронизация выбранных свойств окон. Новый authoring P0 включает
в эту историю подтверждённые изменения builder, зданий и RF draft.

**Текущая граница.** Builder и Building Editor публикуют подтверждённые правки
через общий `ModelDraft`; невалидный или конфликтующий ввод остаётся локальным
до применения либо явного discard. `ScenarioDocument` остаётся отдельным
редактируемым документом. Geometry preview рисует модель; прямое редактирование
ROI/узлов меша ещё не реализовано. Размещение/редактирование зданий на terrain
и shared prepared preview добавлены в текущем инкременте с отдельной приёмкой.

| ID / приоритет | Следующая работа | Критерий завершения |
|---|---|---|
| M3.1 / P0 — проверено | Общий `ModelDraft` для builder, зданий и RF-профиля | Подтверждённая правка видна в другом окне; pending/конфликтующие формы не затирают общий документ |
| M3.2 / P1 — REQUIRED | Общая транзакция scenario/bindings/model/map/analysis | Direct root/child ROI и analysis recipe уже входят в Project history; добавить/доказать общий Undo/Redo со scenario-owned assets и связями, pending forms и Save/Open |
| M3.3 / P1 — IMPLEMENTED, verification in progress | Графическое редактирование расчётных областей | DomainMapTools/Controller: Draw/Move/Resize/Cancel для root crop и существующего child ROI, parent-cell snapping, exact verified SOURCE only, NODATA/budget/full-definition admission, optimistic shared draft/Undo и invalidation prepared manifest |
| M3.4 / P2 | Редактирование поддержанных геометрических объектов | Отдельно определить потребность в узлах/рёбрах, береговых полигонах и boundary tags; реализовывать после выбора геометрического контракта M2.4 |
| M3.5 / P0 — IMPLEMENTED bounded | Редактор зданий и сооружений | Ручной ввод, Draw/Finish/Select/Move/Delete/Cancel, suspended-context/conflict guards, shared preview и Save/Open/Undo/Run реализованы; измеренная история — в readiness |

Основания: [ScenarioEditor.cpp:528](../src/ui/ScenarioEditor.cpp#L528),
[DomainHierarchyEditor.cpp:210](../src/ui/DomainHierarchyEditor.cpp#L210),
[WorkspaceMapTools.h:29](../src/ui/WorkspaceMapTools.h#L29),
[Project.cpp:537](../src/model/Project.cpp#L537),
[BuildingEditor.cpp:587](../src/ui/BuildingEditor.cpp#L587),
[DomainBuilderWidget.cpp:915](../src/ui/DomainBuilderWidget.cpp#L915).

## 6. M4 — настройка и запуск симуляции

**Реализовано.** Simulation Console и Run Profile задают engine, библиотеку и
поддержанные параметры выполнения. Явные Check/Run загружают DLL только в
application-owned `NskTshSolverHost`; открытие проекта не запускает native code.
Проверяются
ABI, identity и capabilities. UI владеет входами и точными численными снимками,
передаёт внутренний control request отдельному host, принимает прогресс/лог/результаты и публикует
проверенный пакет. Есть отмена, долговременная история DLL, восстановление
завершённых исходов, открытие результатов и повтор как новый несохранённый проект.
ABI v2 добавляет gauges и native triangle fields/geometry epochs; v1 сохранён.
Независимый ABI v3 добавляет sealed-rigid geometry и объектные силы/моменты;
schema 3 сохраняет точный численный запрос зданий. История приёмки — в readiness.

`Check Model and Solver` фоново готовит read-only advisory report: effective
numeric inputs/output ports/buildings, budgets, provider identity/capabilities
и SHA. Query изолирован; solve/job/history/results не создаются. Run повторяет
admission на собственных захваченных входах; старый report не является пропуском.
Host поддерживает hard timeout 1 с…7 суток, cooperative cancellation с bounded
grace и последующим forced stop только своего child. PID/start token/executable
identity связывает journal/recovery; collisions и чужой owner отклоняются.
После crash/forced stop частичные job/staging artifacts сохраняются для
диагностики/проверенного recovery, а не удаляются молча.

Legacy CLI имеет собственные queue/restart/checkpoint возможности. DLL-путь имеет explicit durable queue; numerical restart/checkpoints требуют
отдельного provider contract и не следуют из queue close/reopen.
Отдельного result port для каждой дочерней регулярной сетки у API v1/v2/v3 пока
нет: возвращаются root raster и/или global triangle mesh epochs.
Общая DLL-подготовка по-прежнему отвергает
`urban_porous_drag` и включённые raster `structures`/`roughness`. Готовые настройки
canonical scenario не означают их поддержку provider. Каталог зданий идёт
отдельным typed v3 путём с обеими capabilities, rigid cells и object loads.
Optional `coastal-structures-reference-cpu` собирается только при явном
`TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE=ON` (default OFF) и вычисляет
ограниченный компонент `hydrostatic_exterior_pressure_v1`. Его наличие в коде
не означает квалификацию полной цунами-нагрузки или проверку устойчивости.
Сборка DLL не включает её в пакет UI: отдельный
`TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE` тоже default OFF; при ON требует
BUILD=ON и добавляет DLL с simulator LICENSE/NOTICE и provider README в local
install. UI и внешняя DLL сохраняют отдельные границы поставки.
Подробности и публичная граница: [solver architecture](SOLVER_PLUGIN_ARCHITECTURE.md)
и [SDK](../solver-sdk/README.md).

| ID / приоритет | Следующая работа | Критерий завершения |
|---|---|---|
| M4.1 / P0 — текущая UI приёмка | Поддержанный standalone UI/host/API profile | Solver-independent UI и внешние ABI v1/v2/v3; SDK conformance показывает протокол, не физику. Current full regression/package ещё pending |
| M4.2 / P1 — IMPLEMENTED, verification in progress | Structured model/provider preflight | Captured read-only report, cancellation/stale-response guards, isolated query, effective numeric hashes/ports/caps; Run заново проверяет собственный request |
| M4.3 / P1 — IMPLEMENTED, verification in progress | Isolated host для query/solve | GUI без provider load; crash/hang/timeout/cancel/close, full process identity, collision-negative и durable recovery требуют финальной проверки |
| M4.4 / P2 — IMPLEMENTED, FOCUSED14 PASS / FULL CI OPEN | DLL queue и provider restart/checkpoint | Queue и Dispatcher capacity/lifecycle scoped14 прошли с сохранёнными workloads; broader runtime subset получил terminal PASS. Это не full CI/release. Numerical checkpoint/resume остаётся отдельно OPEN |
| M4.5 / P1 | Определить выдачу результатов дочерних regular grids | Версионированный контракт связывает grid ID, регистрацию, поле и время; UI проверяет и показывает каждый поддержанный уровень |
| M4.6 / P1 — численный building cycle проверен | Застройка, нагрузки и конструктивный provider | V3 ports, sealed rigid cells, object loads и optional provider проверены; structural response и его provider остаются открытыми |

Основания: [SimulationRunnerWidget.cpp:1871](../src/ui/SimulationRunnerWidget.cpp#L1871),
[RunProfileEditor.cpp:172](../src/ui/RunProfileEditor.cpp#L172),
[SolverRunJob.cpp:315](../src/solver/SolverRunJob.cpp#L315).

## 7. M5 — анализ результатов симуляции

**Реализовано.** Проверенные manifest/index связывают запуск, поля, временные
кадры, сетку, численные артефакты и gauges. Есть карта со слоями/палитрами,
Timeline, профили, береговая гистограмма, временные графики мареографов,
сравнение A−B и диапазон разности. Поддержаны native mesh epochs и их визуализация.
Доступны экспорт карт, графиков, CSV, PNG-последовательности и MP4 через FFmpeg.
Результаты можно открыть без исходной DLL и исследовать в нескольких окнах.

**Реализовано в текущем UI increment, verification in progress.** Optional
workspace analysis recipe сохраняет A/B, reference toggle, interpolation,
sample count и polyline. Проверенный metric root provenance даёт расстояния
в метрах; другие контексты явно остаются в cells, без перепроекции. Exact-grid
comparison считает masked L1/L2/RMS/max/support area с units и support-mask SHA;
export context связывает recipe и manifests A/B. Копирование старого поля
без provenance не создаёт физическую регистрацию.

**Текущие границы.**
Сравнение требует совпадения grid/time/units/CRS/datum и не выполняет resampling.
Основной raster-путь анализа native DG использует root projection; отображение
границ mesh epochs не равно полноценному прямому анализу всех DG степеней свободы.
Play использует UI timer; это не воспроизведение с физически пропорциональными
интервалами кадров. Video export учитывает фактические временные интервалы.
Recipe поддерживает shared-window pending/conflict/Undo и Save/Open. Прямой
анализ всех native DOFs и перенос между разными сетками остаются обязательными задачами.

| ID / приоритет | Следующая работа | Критерий завершения |
|---|---|---|
| M5.1 / P1 — IMPLEMENTED, verification in progress | Физическая шкала расстояния и явные units | Admitted metric root → metres; unverified/nonmetric context → explicit cells; masks/limits проверяются |
| M5.2 / P1 — IMPLEMENTED, verification in progress | Saved recipe и reproducible exports | A/B/interpolation/samples/polyline/reference toggle сохраняются; exports содержат recipe, manifest SHA и context units |
| M5.3 / P1 — IMPLEMENTED/SCOPED VERIFIED, FOLLOWUP PENDING | Native-mesh analysis workflow | Saved DOF/panel/recipe/export и 11b native font/Value/operation rows/DG gaps проверены. Позднейшие hidden-error strings/control refinements post-seal broad-runtime admission pending; полного UI production PASS нет |
| M5.4 / P2 — PLAYBACK IMPLEMENTED, COMPARISON OPEN | Physical playback и сравнение разных разрешений | Shared PhysicalTime mode/speed/loop, Undo/SaveOpen/no autoplay и async guards реализованы; legacy FrameIndex — один frame/callback. Spatial transfer/time-policy comparison всё ещё OPEN, exact-grid режим сохраняется |
| M5.5 / P1 — IMPLEMENTED, verification in progress | Masked comparison norms/report | L1/L2/RMS/max, support area/counts/mask SHA с явными units и cell-area weights; no resampling; финальная приёмка ещё pending |
| M5.6 / P1 — RESULT MAP IMPLEMENTED, ENGINEERING OPEN | Воздействие на сооружения и результаты проверок | Recorded result-owned map, двусторонний выбор, sample/component values, curves/CSV и portable HDF5 reopen реализованы; immutable geometry ограничена 65536 display vertices. Combinations/check states/engineering report остаются OPEN |

Основания: [AnalysisPanel.cpp:603](../src/ui/AnalysisPanel.cpp#L603),
[ResultComparison.cpp:112](../src/model/ResultComparison.cpp#L112),
[NativeResultIndex.cpp:230](../src/model/NativeResultIndex.cpp#L230).

## 8. M6 — обязательные проверки и поставка

Технический baseline — Windows x64 / MSVC / Qt. Все нижние задачи обязательны
для общей цели; receipt от boot, static audit или focused test закрывает только
свою проверку. Текущие числа и immutable evidence paths собраны в
[PRODUCTION_READINESS.md](PRODUCTION_READINESS.md#measured-status-and-history).
Регистрация тестов не равна исполнению; current-source PASS требует совпадения
source inventory, runtime bytes, package provenance и всех необходимых reports.

| ID / приоритет | Обязательная работа | Критерий завершения |
|---|---|---|
| M6.1 / P0 | Полный воспроизводимый source-bound CI | Чистая сборка, все текущие tests, runtime audit, source inventories до/после, JUnit и полные Qt reports; failed/timeouts не скрыты focused subset |
| M6.2 / P0 | Nominal/large и failure resources | Все случаи с неизменёнными budgets, captured runtime/source/TEMP/storage identity, отзывчивость/cancel/cleanup/lease; pressure/slow flush и реальный low-disk отдельно от nominal |
| M6.3 / P0 | ZIP/MSI/SDK/package provenance | Свежий self-contained пакет с host/PDB, SDK/examples/notices/SBOM/checksums; PE closure и три actual smoke: host protocol-info + hidden release/workspace |
| M6.4 / P0 | Реальный same-version lifecycle | Install → injected failed replacement/rollback → replacement → repair → uninstall → reinstall в owned Windows guest, сохранность projects/results/history/settings и реальное reopening |
| M6.5 / P1 — VERSION ADMISSION PARTIAL, ACTUAL UPGRADE OPEN | Higher-version upgrade | Product-version CMake/CI argument/app token и verifier guards реализованы/проверены в своих scopes; actual 0.1.1 package/smoke и настоящий baseline→higher-version lifecycle НЕ исполнены |
| M6.6 / P1 | Downgrade rejection/recovery | Реальная попытка newer→older блокируется; установленный payload/data не меняются; явный uninstall/reinstall/reopen сценарий работает без подмены MSI identities |
| M6.7 / P1 | Exact-source hosted CI | Исполненный hosted run с точными UI/core SHA и полными артефактами; local task-specific driver остаётся отдельной записью |
| M6.8 / P1 | Human pilot | Именованный пользователь проходит M0–M7 сценарии, ошибки/ограничения и recovery на целевой машине; наблюдения связаны с package hash |
| M6.9 / P1 | Signing/distribution/publication admission | Проверенные notices/license inventory, подпись по принятой политике, immutable release identity и явное решение о распространении; не подразумевается локальной сборкой |
| M6.10 / P0 | Контроль generated artifacts и диска | Проверенный scoped cleanup/retention с сохранением source/WIP/current proof, измеренный free space и traceable receipts; автоматический rejection не записывается как удаление |
## 9. M7 — здания, сооружения и нормативный профиль РФ

**Authoring P0 реализован и проверен.** Пользователь может завести
каталог построек и RF-постановку в проекте. Первый численный цикл — sealed rigid
cells на одном root, optional physical DLL, гидростатические силы/моменты,
сохранение и графики реализованы в ограниченном методе. История приёмки — в readiness. Оценка устойчивости
и нормативные проверки ещё открыты. Три численных контура —
гидродинамическое представление, нагрузки и конструктивные/нормативные проверки —
развиваются отдельно. Подробная постановка,
первичные нормативные источники и минимальные контракты:
[UI_BUILDINGS_RF.md](UI_BUILDINGS_RF.md).

Сейчас `ModelDraft` хранит `BuildingModel` и `RfDesignProfile`, а отдельный
`BuildingEditor` редактирует XY-контур и свойства с собственным Cartesian preview.
Новый `BuildingMapTools` добавляет выбор/рисование/перемещение/удаление на
зарегистрированной terrain-карте и preview через общий geometry preparer;
реализованы; измеренная история — в readiness. RF-профиль хранит нормы, редакции,
применимость и расчётные случаи, всегда со статусом `draft`.
Map admission проверяет single Bathymetry presentation и exact source binding;
source/CRS/presentation changes сохраняют suspended pending world geometry.
Save/Run/Undo/Redo/loadBathymetry согласуют общие окна. Shared preview относится
к отображённому terrain root; final solver input проходит собственную подготовку.
**Непустой каталог требует совместимого DLL v3 provider:** готовятся owned
cell owners/faces и объектные нагрузки; unsupported representation отклоняется.
Legacy CLI со зданиями по-прежнему блокируется. Canonical scenario умеет связать
готовые raster барьеров/пористости, но DLL-путь их по-прежнему отвергает.
Порог `failure_load_threshold_newtons` предназначен для screening и не является
проверкой несущей способности или соответствия нормам.
Основания: [BuildingModel.h:14](../src/model/BuildingModel.h#L14),
[RfDesignProfile.cpp:195](../src/model/RfDesignProfile.cpp#L195),
[BuildingEditor.cpp:119](../src/ui/BuildingEditor.cpp#L119),
[MainWindow.cpp:1117](../src/ui/MainWindow.cpp#L1117),
[SimulationRunnerWidget.cpp:559](../src/ui/SimulationRunnerWidget.cpp#L559).

| ID / приоритет | Работа | Критерий завершения |
|---|---|---|
| M7.1 / P0 — проверено | Каталог и редактор сооружений | ID, XY-footprint, отметки/высота, доля проёмов и текстовый structural reference входят в ModelDraft; сохранение/перенос/Undo и конфликты проверены |
| M7.2 / P0 — проверено | Версионированный authoring draft профиля РФ | Документы, редакции/пункты, применимость, случаи и инженерные заметки сохраняются; это не выполненная нормативная проверка и не PASS/certification |
| M7.3 / P1 — IMPLEMENTED bounded, REQUIRED extensions | Подготовка застройки и public geometry contracts | Sealed root owners/faces существуют; для hierarchy/mesh/barrier/porous нужны versioned representation/capabilities/admission и UI workflow; numerical physics отдельно |
| M7.4 / P1 — IMPLEMENTED bounded, NEEDS_VERIFICATION | Объектные нагрузки и обмен | Result-owned geometry, Fx/Fy/Fz/Mx/My/Mz, units/reference/time/cadence, bounded preview и full export; новые методы/epochs принимаются только по явному контракту |
| M7.5 / P1 — REQUIRED | Structural request/result interchange и check presentation | Версионированный пакет/публичный provider contract: схема/свойства/asset SHA, object/case/method, единицы/оси/точки приведения; typed response и PASS/FAIL/NEEDS_INPUT/NOT_EXECUTED/NOT_APPLICABLE, неполнота; алгоритмы внешние |
| M7.6 / P1 — MAP IMPLEMENTED, REPORT REQUIRED | Result-map и инженерный отчёт | Recorded Cartesian footprints/sample loads и map↔object selection реализованы, независимы от project edits. Check-result layer, profile/norm/provider/manifests/assumptions engineering report остаются OPEN; graph PDF не заменяет отчёт |
| M7.7 / P1 — REQUIRED | Design cases, combinations и traceable engineering inputs | Источники воздействий/даты/назначения, coefficients/units/references, object/case/run binding; immutable сохранение/Undo/import/export и строгая диагностика incomplete inputs |
| M7.8 / P1 — REQUIRED | Geometry/structural interoperability | Выбранный формат building polygons/structural assets: stable IDs, CRS/datum/units/holes/tags, bounded import/export, asset closure/relocation и проверка против подмены; no implicit reprojection |

Первый нормативный ориентир — СП 292.1325800.2017; общий набор дополняется
нормами по нагрузкам, надёжности, материалам и основаниям. Набор применимых
пунктов выбирается для объекта: береговое здание, ГТС и мост не получают один
универсальный профиль. Нормативные версии и источники приведены в
[требованиях M7](UI_BUILDINGS_RF.md#4-российская-нормативная-основа).
Уровень воды, карта скорости или screening threshold не заменяют расчёт
несущей способности. Полная пригодность не объявляется по одной проверке.
Первый load method не включает динамический удар, плавучесть, размыв, debris
impact или прочность; `Fz=0` — граница метода. Практический сценарий и его
ограничения: [BUILDING_WORKFLOW.md](BUILDING_WORKFLOW.md).

## 10. В каком порядке продолжать

Все пункты M0–M7 остаются в цели. Уже реализованные source metadata, prepared
inspection, direct ROI, isolated host и saved analysis проходят current-source
регрессию; их не нужно повторно объявлять новой функциональностью.

1. **M6.1/M6.2 и текущие M1–M5:** устранить реальные CI/TEMP/resource ошибки,
   подтвердить общие pending/Undo/Save/Open/run/recovery, не увеличивая budgets
   для получения зелёного статуса. Сохранять receipts каждого отдельного run.
2. **M6.3–M6.6:** свежий пакет, три smoke и настоящий Windows lifecycle, затем
   higher-version upgrade/downgrade rejection. Identity-only boot не закрывает MSI.
3. **M5.6/M7.6:** recorded result map/load samples уже реализованы; далее check-result layer и инженерный отчёт, связанные с admitted objects/cases/manifests.
4. **M7.2/M7.5/M7.7/M7.8:** typed engineering inputs/combinations, structural
   interchange/asset closure, check statuses и incomplete summary. Использовать
   artificial external-result fixtures для UI; физику/нормативные алгоритмы
   предоставляет коллега.
5. **M4.5/M5.3:** versioned child-grid output и финальная UX-приёмка уже реализованных native panel/persistence; подтвердить
   point/element/profile/time по basis/epoch, с явным raster-projection fallback.
6. **M5.4:** PhysicalTime/FrameIndex playback реализован и focused-проверен;
   завершить explicit cross-resolution/time-policy comparison и provenance переноса.
7. **M3.2/M4.4:** общие scenario/model/bindings transactions; common RunNow/Queue dispatcher
   parent-crash/revoke invariants и post-seal native controls и отдельные numerical restart/checkpoint capabilities.
8. **M2.4/M3.4/M2.5/M7.3:** polygon/holes/tags, mesh/geometry import/editing и
   расширяемые building representations, затем тот же admission/Save/Open/Undo.
9. **M1.3/M1.4:** после bounded phase1 завершить owned-array integration/cache UI и явный GIS import/reprojection с
   исходным/целевым CRS, вертикальными соглашениями и provenance.
10. **M6.7–M6.9:** exact-source hosted CI, human pilot и отдельная release
    admission/signing/publication. Эти внешние gates не подменяются локальными
    тестами; пока они открыты, общая цель не объявляется завершённой.

Задача закрывается кодом, содержательной проверкой пользовательского цикла и
обновлённой measured matrix. Наличие кнопки, schema или generated test name
само по себе не означает готовность; physics qualification не выдумывается UI.
