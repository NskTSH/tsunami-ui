# Застройка, цунами-нагрузки и инженерные проверки: приоритет РФ

Текущий UI engineering increment — **VERIFICATION_IN_PROGRESS**,
`out/ui-production-2026-11-06/`. UI release profile — standalone Windows x64,
owned isolated host и optional external ABI v1/v2/v3; physics/structural/RF
algorithms и их квалификацию ведёт внешняя команда provider. UI отвечает за
геометрию, contracts/capabilities/units/provenance, draft и показ неполных данных.
Ниже 76/78 — предыдущие checkpoints. Новые source/model inspectors, ROI,
advisory preflight, host isolation и saved analysis ещё проходят финальную
приёмку; source-only SDK v3 пример помечен ARTIFICIAL и не является физикой.

Ограниченный terrain-map increment — **VERIFIED**. Map authoring, shared
`PreparedBuildingGeometry` preview и map→Run→loads/HDF5 прошли **78/78 CTest
за 557,47 с**, 66 Qt suites / 1643 PASS с init/cleanup, 0 failed/skipped.
Evidence — `out/building-map-2026-11-06/`. Прежние 76/76 ниже сохранены как
отдельный предыдущий numerical-building snapshot.

Требование пользователя и аудит: **2026-11-06**. Статус: **authoring P0
реализован и проверен в рабочей копии**. Есть сохраняемый каталог,
редактор зданий и draft нормативного профиля РФ. Первый численный инкремент
`sealed_rigid_cells_v1` / `hydrostatic_exterior_pressure_v1` реализован:
подготовка геометрии, ABI v3, optional CPU provider, сохранение нагрузок и панель
графиков/экспорта. Предыдущий ограниченный цикл — **VERIFIED**: полная регрессия
76/76 CTest за 537,57 с, 64 Qt suites / 1598 PASS с init/cleanup, без failed/skipped.
Конструктивные и нормативные расчёты ещё не реализованы.
Связанные документы: [roadmap](UI_ROADMAP.md),
[карта кода](UI_CODE_MAP.md), [граница solver API](SOLVER_PLUGIN_ARCHITECTURE.md),
[практический цикл со зданиями](BUILDING_WORKFLOW.md).

Целевой цикл: задать здания и сооружения → подготовить представление застройки
для потока → рассчитать воздействие → получить нагрузки по объектам → выполнить
поддержанные конструктивные проверки → сформировать воспроизводимый отчёт.
Российский нормативный профиль — первый целевой профиль продукта.

## 1. Что уже есть и чего пока нет

