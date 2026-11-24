# Работа со зданиями: terrain-map authoring и численный цикл

Текущий **UI engineering release increment — VERIFICATION_IN_PROGRESS**,
evidence `out/ui-production-2026-11-06/`. Поддержанный profile — Windows x64
standalone UI + owned solver host + optional external ABI v1/v2/v3 DLL.
Физику/structural/RF algorithms ведёт внешняя команда provider. Предыдущие
78/76-test checkpoints ниже остаются историей и не подтверждают новый
inspector/ROI/preflight/host/analysis revision.
Use **Workflow → 1 Data / 2 Build Model / 3 Edit Model / 4 Run / 5 Analyze** or
**Ctrl+Alt+1…5** to raise the relevant dock. Long forms scroll while the map stays
visible. Explicit Close→Discard abandons local pending ROI/analysis changes
before a later Save; committed project state is retained.

Текущий пользовательский UI-цикл, ожидающий финальной приёмки:

1. В source inspector проверьте format/units/CRS/datum, coverage/NODATA,
   normalization/source SHA и совпадение loaded preview. Repair/Preview/Recheck
   выполняются явно; смена файла/интерпретации инвалидирует verified source key.
2. В Builder inspect source/quality, draft estimates и admitted prepared root/
   hierarchy/mesh отдельно. Выбор уровня и mesh/hierarchy visibility не требуют DLL.
3. На исходном verified source используйте **Root crop / Child**, **Draw ROI /
   Move ROI / Resize ROI / Finish / Cancel**. Root crop привязан к source cells,
   child — к refined parent cells. Существующий child ID/parent/ratio сохраняется;
   новый child сначала задаётся в Hierarchy Editor. Неподдержанный ROI/NODATA/
   overlap/budget остаётся исправляемым ghost, accepted mutation даёт один Undo
   и сбрасывает prepared manifest. Prepared grid/result не редактируется как source.
   После изменения ROI заново Prepare/Verify область и сохраните соответствующий
   scenario; authoring rectangle сам не заменяет численный input старого scenario.
4. Здания редактируются по сценарию раздела 3. **Check Model and Solver** даёт
   read-only advisory stages/budgets/caps/identities, без solve/history/results.
   Явные Check/Run работают в отдельном `NskTshSolverHost`; проект сам DLL не грузит.
5. Сохраните analysis recipe A/B/interpolation/samples/polyline. Admitted metric
   roots дают metres, другие contexts — explicit cells. Export report хранит
   recipe, manifest SHA, masked norms/units/support. Reopen не требует исходной DLL.

Default UI содержит host/PDB и SDK source examples, включая **ARTIFICIAL
sdk-example-v3**. Его deterministic counter loads показывают API/сохранение/
визуализацию, не физическую нагрузку. Reference solver ниже — отдельная optional
сборка; BUILD/BUNDLE по умолчанию OFF. Практическая generic SDK v3 постановка и
Run→History→HDF5 находятся в [SolverV3WorkflowTests.cpp](../tests/SolverV3WorkflowTests.cpp).

Hard timeout/grace/forced stop ограничивают только собственный child. После
crash/forced stop partial staging/journal artifacts могут остаться для диагностики
и verified recovery; UI не удаляет их молча и не объявляет полным результатом.

**История предыдущих bounded checkpoints:**

Дата: **2026-11-06**. Ограниченный terrain-map increment: **VERIFIED**.
Финальная регрессия: **78/78 CTest за 557,47 с**, 66 Qt suites / 1643 PASS
с init/cleanup, 0 failed/skipped. Evidence — `out/building-map-2026-11-06/`:
`test-metrics.json`, `full-regression-final.xml`, полные `qt-reports/`.
Code/build inputs не менялись во время прогона: 310 UI + 298 simulator files.
App-local audit: 120 PE / 1819 imports / unresolved=0. Bundled portable package
с physical DLL: 35 PE / 388 imports / unresolved=0, два isolated smoke PASS
(CTest 21,0325 с). Локальный bundled архив:
`out/building-map-2026-11-06/TsunamiSimUI-building-map-reference.zip`.

| Отдельная текущая проверка | Результат и граница |
|---|---|
| Default UI без reference DLL, BUNDLE=OFF | Реальный ZIP: 162 payload files, 34 PE / 380 imports / unresolved=0; isolated release и workspace smoke PASS. Metadata `reference_structures_bundled=false`. Последующая проверка отделена от full regression и от старых 3/3: `out/building-map-2026-11-06/default-runtime-summary.json`, `package-default.log` |

Статус предыдущего ограниченного численного цикла: **VERIFIED**.
Финальная каноническая регрессия прошла **76/76 CTest за 537,57 с**;
64 Qt suites, 1598 PASS с init/cleanup, 0 failed и 0 skipped. Evidence:
`out/buildings-cycle-2026-11-06/verification-summary.json`.
Прежние 72/72 CTest относятся к предыдущему raster snapshot.
Сфокусированная каноническая проверка численного контракта уже прошла **3/3**
за 12,93 с: SolverLibrary, PreparedBuildingGeometry, SolverInputSnapshot.
Отчёт: `out/buildings-cycle-2026-11-06/numeric-focused-01.xml`; это ещё не полный
regression/package прогон. Затем focused workflow subset прошёл **5/5** за
26,31 с: LoadOutput, PreparedDomain, реальный BuildingWorkflow, DomainBuilder и
аналитический provider test. Реальный UI→DLL→loads→Save/Open→History/Repeat
сценарий прошёл за 17,44 с; отчёт — `workflow-focused-01.xml` в том же каталоге.
Эти scoped результаты предшествуют финальному полному прогону.
Финальная каноническая сборка прошла; статический app-local runtime audit:
118 PE, 1775 imports, unresolved=0. Финальный BUILD=ON/BUNDLE=TRUE ZIP с реальной
DLL прошёл audit 35 PE / 388 imports / unresolved=0 и два isolated runtime smoke;
соответствующий CTest занял 15,86 с. Default unbundled package subset отдельно
прошёл 3/3 за 75,94 с. Локальный итоговый архив:
`out/buildings-cycle-2026-11-06/TsunamiSimUI-buildings-reference.zip`.

Поддержанный цикл: каталог здания → подготовка sealed-rigid геометрии в UI →
совместимая DLL v3 → силы/моменты → сохранённый результат → графики и CSV →
Save/Open и History/Repeat. Ввод и сохранение `ModelDraft`/Undo/Redo сохраняются.
Редактирование зданий поверх terrain и shared geometry preview проверены в
текущем ограниченном инкременте. Конструктивный provider и проверка
устойчивости по нормам РФ остаются следующими этапами.

## 1. Сборка optional physical provider

Обычная сборка UI не включает этот provider. В канонической Windows MSVC-сборке
явно включите option (при настроенных Qt/MSVC и соседних checkout core/simulator):

```powershell
cmake --preset windows-msvc-x64 -DTSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE=ON
cmake --build --preset windows-msvc-x64-release
```

Target — `NskTshCoastalStructuresReference`; Windows DLL после multi-config
сборки находится в
`out/build/windows-msvc-x64/coastal-structures-reference/Release/NskTshCoastalStructuresReference.dll`.
При `BUILD=ON` DLL и связанные tests собираются локально, но UI install/package
по умолчанию её не включает. Выберите эту DLL явно в приложении. CMake UI задаёт
`NSKTSH_SOLVER_SDK_INCLUDE_DIR` на публичный `solver-sdk/include`; отдельная
сборка каталога provider требует задать этот путь самостоятельно.
Identity: `coastal-structures-reference-cpu`, version `1.0.0`.

Для отдельной локальной поставки с этой DLL есть независимый флаг
`TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE=ON` (default OFF), который требует
`TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE=ON`. Только при двух включённых
флагах install добавляет DLL в `bin/solvers`, simulator `LICENSE`/`NOTICE` в
`licenses/solvers/coastal-structures-reference` и provider README в
`docs/solvers/coastal-structures-reference`. UI имеет собственную open-source
лицензию; reference DLL относится к отдельно лицензированному simulator checkout
с текущим proprietary/internal-use [LICENSE](../../tsunami-simulator/LICENSE).