| Сейчас в коде | Граница возможности |
|---|---|
| Общий `ModelDraft`, workspace schema 5 | Каталог зданий, форма Domain Builder и RF draft сохраняются в проекте; схемы 1–4 мигрируют с пустым authoring draft. [ModelDraft.h:13](../src/model/ModelDraft.h#L13), [WorkspaceDocument.h:99](../src/model/WorkspaceDocument.h#L99), [WorkspaceDocument.cpp:803](../src/model/WorkspaceDocument.cpp#L803) |
| `BuildingModel` / `BuildingEditor` | Ручной XY-контур, собственный Cartesian preview, отметки/высота/доля проёмов и описательные свойства; create/duplicate/remove, atomic apply и конфликты общих окон. [BuildingModel.cpp:68](../src/model/BuildingModel.cpp#L68), [BuildingEditor.cpp:119](../src/ui/BuildingEditor.cpp#L119), [BuildingEditor.cpp:587](../src/ui/BuildingEditor.cpp#L587) |
| `RfDesignProfile` | Сохраняемый список норм/редакций/пунктов, применимость с обоснованием и расчётные случаи. Status всегда `draft`; `PASS` и certification не принимаются схемой. [RfDesignProfile.cpp:59](../src/model/RfDesignProfile.cpp#L59), [RfDesignProfile.cpp:195](../src/model/RfDesignProfile.cpp#L195) |
| Terrain-map authoring | `BuildingMapTools`: Draw/Finish, Select, Move vertex/building, Remove/Delete и Cancel; pending draft/ghost не записывается до принятия общей транзакции. Ограниченный increment VERIFIED в 78/78. [BuildingMapTools.h](../src/ui/BuildingMapTools.h), [GridViewerWidget.h](../src/ui/GridViewerWidget.h) |
| Source binding и shared preview | `BuildingMapController` сравнивает displayed terrain с объявленным нормализованным source либо verified prepared root; готовит owners/faces через общий `prepareRoot`, отбрасывает устаревший worker output. Preview относится к отображённой сетке. [BuildingMapController.cpp](../src/ui/BuildingMapController.cpp), [PreparedBuildingGeometry.h](../src/solver/PreparedBuildingGeometry.h) |
| Context/pending guards | Ровно один фактически отображённый Bathymetry layer с path открытой terrain-сетки, без result/overlay; смена context приостанавливает и сохраняет pending world contour/ghost. Save/Run/Undo/Redo/loadBathymetry согласуют общие окна; Cancel восстанавливает selection/context. [BuildingMapTools.cpp:97](../src/ui/BuildingMapTools.cpp#L97), [MainWindow.cpp:803](../src/ui/MainWindow.cpp#L803), [MainWindow.cpp:1195](../src/ui/MainWindow.cpp#L1195) |
| `structures` / `roughness` в canonical scenario | Привязка готовых raster, семантика барьеров/пористости, provenance. Это не ввод материала, фундамента или расчётной схемы здания. [ScenarioDocument.cpp:270](../src/model/ScenarioDocument.cpp#L270), [ScenarioEditor.cpp:177](../src/ui/ScenarioEditor.cpp#L177) |
| `urban_porous_drag` | Параметры приближённого сопротивления застройки; `failure_load_threshold_newtons` — screening threshold, не несущая способность. [ScenarioDocument.cpp:316](../src/model/ScenarioDocument.cpp#L316) |
| Упаковка structures/roughness assets | Ссылки и зависимости можно сохранять и переносить. [ProjectStorage.cpp:456](../src/model/ProjectStorage.cpp#L456), [ProjectStorage.cpp:745](../src/model/ProjectStorage.cpp#L745) |
| Основной DLL-путь | Продолжает явно отвергать legacy porous drag и включённые raster structures/roughness. Каталог зданий имеет отдельный typed v3 путь; эти способы представления не взаимозаменяемы. [PreparedSolverInput.cpp](../src/solver/PreparedSolverInput.cpp), [PreparedBuildingGeometry.cpp:361](../src/solver/PreparedBuildingGeometry.cpp#L361), [SolverRunJob.cpp](../src/solver/SolverRunJob.cpp) |
| Выходы ABI v2 | Гидродинамические поля, gauges и mesh epochs; нет объектных pressure/force/moment или structural response. [nsktsh_solver_api_v2.h:29](../solver-sdk/include/nsktsh_solver_api_v2.h#L29), [nsktsh_solver_api_v2.h:72](../solver-sdk/include/nsktsh_solver_api_v2.h#L72) |
| Подготовка зданий и ABI v3 | Один статический регулярный root; отдельные владельцы solid cells и наружные грани, object IDs, CRS/datum, root/catalog/geometry SHA. Требуются rigid-cell и object-load capabilities. [PreparedBuildingGeometry.h](../src/solver/PreparedBuildingGeometry.h), [API v3](../solver-sdk/include/nsktsh_solver_api_v3.h) |
| Нагрузки и анализ | `SolverBuildingLoadOutput` сохраняет результат; `BuildingLoadSeries` читает собственную геометрию run package; `BuildingLoadPanel` показывает силы/моменты и экспортирует CSV/графики. [SolverBuildingLoadOutput.h](../src/solver/SolverBuildingLoadOutput.h), [BuildingLoadSeries.h](../src/model/BuildingLoadSeries.h), [BuildingLoadPanel.h](../src/ui/BuildingLoadPanel.h) |
| Launch admission | DLL принимает каталог только через совместимый v3 provider и поддержанное представление. Legacy CLI со зданиями отклоняется. Объекты не исключаются из запроса молча. [MainWindow.cpp](../src/ui/MainWindow.cpp), [SimulationRunnerWidget.cpp](../src/ui/SimulationRunnerWidget.cpp), [SolverLibrary.cpp](../src/solver/SolverLibrary.cpp) |

Наличие формы canonical scenario не подтверждает поддержку конкретного backend.
Текущие ограничения DLL нельзя скрывать переходом на CLI или исключением зданий
из численного запроса. Проверка неподдержанных входов остаётся обязательной.

## 2. Три расчётных контура

```mermaid
flowchart LR
    UI["UI: проект и каталог сооружений"] --> PREP["UI: геометрия / mesh / masks / numeric buffers"]
    PREP --> HYDRO["Гидродинамический provider"]
    HYDRO --> LOAD["Нагрузки по объектам: расчётный метод/provider"]
    RF["Профиль РФ: применимость и расчётные случаи"] --> LOAD
    LOAD --> STRUCT["Конструктивный provider / внешний расчётный комплекс"]
    RF --> STRUCT
    STRUCT --> REPORT["UI: проверки, карта объектов и отчёт"]
```

**Контур A — влияние застройки на поток.** Объекты становятся границами,
препятствиями или параметризованной пористой средой. Метод и масштаб
представления выбираются явно. Повышение DEM, Manning roughness, непроницаемая
стена и пористая среда не являются взаимозаменяемыми представлениями здания.

**Контур B — нагрузки на сооружение.** Требуются привязанные к объекту нагрузки
и сведения о способе их получения. Распределения давлений, результирующие силы
и моменты выдаёт соответствующий расчётный метод. Глубина и скорость из
depth-averaged SWE сами по себе не означают, что рассчитаны все ударные,
вертикальные, грунтовые или конструктивные эффекты. Возможен отдельный provider
нормативного преобразования гидродинамических данных в нагрузки в пределах
области применимости его метода.

**Контур C — несущая способность и устойчивость.** Нужны расчётная схема,
материалы, основания и сочетания воздействий. Конструктивный provider либо
внешний комплекс выполняет расчёт; UI готовит данные и показывает результаты.
Односторонняя передача нагрузок и двустороннее взаимодействие с деформацией/
разрушением — разные уровни модели. Первый инкремент не заявляет связанный FSI.

## 3. Данные и редактор сооружений

В P0 уже существуют `BuildingModel`, `ModelDraft`, `BuildingEditor` и
`RfDesignProfile`. Таблица разделяет их текущие поля и последующее численное
развитие.

| Группа | Что реализовано в P0 / что остаётся |
|---|---|
| Идентичность и происхождение | Стабильный object ID, название, тип, назначение, текстовый источник геометрии и заметки; общая ревизия проекта/fingerprint draft. Источники и неопределённость численной модели потребуют развития |
| Геометрия | XY-footprint, описательная ориентация, CRS/datum, base/floor elevation, высота и доля проёмов. Bounded terrain-map authoring/preview проверен; ориентация не поворачивает вершины. Полноценные отверстия, фасады и внешний import остаются открытыми |
| Гидродинамическое представление | Сохраняется выбор rigid obstacle / face barrier / porous approximation. Новый адаптер компилирует только rigid obstacle с нулевой долей проёмов в `sealed_rigid_cells_v1`; остальные варианты требуют отдельного метода и отклоняются при запуске |
| Конструктивная модель | Материал и structural reference — текстовые поля, не импортируемая расчётная схема и не owned file asset. Элементы, сечения, масса и жёсткость ещё не заданы численным контрактом |
| Фундамент и грунт | Текстовые сведения о фундаменте/основании. Характеристики грунта, размыв и повреждения требуют отдельного будущего численного описания |
| Нормативная постановка | Тип объекта, классификация, стадия/дата, основание применимости, references и design cases сохранены в RF draft. Методы, требуемые численные входы, сочетания и результаты проверок ещё открыты |

Редактор уже позволяет вводить вершины вручную, выбирать объект в каталоге,
менять свойства, копировать и удалять объекты. Проверяются конечность и bounds,
ненулевая площадь, повторные вершины, самопересечения/касания и допустимые
численные свойства. Лимиты P0: 3–4096 вершин на контур, до 1024 зданий,
общий бюджет 65536 вершин и 4 MiB metadata. Доли проёмов остаются скалярной
характеристикой, а не геометрией отверстий.

Застройка входит в общий `ModelDraft`: подтверждённые правки вызывают dirty-state
и workspace Undo/Redo. Pending текст и конфликтующие изменения разных окон
сохраняются локально и блокируют commit до применения/discard. Save/Open,
перенос проекта и эти guards проверены новыми тестами P0.
Графическое рисование, выбор, перенос вершины/здания и удаление на terrain-карте
реализованы и проверены в текущем ограниченном инкременте. Внешний import
остаётся следующим этапом. `PreparedBuildingGeometry::prepareRoot()` разделяет
численный метод с final `prepare()`, поэтому карта может показать исходный
контур, whole-cell mapping и наружные грани. Preview относится к отображённой
terrain-сетке; будущий solver input может отличаться crop/refinement/источником.
Совпадение требует точных root/catalog identities, CRS/datum и регистрации.
Final `PreparedBuildingGeometry::prepare()` заново строит owned
snapshot из захваченного каталога и численного root: пересечение положительной
площади занимает всю ячейку. Нельзя перекрывать/соприкасать ячейки разных зданий,
задевать край области или NODATA; нужен полный fluid-cell halo. Root, исходный
каталог и подготовленная геометрия связаны SHA. Отметка основания должна
контактировать с грунтом, кровля быть выше грунта; floor elevation остаётся
описательным полем без течения под перекрытием. Это проверка допуска выбранной
дискретизации, а не универсальная проверка BIM-геометрии.
[Исходник: PreparedBuildingGeometry.cpp:361](../src/solver/PreparedBuildingGeometry.cpp#L361).

Для внешней геометрии сначала определить узкий документированный формат и
явное сопоставление полей. Полноценный BIM/CAD import не требуется для первого
цикла и не должен блокировать ручной ввод footprint.

## 4. Российская нормативная основа

Проверены первичные публичные источники на 2026-11-06. Базовый документ —
**СП 292.1325800.2017 «Здания и сооружения в цунамиопасных районах. Правила
проектирования»**: Росстандарт показывает действующий статус и Изменение № 1,
введённое 17.01.2022. Область включает новые и реконструируемые прибрежные/
береговые объекты РФ; плавучие сооружения исключены.
[Карточка СП](https://protect.gost.ru/sp/details/7d4d73b7-8ea3-481e-b2e7-ef1111cc7ecb),
[карточка изменения](https://protect.gost.ru/sp/changesdetails/7e1a2b55-e51e-462a-98ac-99ad84d7b48e).

Для постановки требований выделены пункты 4.4.3–4.4.4 (исходное воздействие),
5.2–5.3 (классификация), 5.4.3–5.4.5 и 5.4.9–5.4.15 (расчётные состояния/
случаи), разделы 7–9 (разные режимы воздействия). Детальное назначение
применимых проверок выполняется для выбранного типа объекта. Текст на сайте
МЧС содержит редакцию 16.07.2021, сохранённую 24.02.2022; дата размещения PDF
не означает новую редакцию нормы.
[Текст СП на официальном сайте МЧС](https://mchs.gov.ru/uploads/document/2025-04-18/be805cf4ca95239d5985c371b64c191a.pdf).

| Нормативный контекст | Роль в будущем профиле |
|---|---|
| [СП 20.13330.2016](https://protect.gost.ru/sp/details/bac9e1fe-45f1-401b-8e32-949f4ee27821) | Назначение нагрузок и сочетаний |
| [ГОСТ 27751-2014](https://protect.gost.ru/gost/details/e4eba4be-53ab-4df2-ac3e-2bf10c2bea35) | Надёжность конструкций и оснований; учитывать изменения и поправки, включая опубликованную ИУС 4-2026 |
| [СП 16.13330.2017](https://protect.gost.ru/sp/details/43076552-945c-4733-81c2-cfbe454e1d6d), [СП 63.13330.2018](https://protect.gost.ru/sp/details/8b67e228-0c9f-4a62-b562-964b3a58c667) | Выбор норм по материалу: сталь либо бетон/железобетон; это не полный набор всех конструктивных норм |
| [СП 22.13330.2016](https://protect.gost.ru/sp/details/71e96332-a446-4a15-87a0-2db895479f61) | Основания зданий и сооружений; дополнительные нормы выбираются по фундаменту |
| [СП 58.13330.2019](https://protect.gost.ru/sp/details/16003299-b841-44ad-85b4-b794ce670a8c) | Отдельный профиль гидротехнических сооружений |
| [СП 14.13330.2018](https://protect.gost.ru/sp/details/434451e0-4b21-4371-8d57-555efedac3f6) | Соответствующая сейсмическая постановка; не замена цунами-нагрузок |

Это перечень источников для разработки профилей, а не утверждение обязательности
всех перечисленных пунктов для любого объекта. Правовая применимость, редакции,
переходные положения, стадия проекта и специальные требования должны отдельно
проверяться при назначении профиля. Нельзя использовать статический старый
«обязательный перечень» без проверки действующей нормативной базы.

## 5. Версионированный профиль РФ и результат проверки

Текущая модель `RfDesignProfile` уже хранит ID/версию, юрисдикцию RU,
тип объекта, классификацию, стадию/даты, основание применимости и инженерные
заметки. References содержат обозначение, редакцию, изменения/пункты, URL,
необязательный SHA и applicability; cases содержат ID/название/описание,
необязательные направление и уровень воды. Предельные количества — 64 references
и 128 cases. Применимость `not_applicable` требует обоснования; автоматического
скачивания, сверки содержимого нормы и обновления существующего проекта нет.
Допустимый статус самого профиля только `draft`, даже при заполненном reviewer.

Следующее развитие профиля должно добавить и подтвердить:

- проверенную применимость выбранных документов и identity использованной
  копии; сохранённый необязательный SHA сам по себе не подтверждает её сверку;
- источники расчётных воздействий, сочетания и коэффициенты с назначением
  и нормативной ссылкой поверх уже сохраняемых design cases;
- перечень методов и проверок, их требуемые входы, ограничения применимости,
  solver/provider identity и пределы подтверждённой модели;
- обоснование исключённых случаев и сведения об инженерной проверке профиля.

На первом этапе целевой профиль — обычные береговые здания с выбранной
расчётной схемой. ГТС, мосты, специальные объекты и конструкции для эвакуации
получают отдельные профили; их классификации и критерии не смешиваются.

Будущий набор проверок выбирается по объекту: сдвиг, опрокидывание, всплытие,
основание/фундамент и несущие элементы. Проницаемость, обломки, грунтовые
изменения и предшествующие повреждения должны отражаться как учтённые,
исключённые с основанием либо не рассчитанные эффекты. Приложение не должно
приписывать их обычному SWE-расчёту без соответствующего метода.

Будущий результат проверки должен хранить object ID, случай, пункт нормы,
входы/единицы, метод, воздействие, сопротивление/предельный критерий и итог.
Различать как минимум
`PASS`, `FAIL`, `NEEDS_INPUT`, `NOT_EXECUTED`, `NOT_APPLICABLE` с обоснованием.
При незакрытых применимых проверках общий результат — «оценка неполная».
Успешная отдельная проверка не превращается в надпись «соответствует всем нормам РФ».

## 6. Расширение API и результатов

Текущие ABI v1/v2 сохранены без изменения layout. Независимый
[ABI v3](../solver-sdk/include/nsktsh_solver_api_v3.h) добавляет структуры
`nsktsh_solver_structures_v3` и `nsktsh_solver_object_load_sample_v3`, query v3
и две обязательные для зданий capabilities: rigid cells и object loads.
Первый метод использует один статический регулярный root, без вложенности,
native mesh output, пористости, перелива через кровлю, движения или разрушения.
Неподдержанный запрос provider обязан отклонить.

| Реализованный контракт | Семантика первого метода |
|---|---|
| Геометрия | Стабильные отсортированные object IDs, исходные footprints, owner для каждой root cell, наружные вертикальные грани с normal solid→fluid; snapshot schema 3 сохраняет численные массивы и SHA |
| Временные нагрузки | По каждому объекту `[Fx,Fy,Fz,Mx,My,Mz]`, N и N·m, время в s; мировые X/Y соответствуют Cartesian input, Z вверх; сила жидкости на здание, моменты правой системы относительно фиксированной точки footprint centroid/base elevation |
| Метод нагрузки | `hydrostatic_exterior_pressure_v1`: только наружное гидростатическое давление на вертикальные грани, `Fz=0`; фиксированные методом `rho=1025 kg/m³`, `g=9.81 m/s²`. Другие константы требуют отдельного declared method |
| Полнота и представление | Cadence нагрузок независим от raster/gauge cadence; каждый запрошенный sample содержит все объекты. Reader использует геометрию результата, а не изменившийся каталог проекта; доступны графики и CSV |
| Бюджеты результата и отображения | Writer/reader: не более 100000 samples и 4000000 scalar load values по всем объектам/6 компонентам вместе. Display: до 2000 точек на компоненту, min/max временных buckets; CSV и graph export содержат все записанные samples |

Базовое интегрирование гидростатического давления по вертикальной поверхности
описано в [OpenStax, Calculus Volume 2, §2.5, Eq. 2.13](https://openstax.org/books/calculus-volume-2/pages/2-5-physical-applications).
Это источник общего метода давления, не нормативная модель всех воздействий
цунами. Ударные/динамические силы, плавучесть, размыв, debris impact, полная
нагрузка и несущая способность этим методом не вычисляются.

Оставшиеся контракты:

| Контракт | Обязательная семантика |
|---|---|
| Развитие геометрии | Карта/импорт, выбранные barrier/porous методы, вложенность или адаптация требуют собственного согласованного представления и admission |
| Развитие нагрузок | Pressure/traction histories и дополнительные физические компоненты допускаются только по явно поддержанному методу; для меняющейся геометрии нужна связь с geometry epoch |
| Конструктивный запрос/ответ | Схема, свойства и внешние ссылки, сочетания, нагрузки, displacement/internal response и поддержанные проверки по выбранному методу |
| Инженерный отчёт | Profile/standard/provider versions, ссылки на исходные manifests и SHA, все статусы и допущения, результаты по объектам и случаям |

Форматы и требуемые компоненты зависят от выбранного метода: отсутствие pressure
в 2D provider не подменяется выдуманным surface history. Силы и моменты должны
иметь точную точку приведения; максимумы разных компонент нельзя автоматически
считать одновременным расчётным сочетанием.

UI раскрывает проект и готовит численные массивы. HDF5 не становится требованием
к DLL. Structural provider подключается отдельно либо через явный экспорт/
импорт инженерного пакета; это планируемый контракт. ABI v3 передаёт силы и
моменты, но пока не содержит structural response или нормативных проверок.

## 7. Первый рабочий инкремент и проверки

1. **P0 — реализовано и проверено:** сохраняемый каталог,
   XY-footprint/отметки/высота/доля проёмов, назначение, текстовый structural
   reference и RF draft; ModelDraft, редактор, Save/Open/Undo и guards общих окон.
2. **P1 — VERIFIED, bounded method:** rigid-застройка на одном root,
   `PreparedBuildingGeometry`, ABI v3 и optional physical CPU provider
   `coastal-structures-reference-cpu`. Сборка включается явно через
   `TSUNAMI_BUILD_COASTAL_STRUCTURES_REFERENCE=ON` (default OFF).
   Локальная сборка не включает DLL в UI package; отдельный default-OFF
   `TSUNAMI_BUNDLE_COASTAL_STRUCTURES_REFERENCE=ON` требует BUILD=ON и добавляет
   отдельно лицензированный provider с simulator LICENSE/NOTICE и своим README.
3. **P1 — VERIFIED, bounded method:** объектные силы/моменты,
   собственная геометрия результата, строгий reader, графики и CSV. Метод
   ограничен наружным гидростатическим давлением. Новый terrain-map authoring
   принят в ограниченном scope; result-map engineering report остаётся открытым.
4. **P1 — один согласованный RF-профиль:** выбранная расчётная схема и
   поддержанные проверки; независимые эталонные инженерные расчёты, затем отчёт.
   Не начинать с обещания универсальной проверки всех зданий.

Builder уже предоставляет **Reference buildings FV CPU (hydrostatic pressure
only)**. Выбор сохраняется в общем draft; приложение генерирует compatible
canonical scenario с solver `1.0.0`, пустыми options, minimum calculation
depth `0` и ETA-only raster output. CLI, mesh/levels и coastal patches дают
явный отказ, не удаляя текущую геометрию. [DomainBuilderWidget.cpp:397](../src/ui/DomainBuilderWidget.cpp#L397),
[PreparedDomain.cpp:585](../src/model/PreparedDomain.cpp#L585).

Тесты authoring P0 прошли: четыре набора, 49 Qt PASS с учётом init/cleanup
(41 тестовый сценарий). Исходники:
[ModelDraftTests.cpp:84](../tests/ModelDraftTests.cpp#L84),
[ModelDraftTests.cpp:113](../tests/ModelDraftTests.cpp#L113),
[BuildingEditorTests.cpp:58](../tests/BuildingEditorTests.cpp#L58),
[BuildingEditorTests.cpp:167](../tests/BuildingEditorTests.cpp#L167),
[ModelDraftProjectWorkflowTests.cpp:115](../tests/ModelDraftProjectWorkflowTests.cpp#L115),
[ModelDraftProjectWorkflowTests.cpp:272](../tests/ModelDraftProjectWorkflowTests.cpp#L272),
[ModelDraftProjectWorkflowTests.cpp:399](../tests/ModelDraftProjectWorkflowTests.cpp#L399).
Они покрывают JSON/HDF5/legacy ZIP64, перенос зависимостей, migration,
pending/conflict, историю и действовавшую в том snapshot блокировку обоих engine
со зданиями. Новый v3 путь меняет DLL admission, сохраняя запрет legacy CLI.

Полная регрессия предыдущего authoring P0 snapshot: **68/68 CTest**, 57 Qt suites / 1348 PASS с
init/cleanup, без пропусков; 618,99 с. Каноническая сборка, статический аудит
DLL и ограниченный portable runtime smoke прошли. Отчёты, копии Qt reports и
хеши исходников: `out/p0-model-buildings-rf-2026-11-06/verification-summary.json`.
Это приёмка authoring P0; численные нагрузки и нормативные расчёты в неё не входят.

Предыдущий ограниченный численный цикл принят: **76/76 CTest за 537,57 с**,
64 Qt suites / 1598 PASS с init/cleanup, 0 failed/skipped. Единый отчёт —
`out/buildings-cycle-2026-11-06/verification-summary.json`. Прогон покрывает
geometry admission, capabilities, точные snapshots, callbacks,
силы/моменты на аналитических примерах, проваленные/отменённые запуски, независимость
результата от последующих правок и Save/Open/Undo/History/Repeat.
Сохранённый focused numeric прогон уже прошёл 3/3 CTest за 12,93 с:
SolverLibrary, PreparedBuildingGeometry и SolverInputSnapshot
(`numeric-focused-01.xml` в том же evidence root). Это ограниченная проверка,
не полная новая регрессия или UI/package приёмка.
Следующий focused subset также прошёл: 5/5 за 26,31 с — LoadOutput,
PreparedDomain, реальный BuildingWorkflow (17,44 с), DomainBuilder и analytical
provider; отчёт `workflow-focused-01.xml`. Реальный BuildingWorkflow в финальном
полном прогоне — 15,5067 с.
Финальный canonical build и статический app-local audit прошли: 118 PE,
1775 imports, unresolved=0. Финальный BUILD=ON/BUNDLE=TRUE ZIP с physical DLL:
35 PE / 388 imports / unresolved=0 и два isolated runtime smoke PASS
(CTest 15,86 с); default unbundled package subset отдельно 3/3 за 75,94 с.
Standalone provider подтвердил 12/12 named checks с группой из 19 negative
variants; основной simulator собран и прошёл выбранные 6/6 CTest за 6,72 с.
Полный main simulator набор 136 CTest не запускался. Original runtime logs
скопированы в `out/buildings-cycle-2026-11-06/simulator-evidence/`.

Текущий ограниченный map increment подтвердил source binding/terrain-only
admission, непрерывные координаты, Draw/Finish/Select/Move/Delete/Cancel,
pending guards общих окон, Undo/Save/Open и shared prepared preview. Его evidence
root — `out/building-map-2026-11-06/`: 78/78 CTest за 557,47 с, 66 Qt suites /
1643 PASS с init/cleanup, 0 failed/skipped. MapWorkflow 15 PASS, MapTools 11 PASS,
BuildingWorkflow 10 PASS с фактическим map→Run→loads/HDF5. Source/build inputs
unchanged: 310 UI + 298 simulator files. App audit: 120 PE / 1819 imports /
unresolved=0; bundled portable 35 PE / 388 imports / unresolved=0 и два isolated
smoke PASS, CTest 21,0325 с. Последующий default BUNDLE=OFF ZIP без reference DLL
тоже прошёл: 34 PE / 380 imports / unresolved=0, isolated release/workspace
smoke PASS, metadata `reference_structures_bundled=false`; отдельный current
proof — `default-runtime-summary.json` в map evidence root.
Прежние 76/76 сохранены отдельно.
Mesh/time convergence, независимая физическая квалификация, новые представления
и адаптация остаются отдельными задачами. Для нормативного
контура нужны проверенные инженерные примеры, выбор применимых пунктов и случаи
с недостаточными исходными данными. Mock DLL подтверждает API; physical reference
provider и аналитические проверки давления также не заменяют квалификацию
цунами-нагрузок и нормативную пригодность.