Основания: [CMake option](../CMakeLists.txt#L40),
[подключение и optional установка](../CMakeLists.txt#L147),
[provider target](../../tsunami-simulator/solver-plugins/coastal-structures-reference/CMakeLists.txt),
[query v3](../../tsunami-simulator/solver-plugins/coastal-structures-reference/Provider.cpp).
Это реальная численная CPU FV-библиотека из simulator checkout; SDK-примеры
по-прежнему предназначены для conformance/test signals.

## 2. Модель и canonical scenario

В Simulation Console выберите engine **Solver library**. Начните с малого
зарегистрированного Cartesian raster, известного CRS и datum, без NODATA.
В **Domain and Runup Builder** подготовьте одну регулярную root-grid и выберите
**Reference buildings FV CPU (hydrostatic pressure only)**. Отключите hierarchy,
mesh export и coupled coastal patches. Если ранее подготовленный пакет уже
содержит mesh/levels или включён coastal patch, профиль сохраняет эту геометрию
и объясняет несовместимость; для запуска подготовьте отдельную совместимую
область либо явно исправьте настройки. Неподдержанные части модели не удаляются
автоматически.

Задайте уровень воды, шаг/длительность, граничную модель и, при необходимости,
начальное `raised_cosine_ellipse_v1` возмущение. Проверьте подготовленный пакет и
сохраните canonical scenario через **Save and open run scenario…**. Builder сам
записывает `solver.id=coastal-structures-reference-cpu`, version `1.0.0`, пустые
options, `minimum_calculation_depth=0` и ETA-only raster output
(`save_velocities=false`, `save_bathymetry=false`). Править JSON вручную для
этого профиля не требуется. Выбор профиля входит в общий ModelDraft и сохраняется
в проекте вместе с историей Undo/Redo.

Legacy CLI, mesh/levels, coastal patches и неподдержанные настройки блокируют
генерацию этого сценария с понятной причиной. Gauges, native/DG output и
дополнительные raster quantities новый provider не поддерживает; не добавляйте
их к созданной постановке.
Основания: [выбор профиля в UI](../src/ui/DomainBuilderWidget.cpp#L397),
[генерация/admission](../src/model/PreparedDomain.cpp#L585),
[тест генерации и сохранения выбора](../tests/DomainBuilderTests.cpp#L599).

Reference provider принимает только ETA raster output и object loads. На первом
этапе у него максимум 262144 root cells и полностью валидный terrain; UI geometry
adapter имеет собственные более широкие бюджеты. Поддержанные границы —
reflective/absorbing, одинаковые external/intermediate; wet/dry —
positivity-depth-threshold или hydrostatic reconstruction. Неизвестные numerical
options и неподдержанные эффекты отклоняются.
[Точный settings/admission parser](../../tsunami-simulator/solver-plugins/coastal-structures-reference/ReferenceModel.cpp#L61).

Небольшая постановка, использованная исходником нового workflow-теста:

| Поле | Значение |
|---|---|
| Terrain | ASC, 16×16, lower-left `(0,0)`, cellsize `1 m`, все elevations `-2 m` |
| Регистрация | `LOCAL_METRES`, datum `MSL` |
| Время / still water | `dt=0.01 s`, `20` шагов, water level `0 m` |
| Initial ellipse | amplitude `0.5 m`, center `(6,8)`, semi-axes `(3,3) m`, rotation `0` |
| Building ID | `building-a` |
| Footprint | `(8,7)`, `(10,7)`, `(10,9)`, `(8,9)` |
| Base / height | `-2 m` / `12 m` |
| Представление | rigid obstacle, zero openings |

Это воспроизводимый малый сценарий проверки соединения модулей, а не проектный
цунами-сценарий для реального строительства. Точная fixture:
[BuildingWorkflowTests.cpp:71](../tests/BuildingWorkflowTests.cpp#L71).

## 3. Здание и запуск

### 3.1. Редактирование на terrain-карте

Ограниченный map workflow имеет статус **VERIFIED**. Для редактирования
нужна зарегистрированная metric terrain-сетка с явными CRS/datum и допустимым
source binding. Панель результатов, result frame или overlay не являются
редактируемым terrain context. Объявление CRS не выполняет перепроецирование.
Если admission закрывает действия, причина показывается рядом с map tools.
В представлении должен быть ровно один Bathymetry layer, видимый с opacity > 0;
его фактический source path должен совпадать с открытой terrain-сеткой проекта.
Похожее изображение, другая bathymetry layer либо скрытый/прозрачный terrain не
дают разрешения редактировать невидимые данные.

Есть два допускаемых пути source binding. Для исходного raster путь открытой
сетки должен совпадать с `source_path` общего Domain Builder draft, import
options — с сохранёнными настройками этого пути. Worker заново читает источник
и проверяет shape/origin/cellsize, validity и точные значения нормализованной
глубины. Для prepared root нужен проверенный manifest: путь отображённой сетки,
регистрация, данные и CRS/datum должны совпасть с его root. Один filename или
похожий extent не подтверждает соответствие. Неподдержанный/необъявленный CRS,
пустой datum, неизвестная интерпретация, NODATA в точке ввода, result/overlay
закрывают соответствующие действия с причиной. Лимиты context: 1000000 cells,
64 MiB входа preview. Preview строится фоново; устаревший ответ не применяется
к новой ревизии/другому terrain.

1. **Draw building**: щёлкайте вершины контура по карте. Координаты непрерывные
   world X/Y в метрах; привязки клика к центру ячейки нет. **Backspace** удаляет
   последнюю вершину. Для завершения нужны минимум три корректные вершины.
2. **Finish** или **Enter** завершает контур; также поддержан двойной щелчок.
   После принятия транзакции объект появляется в общем каталоге. Ошибочный
   контур остаётся локальным для исправления или Cancel. Отметка основания при
   создании — консервативная подсказка из terrain, её и высоту нужно проверить
   в Building Editor.
3. **Select**: щёлкните внутри совместимого объекта. Выбор связывает карту и
   Building Editor; геометрия других CRS/datum не преобразуется автоматически.
4. **Move vertex**: тяните handle выбранной вершины. **Move building**: начните
   drag внутри выбранного контура. Перемещение публикуется одной принятой
   операцией; невалидный release сохраняет локальный ghost для исправления или
   отмены. Изменение не затирает объект, успевший измениться в другом окне.
5. **Remove** или **Delete** в режиме редактирования запрашивает удаление
   выбранного здания. В **Navigate** Delete не удаляет объект. В режиме Draw
   Backspace/Delete сначала убирает последнюю введённую вершину.
6. **Cancel**, **Esc** или правая кнопка отменяет локальное незавершённое
   действие и возвращает Navigate. Это не удаляет ранее подтверждённые объекты;
   для подтверждённых операций используется общий Undo/Redo.

Незавершённые draw/drag и pending формы сохраняются локально. Перед Save, Run,
Undo/Redo или сменой данных нужно завершить/отменить map action и разрешить
pending/конфликтующие формы в окнах общего проекта. Успешный показ контура ещё
не означает успешный numerical admission.
`MainWindow` пытается завершить допустимый pending map action и согласовать
формы общих окон перед Save/Run/Undo/Redo. Невалидное или конфликтующее действие
останавливает операцию и остаётся доступным для исправления/Cancel. Drag/delete
сверяют весь исходный объект перед публикацией, поэтому stale geometry не
перезаписывает более новую правку другого окна.
При смене CRS/datum, terrain или видимости слоя pending world contour/ghost
сохраняется как suspended action. Он не рисуется и не публикуется на чужом
контексте; восстановите исходный проверенный context либо нажмите Cancel.
Cancel возвращает согласованный выбор Building Editor и заново проверяет
текущий terrain. Загрузка другого bathymetry также проходит общие pending
guards: корректное действие можно завершить, невалидное/конфликтующее блокирует
замену источника.

Map preview использует общий `PreparedBuildingGeometry::prepareRoot()`:
исходный footprint показан отдельно от занятых целых ячеек и наружных граней.
Это подготовка **отображаемой terrain-сетки**, а не обещание совпадения с будущим
solver input. Canonical crop/refinement/другой input могут дать другой root;
перед Run приложение заново готовит геометрию захваченного численного запроса.
Эквивалентность возможна только при совпадении root/catalog identities и
метаданных регистрации. Ошибка preview не скрывается изменением terrain mask.

Источники: [BuildingMapTools](../src/ui/BuildingMapTools.h),
[source admission и optimistic transactions](../src/ui/BuildingMapController.cpp#L150),
[shared-window guards](../src/ui/MainWindow.cpp#L1195),
[terrain replacement guard](../src/ui/MainWindow.cpp#L1413),
[shared geometry preparation](../src/solver/PreparedBuildingGeometry.h),
[single terrain-layer binding](../src/ui/MainWindow.cpp#L803),
[terrain presentation guard](../src/ui/GridViewerWidget.cpp#L1279).
CAD/BIM import, общая перепроекция, новые physical representations и qualification
в этот инкремент не входят.

Приёмка определена исходниками
[BuildingMapToolsTests](../tests/BuildingMapToolsTests.cpp#L59),
[BuildingMapWorkflowTests](../tests/BuildingMapWorkflowTests.cpp#L120) и
[map→Run→numeric geometry proof](../tests/BuildingWorkflowTests.cpp#L355).
Исполнение подтверждено полными Qt reports: MapTools — 11 PASS с init/cleanup
(9 сценариев); MapWorkflow — 15 PASS (13 data-executions) и CTest 9,22598 с;
BuildingWorkflow — 10 PASS с map→actual Run→loads/HDF5, CTest 21,2143 с.
Это репозиторная приёмка ограниченного workflow, не physical/RF qualification.

### 3.2. Каталог и численный запуск

1. Откройте **View → Panels → Buildings and RF Design Profile**. Создайте здание
   со стабильным ID `[a-z0-9][a-z0-9._-]{0,127}`, простым XY-контуром, совпадающими
   CRS/datum, base elevation и height. Representation — `rigid_obstacle`,
   openings fraction — `0`. Примените правки к проекту. Material/foundation/RF
   metadata можно сохранять, но они пока не становятся конструктивной схемой.
2. Сохраняйте fluid-cell gap между разными зданиями, включая диагональное
   касание, и полный halo до внешней границы. Метод занимает всю ячейку при
   пересечении положительной площади footprint, поэтому mapped площадь может
   отличаться от исходной. Основание должно контактировать с terrain, кровля —
   быть выше него. Raised floors не создают течения под зданием.
3. В **Run Profile** выберите **Solver library**, canonical scenario и явно
   проверьте совместимый внешний ABI v3 provider. Его ID/version/settings должны
   совпадать со scenario; `NskTshCoastalStructuresReference` — лишь отдельный
   optional пример из разделов 1–2, а не обязательная DLL приложения. Host потребует ABI v3 и
   capabilities rigid cells/object loads. V1/v2-only, неподдержанная геометрия
   или отсутствующая DLL дадут причину отказа. Legacy CLI с каталогом зданий
   также отклоняется.
4. Запустите расчёт. UI фиксирует общий draft, owned inputs и prepared geometry;
   последующие правки проекта не меняют запрос и геометрию этого запуска.
   Cancel сначала cooperative в host, затем после grace допускает forced stop
   owned child. Неполный/ошибочный load stream не публикуется
   как успешный результат даже при success от DLL.

Подготовка: [PreparedBuildingGeometry::prepare](../src/solver/PreparedBuildingGeometry.cpp#L361).
Публичный контракт: [API v3](../solver-sdk/include/nsktsh_solver_api_v3.h).

## 4. Результаты, сохранение и повтор

В **Analysis** выберите результат и объект в **Building loads from run**.
Доступны графики `Fx/Fy/Fz` в N и `Mx/My/Mz` в N·m, **CSV: all load components**,
**Export forces**, **Export moments**. Время — секунды. Это сила жидкости на
здание в мировых Cartesian X/Y, Z вверх; моменты правой системы относительно
фиксированного footprint centroid/base elevation. Панель использует геометрию
и ID из run package, даже если текущий каталог уже изменён.

Writer и reader ограничивают load schedule: максимум **100000 samples** и
**4000000 scalar load values** на всю серию, то есть по всем объектам и шести
компонентам вместе. Превышение даёт отказ вместо обрезанного результата.
Экранные кривые содержат не более **2000 точек на компоненту**: min/max каждого
временного bucket сохраняются в исходном порядке вместе с краями ряда. CSV и
экспорт графиков используют все записанные samples. Это сокращение отображения
не меняет сохранённые численные нагрузки.
[Лимиты reader](../src/model/BuildingLoadSeries.h#L23),
[проверка writer](../src/solver/SolverBuildingLoadOutput.cpp#L163),
[display sampling](../src/ui/BuildingLoadPanel.cpp#L29).

Сохраните проект с результатами и откройте его снова. External/embedded data —
пользовательская политика хранения, а HDF5 остаётся внутренней реализацией
контейнера. Готовые результаты можно смотреть без исходной DLL. В History
доступны проверенное открытие и **Repeat with Changes** из собственных источников
запуска; Repeat создаёт новый несохранённый проект и сам не запускает solver.

Источники: [SolverBuildingLoadOutput](../src/solver/SolverBuildingLoadOutput.h),
[BuildingLoadSeries](../src/model/BuildingLoadSeries.h),
[BuildingLoadPanel](../src/ui/BuildingLoadPanel.cpp#L69),
[real-provider workflow test](../tests/BuildingWorkflowTests.cpp#L211).

## 5. Значение метода и границы приёмки

`hydrostatic_exterior_pressure_v1` интегрирует наружное гидростатическое давление
по вертикальным граням. В методе зафиксированы seawater density `1025 kg/m³` и
gravity `9.81 m/s²`; для других констант нужен другой declared method. `Fz=0`.
Источник базового интеграла: [OpenStax §2.5, Eq. 2.13](https://openstax.org/books/calculus-volume-2/pages/2-5-physical-applications).
Динамический удар, плавучесть, размыв, обломки, перелив, внутреннее заполнение и
разрушение здания в этот результат не входят. Ни график, ни CSV не означают
проверку прочности или соответствие РФ.

Финальный полный прогон связывает numeric contract, UI/workflow, Save/Open/Undo,
History/Repeat, отрицательные случаи и package checks: 76/76 CTest без пропусков.
Реальный BuildingWorkflow в финальном прогоне прошёл за 15,5067 с. Предыдущие
focused прогоны 3/3 и 5/5 сохранены отдельно. Первый полный 75/76 выявил ошибку
package metadata при unbundled provider; она исправлена и проверена fixtures.
Промежуточный прогон был прерван для review входов и не является failed run.
История сохранена в verification summary, итоговый статус относится к чистому
повторному полному 76/76.
Standalone provider отдельно прошёл **12/12 именованных проверок**, включая
группу из **19 отрицательных вариантов**. После выделения общего numerical
admission/source evaluator основной simulator собран и прошёл выбранные **6/6
CTest за 6,72 с**; полный main simulator набор из 136 CTest не исполнялся.
Копии исходных runtime-отчётов находятся в
`out/buildings-cycle-2026-11-06/simulator-evidence/`.
Предыдущие numerical/map checkpoints приняты в их репозиторном scope.
Текущая UI release-приёмка требует финальных engineering/package checks, трёх
isolated smoke, clean installer lifecycle, exact-source hosted CI и named pilot/
release admission. Она ещё VERIFICATION_IN_PROGRESS. Внешний geometry import,
GIS/out-of-core и полный native analysis — расширения profile. Independent
physics/mesh/time qualification и structural/RF расчёты из
[UI_BUILDINGS_RF.md](UI_BUILDINGS_RF.md) принадлежат отдельному provider scope,
не заменяются API/workflow PASS и не блокируют standalone UI release.
