<?xml version="1.0" encoding="utf-8"?>
<!DOCTYPE TS>
<TS version="2.1" language="ru_RU" sourcelanguage="en">
<context>
    <name>AnalysisContext</name>
    <message>
        <location filename="../src/model/ResultComparison.cpp" line="+85"/>
        <source>accumulated through %1 s</source>
        <translation>Накоплено к %1 s</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>evidence through %1 s</source>
        <translation>Данные к %1 s</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>t=%1 s</source>
        <translation>t=%1 s</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Run: %1 | %2 [%3] | %4 | Dataset: %5</source>
        <translation>Расчёт: %1 | %2 [%3] | %4 | Набор данных: %5</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> | Reference: %1</source>
        <translation> | Эталон: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> | Source manifest: %1</source>
        <translation> | Манифест источника данных: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source> | Reference manifest: %1</source>
        <translation> | Манифест эталона: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source> | CRS: %1 | Datum: %2</source>
        <translation> | Система координат: %1 | Высотная система: %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> | Values apply only where land and inundation-extent masks are 1; zero outside is not an observed value</source>
        <translation> | Учитываются только точки, где обе маски, суши и области затопления, равны 1. Нули за этой областью не учитываются</translation>
    </message>
</context>
<context>
    <name>AnalysisExport</name>
    <message>
        <location filename="../src/ui/AnalysisExport.cpp" line="+60"/>
        <source>Export requires 1..1024 nonempty curves.</source>
        <translation>Для экспорта нужна хотя бы одна непустая кривая, всего допускается не более 1024.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cannot export an empty curve.</source>
        <translation>Не удалось экспортировать кривую без точек.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Cannot export non-finite graph coordinates.</source>
        <translation>Для экспорта графика все координаты должны быть конечными числами.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Graph range is too large to render.</source>
        <translation>Диапазон осей слишком велик для построения графика.</translation>
    </message>
    <message>
        <location line="+61"/>
        <location line="+248"/>
        <source>+ %1 additional components; all curves are drawn and included in CSV.</source>
        <translation>Ещё участков — %1. Все кривые отображены и сохранены в CSV.</translation>
    </message>
    <message>
        <location line="-241"/>
        <location line="+99"/>
        <location line="+51"/>
        <source>Could not allocate export image.</source>
        <translation>Не удалось выделить память для экспортируемого изображения.</translation>
    </message>
    <message>
        <location line="-145"/>
        <source>PNG encoding failed.</source>
        <translation>Не удалось закодировать изображение PNG.</translation>
    </message>
    <message>
        <location line="+43"/>
        <source>PDF painter initialization failed.</source>
        <translation>Не удалось начать формирование PDF.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>PDF rendering failed.</source>
        <translation>Не удалось сформировать PDF.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Choose an export destination.</source>
        <translation>Укажите путь для экспорта.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Choose an export destination outside the project&apos;s temporary workspace.</source>
        <translation>Укажите путь для экспорта за пределами временной папки проекта.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Calculate an admitted exact-grid comparison before exporting its report.</source>
        <translation>Перед экспортом отчёта сравните проверенные результаты на совпадающих сетках.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Analysis report exceeds its metadata budget.</source>
        <translation>Объём метаданных отчёта об анализе превышает допустимый.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Invalid map extent or image size (maximum 64 million pixels).</source>
        <translation>Недопустимый охват карты или размер изображения (предел — 64 миллиона пикселей).</translation>
    </message>
    <message>
        <location line="+15"/>
        <location line="+11"/>
        <source>Invalid map extent.</source>
        <translation>Недопустимый охват карты.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>SVG painter initialization failed.</source>
        <translation>Не удалось начать формирование SVG.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>SVG map rendering failed.</source>
        <translation>Не удалось сформировать карту в SVG.</translation>
    </message>
    <message>
        <location line="+107"/>
        <source>Run: %1 | Reference: %2</source>
        <translation>Расчёт: %1 | Эталон: %2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Dataset: %1 | t=%2 s</source>
        <translation>Набор данных: %1 | t=%2 s</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Field: %1 [%2] | %3</source>
        <translation>Поле: %1 [%2] | %3</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>CRS: %1</source>
        <translation>Система координат: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Datum: %1</source>
        <translation>Высотная система: %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>SVG XML writing failed.</source>
        <translation>Не удалось записать XML для SVG.</translation>
    </message>
    <message>
        <location line="+45"/>
        <source>Choose a new sequence directory under an existing parent.</source>
        <translation>Укажите имя новой папки для последовательности в существующей папке.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Animation requires strictly increasing indexed physical times.</source>
        <translation>Для воспроизведения физическое время кадров должно строго возрастать.</translation>
    </message>
    <message>
        <location line="+7"/>
        <location line="+24"/>
        <source>Animation export canceled.</source>
        <translation>Экспорт кадров отменён.</translation>
    </message>
    <message>
        <location line="-20"/>
        <source>Animation frame rendering failed.</source>
        <translation>Не удалось отрисовать кадр.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Animation frame exceeds the 64-million-pixel export limit.</source>
        <translation>Кадр превышает предел экспорта в 64 миллиона пикселей.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Could not allocate animation image.</source>
        <translation>Не удалось выделить память для кадра.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Could not publish sequence directory; destination may already exist.</source>
        <translation>Не удалось сохранить папку кадров. Возможно, папка назначения уже существует.</translation>
    </message>
</context>
<context>
    <name>AnalysisPanel</name>
    <message>
        <location filename="../src/ui/AnalysisPanel.cpp" line="+48"/>
        <source>Verified metric Cartesian root sample centres; no CRS transform</source>
        <translation>Центры ячеек проверенной корневой сетки в метрических декартовых координатах. Преобразование координат не выполнялось</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Grid sample coordinates; physical registration or metric CRS is unverified</source>
        <translation>Координаты ячеек сетки. Пространственная привязка или метрическая система координат не проверена</translation>
    </message>
    <message>
        <location line="+63"/>
        <location line="+9"/>
        <source>Cannot read bounded grid provenance from run manifest.</source>
        <translation>Не удалось прочитать сведения о расчётной сетке из манифеста расчёта.</translation>
    </message>
    <message>
        <location line="-1"/>
        <location line="+21"/>
        <source>Comparison admission cancelled.</source>
        <translation>Проверка данных для сравнения отменена.</translation>
    </message>
    <message>
        <location line="-14"/>
        <source>Comparison package is not completed.</source>
        <translation>Пакет результатов для сравнения ещё не сформирован.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Comparison package differs from the selected admitted result.</source>
        <translation>Пакет результатов отличается от выбранного проверенного результата.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Run manifest changed during comparison admission.</source>
        <translation>Манифест расчёта изменился во время проверки данных для сравнения.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Package has ambiguous bathymetry rasters.</source>
        <translation>В пакете найдено несколько подходящих растров батиметрии.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Selected result registration differs from its host root-grid provenance.</source>
        <translation>Привязка выбранного результата не совпадает с привязкой исходной корневой сетки.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Exact-grid comparison requires verified bathymetry output, its recorded input hash and explicit grid/coordinate configuration; enable bathymetry output for both runs.</source>
        <translation>Для сравнения на совпадающих сетках нужны проверенные результаты батиметрии, сохранённый хеш входных данных и явные настройки сетки и координат. Включите вывод батиметрии в обоих расчётах.</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>The %1 support mask could not be read.</source>
        <translation>Не удалось прочитать маску допустимых значений %1.</translation>
    </message>
    <message>
        <location line="+41"/>
        <source>Run diagnostics</source>
        <translation>Диагностика расчёта</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Measurement</source>
        <translation>Показатель</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Value</source>
        <translation>Значение</translation>
    </message>
    <message>
        <location line="+44"/>
        <source>Choose a result, or drag a result field here from the object tree</source>
        <translation>Выберите результат или перетащите сюда поле результата из дерева объектов.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>A:</source>
        <translation>A:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>B:</source>
        <translation>B:</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Compare A - B</source>
        <translation>Сравнить A − B</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Sample profile</source>
        <translation>Построить профиль</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel analysis/export</source>
        <translation>Отменить анализ или экспорт</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Polyline: column,row sample coordinates. Verified metric roots give distances in metres; other contexts explicitly use cells.</source>
        <translation>Вершины ломаной задаются парами «столбец, строка». Для проверенной корневой сетки с метрическими координатами расстояния указаны в метрах. В остальных случаях — в ячейках.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Nearest sample</source>
        <translation>Ближайшая точка</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Bilinear</source>
        <translation>Билинейная</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Interpolation:</source>
        <translation>Интерполяция:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Samples:</source>
        <translation>Точки:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Reload recipe</source>
        <translation>Перезагрузить настройки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Reset recipe</source>
        <translation>Сбросить настройки</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>Export graph</source>
        <translation>Экспорт графика</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export comparison report</source>
        <translation>Экспорт отчёта о сравнении</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+801"/>
        <source>Calculate a comparison first.</source>
        <translation>Сначала выполните сравнение.</translation>
    </message>
    <message>
        <location line="-800"/>
        <source>Export comparison metrics and provenance</source>
        <translation>Экспорт показателей сравнения и сведений об источниках данных</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>JSON report (*.json)</source>
        <translation>Отчёт JSON (*.json)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Comparison report saved with norms, units, support mask and source provenance.</source>
        <translation>В отчёт о сравнении записаны нормы, единицы измерения, маска допустимых ячеек и сведения об источниках данных.</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+830"/>
        <source>Export active map</source>
        <translation>Экспорт активной карты</translation>
    </message>
    <message>
        <location line="-829"/>
        <source>PNG sequence</source>
        <translation>Последовательность PNG</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Video (FFmpeg)</source>
        <translation>Видео (FFmpeg)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Select a result. Comparisons require an identical verified grid and physical time.</source>
        <translation>Выберите результат. Для сравнения нужны проверенные совпадающие сетки и одинаковое физическое время.</translation>
    </message>
    <message>
        <location line="+48"/>
        <source>The shared analysis recipe changed. Pending text is retained; Reload recipe discards it.</source>
        <translation>Общие настройки анализа изменились. Ваш ввод сохранён. Чтобы сбросить его, перезагрузите настройки.</translation>
    </message>
    <message>
        <location line="+81"/>
        <location line="+7"/>
        <source>Availability</source>
        <translation>Доступность</translation>
    </message>
    <message>
        <location line="-7"/>
        <source>Select a verified run package.</source>
        <translation>Выберите проверенный пакет результатов.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Run</source>
        <translation>Расчёт</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Not published</source>
        <translation>Не опубликовано</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Not reported</source>
        <translation>Нет данных</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Solver</source>
        <translation>Решатель</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Basis</source>
        <translation>Базис</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time integrator</source>
        <translation>Метод интегрирования по времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time stepping</source>
        <translation>Выбор шага по времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Final physical time</source>
        <translation>Конечное физическое время</translation>
    </message>
    <message>
        <location line="+0"/>
        <source> s</source>
        <translation> s</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Output steps</source>
        <translation>Шаги с выводом результатов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Internal steps</source>
        <translation>Внутренние шаги</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Measured maximum CFL</source>
        <translation>Фактический максимум CFL</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+1"/>
        <source>CFL definition</source>
        <translation>Определение CFL</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Grids</source>
        <translation>Сетки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Active leaf cells</source>
        <translation>Активные ячейки без дочерних ячеек</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Grid updates</source>
        <translation>Обновления сеток</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Updates: %1</source>
        <translation>Обновления (%1)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Interface mass residual</source>
        <translation>Невязка баланса на границе сеток</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+9"/>
        <location line="+4"/>
        <location line="+1"/>
        <location line="+1"/>
        <source> m³</source>
        <translation> m³</translation>
    </message>
    <message>
        <location line="-13"/>
        <source>Initial triangles</source>
        <translation>Начальное число треугольников</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum triangles</source>
        <translation>Максимальное число треугольников</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Final triangles</source>
        <translation>Конечное число треугольников</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Mesh epochs</source>
        <translation>Число состояний сетки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Refined parents</source>
        <translation>Родительские элементы при измельчении</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coarsened parents</source>
        <translation>Родительские элементы при укрупнении</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Rejected trial steps</source>
        <translation>Отклонённые пробные шаги</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum regrid volume jump</source>
        <translation>Макс. скачок объёма при перестроении сетки</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Triangles</source>
        <translation>Треугольники</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Initial water volume</source>
        <translation>Начальный объём воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Final water volume</source>
        <translation>Конечный объём воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Volume change</source>
        <translation>Изменение объёма</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum relative volume error</source>
        <translation>Макс. относительная погрешность объёма</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Scientific qualification</source>
        <translation>Научная валидация</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Not established by run completion</source>
        <translation>Требует отдельной проверки</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Triangles at selected frame</source>
        <translation>Треугольники в выбранном кадре</translation>
    </message>
    <message>
        <location line="+49"/>
        <source>Complete the analysis sample count and polyline coordinates before saving the recipe.</source>
        <translation>Перед сохранением настроек анализа задайте число точек профиля и координаты вершин ломаной.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>The shared analysis recipe changed. Pending edits are retained; Reload recipe before committing.</source>
        <translation>Общие настройки анализа изменились. Ваши правки сохранены. Перед сохранением перезагрузите настройки.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>The native result differs from the saved recipe. Use active result explicitly to bind a replacement.</source>
        <translation>Текущий результат отличается от указанного в сохранённых настройках. Чтобы заменить его, выберите «Использовать активный результат для анализа на исходной сетке».</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Add the native run as a project result layer before saving its analysis recipe.</source>
        <translation>Перед сохранением настроек анализа добавьте расчёт в проект как слой результатов.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The shared native recipe changed. Pending inputs are retained; Reload recipe before committing.</source>
        <translation>Общие настройки анализа на исходной сетке изменились. Ваш ввод сохранён. Перед сохранением перезагрузите настройки.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Saved: %1 | %2</source>
        <translation>Сохранено — %1 | %2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Unavailable saved source: %1 | %2</source>
        <translation>Сохранённый источник данных недоступен — %1 | %2</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>The analysis view no longer exists.</source>
        <translation>Представление анализа удалено.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Saved analysis recipe restored without calculation. A source is removed, missing or not admitted; select a replacement or explicitly open its results.</source>
        <translation>Настройки анализа восстановлены. Источник данных удалён, отсутствует или ещё не прошёл проверку. Выберите другой источник или откройте его результаты.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Analysis recipe restored. Calculate Profile or Compare explicitly; no result loading or solver execution was started.</source>
        <translation>Настройки анализа восстановлены. Чтобы запустить анализ, нажмите «Построить профиль» или «Сравнить A − B».</translation>
    </message>
    <message>
        <location line="+58"/>
        <source>Active map result</source>
        <translation>Результат на активной карте</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose reference</source>
        <translation>Выберите эталон</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Active map result (A-A check)</source>
        <translation>Результат на активной карте (проверка A − A)</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>%1 | t=%2 s | %3</source>
        <translation>%1 | t=%2 s | %3</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Saved source (may be unavailable): %1</source>
        <translation>Сохранённый источник данных (возможно, недоступен) — %1</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>A saved analysis source was removed. Its identity and recipe are retained; select a replacement explicitly.</source>
        <translation>Сохранённый источник данных для анализа удалён. Его идентификатор и настройки сохранены. Выберите другой источник данных.</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Package admission requested. Wait until loading completes, then repeat analysis.</source>
        <translation>Запрошена проверка пакета. Дождитесь окончания загрузки и повторите анализ.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Choose an admitted result for A and B.</source>
        <translation>Выберите проверенные результаты для A и B.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Selected result metadata is unavailable.</source>
        <translation>Метаданные выбранного результата недоступны.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Selected result frame is unavailable.</source>
        <translation>Кадр выбранного результата недоступен.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>The %1 support mask frame is unavailable.</source>
        <translation>Кадр маски допустимых значений %1 недоступен.</translation>
    </message>
    <message>
        <location line="+31"/>
        <source>Verifying both result packages and comparing exact grids...</source>
        <translation>Проверка обоих пакетов результатов и сравнение сеток…</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Analysis canceled.</source>
        <translation>Анализ отменён.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>A selected result frame could not be read.</source>
        <translation>Не удалось прочитать выбранный кадр результата.</translation>
    </message>
    <message>
        <location line="+29"/>
        <source>Analysis canceled; active selection changed or cancellation was requested.</source>
        <translation>Анализ отменён по запросу или из-за смены результата.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>A-B range [%1, %2] %3. L1=%4 [%5]; L2=%6 [%7]; RMS=%8 [%3]. Valid cells=%9, support=%10 %11. Exact grid/time; no resampling. Gray cells are excluded, not zero differences.</source>
        <translation>Диапазон A − B [%1, %2] %3. L1=%4 [%5], L2=%6 [%7], RMS=%8 [%3]. Допустимых ячеек — %9, область сравнения — %10 %11. Сетки и время совпадают, пересчёт на другую сетку не выполнялся. Серые ячейки исключены из сравнения.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Wait for the current analysis/export.</source>
        <translation>Дождитесь окончания анализа или экспорта.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Display the selected frame on the map before sampling its profile.</source>
        <translation>Выведите выбранный кадр на карту и постройте профиль.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Loading inundation support masks. Repeat the profile after loading completes.</source>
        <translation>Загружаются маски затопления. Постройте профиль после завершения загрузки.</translation>
    </message>
    <message>
        <location line="+46"/>
        <source>Polyline nearest; distance in %1</source>
        <translation>Ломаная, ближайшая точка. Единица расстояния — %1</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Polyline bilinear; distance in %1</source>
        <translation>Ломаная, билинейная интерполяция. Единица расстояния — %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Profile: %1 samples, %2 curve(s); distance in %3. %4. %5</source>
        <translation>Точек профиля — %1, кривых — %2. Единица расстояния — %3. %4. %5</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Derived field and profile preview</source>
        <translation>Предпросмотр производного поля и профиля</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Sample a profile first.</source>
        <translation>Сначала постройте профиль.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Export visible profile curves</source>
        <translation>Экспорт видимых кривых профиля</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>CSV (*.csv);;PNG (*.png);;SVG (*.svg);;PDF (*.pdf)</source>
        <translation>CSV (*.csv);;PNG (*.png);;SVG (*.svg);;PDF (*.pdf)</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+1"/>
        <location line="+1"/>
        <source>Distance</source>
        <translation>Расстояние</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose a .csv, .png, .svg or .pdf filename.</source>
        <translation>Укажите имя файла с расширением .csv, .png, .svg или .pdf.</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+29"/>
        <source>Exported %1</source>
        <translation>Экспортировано — %1</translation>
    </message>
    <message>
        <location line="-24"/>
        <source>Display a result map first.</source>
        <translation>Сначала выведите карту результатов.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The selected frame is still loading or could not be read; export it once it is shown.</source>
        <translation>Выбранный кадр ещё загружается или не прочитан; экспортируйте его, когда он появится на карте.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Active map metadata is unavailable.</source>
        <translation>Метаданные активной карты недоступны.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>PNG (*.png);;SVG (*.svg);;PDF (*.pdf)</source>
        <translation>PNG (*.png);;SVG (*.svg);;PDF (*.pdf)</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+55"/>
        <source>Active result changed while choosing the export destination.</source>
        <translation>Активный результат изменился во время выбора файла экспорта.</translation>
    </message>
    <message>
        <location line="-46"/>
        <source>Choose a .png, .svg or .pdf filename.</source>
        <translation>Укажите имя файла с расширением .png, .svg или .pdf.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Select an indexed time series with at least two physical times.</source>
        <translation>Выберите ряд с индексом кадров и как минимум двумя моментами физического времени.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>A series frame is unavailable.</source>
        <translation>Один из кадров ряда недоступен.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Select an installed FFmpeg executable</source>
        <translation>Выберите исполняемый файл FFmpeg</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>New MP4 filename</source>
        <translation>Имя нового файла MP4</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>MP4 (*.mp4)</source>
        <translation>MP4 (*.mp4)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Choose a new video filename; an existing video is preserved.</source>
        <translation>Укажите имя нового файла. Существующее видео будет сохранено.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Choose parent directory for new PNG sequence</source>
        <translation>Выберите папку для новой последовательности PNG</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Exporting indexed frames with physical times; cancellation remains available.</source>
        <translation>Экспорт кадров с привязкой к физическому времени. Экспорт можно отменить.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Frame changed, exceeded limits, or export was canceled.</source>
        <translation>Кадр изменился, вышел за допустимые пределы или экспорт отменён.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>PNG sequence and physical-time manifest exported: %1</source>
        <translation>Последовательность PNG и список моментов физического времени экспортированы в %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+109"/>
        <source>Video export canceled.</source>
        <translation>Экспорт видео отменён.</translation>
    </message>
    <message>
        <location line="-96"/>
        <source>Choose an installed encoder and a new video filename in an existing directory.</source>
        <translation>Выберите установленный кодировщик и укажите имя нового видеофайла в существующей папке.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Sequence manifest is unreadable or exceeds 4 MiB.</source>
        <translation>Не удалось прочитать список кадров, либо его размер превышает 4 MiB.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Video needs 2..10000 PNG sequence frames.</source>
        <translation>Для видео нужно от 2 до 10000 кадров PNG.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Invalid sequence filename.</source>
        <translation>Недопустимое имя файла в последовательности.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Video frame is missing, unsafe or exceeds 64 million pixels.</source>
        <translation>Кадр отсутствует, недоступен по соображениям безопасности или содержит больше 64 миллионов пикселей.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Video frames require strictly increasing nonnegative physical times.</source>
        <translation>Физическое время кадров должно быть неотрицательным и строго возрастающим.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Video intervals must be at least one microsecond.</source>
        <translation>Интервал между кадрами должен быть не меньше одной микросекунды.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Cannot write video timing list.</source>
        <translation>Не удалось записать интервалы между кадрами.</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Encoding MP4 with indexed physical intervals (FFmpeg, 2 threads).</source>
        <translation>Кодирование MP4 с интервалами по физическому времени (FFmpeg, 2 потока).</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>An analysis/export is already running.</source>
        <translation>Анализ или экспорт уже выполняется.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Video exported: %1. Physical times are printed in each frame; final frame duration equals the preceding interval.</source>
        <translation>Видео экспортировано в %1. На каждом кадре указано физическое время. Длительность показа последнего кадра равна предыдущему интервалу.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Video encoding failed; destination preserved. %1</source>
        <translation>Не удалось закодировать видео. Целевой файл сохранён. %1</translation>
    </message>
</context>
<context>
    <name>AnimationPlayer</name>
    <message>
        <location filename="../src/ui/AnimationPlayer.cpp" line="+43"/>
        <source>Previous frame</source>
        <translation>Предыдущий кадр</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Play</source>
        <translation>Воспроизвести</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Pause</source>
        <translation>Пауза</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Stop and return to the first frame</source>
        <translation>Остановить и вернуться к первому кадру</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Next frame</source>
        <translation>Следующий кадр</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Frame: 0/0</source>
        <translation>Кадр: 0/0</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Playback speed</source>
        <translation>Скорость воспроизведения</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>By frame</source>
        <translation>По кадрам</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Frame index: 10 frames per second at 1x</source>
        <translation>По номерам кадров: 10 кадров в секунду при скорости 1x</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>By time</source>
        <translation>По времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Physical time: simulation seconds</source>
        <translation>По физическому времени расчёта (в секундах)</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Loop</source>
        <translation>Повтор</translation>
    </message>
    <message>
        <location line="+83"/>
        <source>Physical playback requires at least two instantaneous frames; static and accumulated results cannot be animated.</source>
        <translation>Для воспроизведения по времени нужны хотя бы два кадра с мгновенными значениями. Статические и накопленные результаты воспроизвести нельзя.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Physical playback requires finite, nonnegative, strictly increasing physical timestamps. Frame indices are not seconds.</source>
        <translation>Для воспроизведения по времени нужны конечные, неотрицательные и строго возрастающие отметки физического времени. Номера кадров не задают время в секундах.</translation>
    </message>
    <message>
        <location line="+194"/>
        <source>Physical mode uses indexed simulation timestamps. Late frame delivery skips to the currently due sample without slowing simulation time.</source>
        <translation>Воспроизведение идёт по отметкам физического времени расчёта. Если кадр задерживается, показ переходит к кадру, соответствующему текущему времени.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Loop holds the final physical sample for the preceding time interval, then returns to the first sample. Without Loop, playback stops at the final timestamp.</source>
        <translation>При повторе последний кадр показывается столько же, сколько предыдущий, затем показ начинается заново. Без повтора воспроизведение заканчивается на последней отметке времени.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>No result selected</source>
        <translation>Результат не выбран</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Selected result is unavailable</source>
        <translation>Выбранный результат недоступен</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Accumulated through %1 s</source>
        <translation>Накоплено к %1 s</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Evidence through %1 s</source>
        <translation>Данные до %1 s</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>t = %1 s</source>
        <translation>t = %1 s</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Time unavailable</source>
        <translation>Время неизвестно</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Current-segment maximum; static result</source>
        <translation>Максимум за текущий сегмент (статический результат)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Accumulated static result</source>
        <translation>Накопленный статический результат</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Static bathymetry</source>
        <translation>Статическая батиметрия</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Static result</source>
        <translation>Статический результат</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Only one available frame</source>
        <translation>Доступен только один кадр</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Frame %1/%2</source>
        <translation>Кадр %1/%2</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>; physical-time playback</source>
        <translation>; воспроизведение по времени</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>; physical playback unavailable: %1</source>
        <translation>; воспроизведение по времени недоступно: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>; frame-index playback</source>
        <translation>; воспроизведение по кадрам</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 | %2</source>
        <translation>%1 | %2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 | %2 | Run: %3</source>
        <translation>%1 | %2 | Расчёт: %3</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Units unknown</source>
        <translation>Единицы измерения неизвестны</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>unavailable</source>
        <translation>недоступно</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Values apply to observed inundated land. Use the land and inundation-extent masks; zero outside the extent is not an observed value.</source>
        <translation>Значения относятся к суше, на которой зарегистрировано затопление. Учитывайте маски суши и области затопления. Ноль за пределами затопления не получен при наблюдении.</translation>
    </message>
</context>
<context>
    <name>AssistantDock</name>
    <message>
        <location filename="../src/assistant/AssistantDock.cpp" line="+349"/>
        <source>The connection to the language model</source>
        <translation>Подключение к языковой модели</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>...</source>
        <translation>...</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Connections: Claude Code, Codex or a model server</source>
        <translation>Подключения: Claude Code, Codex или сервер модели</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>History</source>
        <translation>История</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>New</source>
        <translation>Новый диалог</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Start a new conversation</source>
        <translation>Начать новый диалог</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Ask about the open project. Enter sends, Shift+Enter starts a new line.</source>
        <translation>Спросите об открытом проекте. Enter — отправить, Shift+Enter — новая строка.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Attach</source>
        <translation>Прикрепить</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Result package folder...</source>
        <translation>Папка пакета результатов…</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+173"/>
        <source>Send</source>
        <translation>Отправить</translation>
    </message>
    <message>
        <location line="-133"/>
        <source>No connection</source>
        <translation>Нет подключения</translation>
    </message>
    <message>
        <location line="+68"/>
        <location line="+22"/>
        <location line="+97"/>
        <location line="+38"/>
        <location line="+14"/>
        <location line="+33"/>
        <location line="+5"/>
        <location line="+135"/>
        <source>Assistant</source>
        <translation>Ассистент</translation>
    </message>
    <message>
        <location line="-316"/>
        <source>… %1</source>
        <translation>… %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>✓ %1</source>
        <translation>✓ %1</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>✗ %1: %2</source>
        <translation>✗ %1: %2</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Applied — Edit &gt; Undo reverts it</source>
        <translation>Изменения применены. Их можно отменить через «Правка → Отменить»</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Not applied: %1</source>
        <translation>Изменения не применены: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+12"/>
        <source>Withdrawn</source>
        <translation>Запрос отозван</translation>
    </message>
    <message>
        <location line="-6"/>
        <source>The model did not answer: %1</source>
        <translation>Модель не ответила: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Stopped.</source>
        <translation>Остановлено.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The assistant paused after many steps; ask it to continue if needed.</source>
        <translation>Ассистент приостановил работу после серии действий. При необходимости попросите продолжить.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Stop</source>
        <translation>Остановить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Enter</source>
        <translation>Enter</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Stop the answer; changes already applied stay (Edit &gt; Undo).</source>
        <translation>Прервать ответ. Применённые изменения можно отменить через «Правка → Отменить».</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Set up a connection (…) to start.</source>
        <translation>Сначала настройте подключение кнопкой «…».</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Waiting for the model…</source>
        <translation>Ожидание ответа модели…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Waiting for your decision</source>
        <translation>Ожидание подтверждения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Working…</source>
        <translation>Выполняется…</translation>
    </message>
    <message>
        <location line="+13"/>
        <location line="+126"/>
        <location line="+126"/>
        <source>You</source>
        <translation>Вы</translation>
    </message>
    <message>
        <location line="-250"/>
        <source>The assistant is busy.</source>
        <translation>Ассистент занят.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>The conversation cannot be opened: %1</source>
        <translation>Не удалось открыть диалог: %1</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>The conversation was not saved: %1</source>
        <translation>Не удалось сохранить диалог: %1</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>(empty)</source>
        <translation>(пусто)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>%1  —  %2</source>
        <translation>%1  —  %2</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>No conversations for this project yet</source>
        <translation>У этого проекта пока нет диалогов</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Delete this conversation</source>
        <translation>Удалить диалог</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>its default model</source>
        <translation>модель по умолчанию</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>model %1</source>
        <translation>модель %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Your messages, and the project data the assistant reads to answer (layer names, values, parameters), are sent to %1 (%2). Files are not uploaded. Continue?</source>
        <translation>Сообщения и данные, которые ассистент использует для ответа (названия слоёв, значения, параметры), отправляются в %1 (%2). Файлы не передаются. Продолжить?</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Attach a result package folder</source>
        <translation>Прикрепить папку пакета результатов</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Attached folder «%1» (%2). The assistant may ask to open it.</source>
        <translation>Прикреплена папка «%1» (%2). Ассистент может запросить её открытие.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>The API key was not stored: %1</source>
        <translation>Не удалось сохранить ключ API: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The connections were not saved: %1</source>
        <translation>Не удалось сохранить подключения: %1</translation>
    </message>
    <message>
        <location line="+72"/>
        <source>&lt;b&gt;Change requested&lt;/b&gt; (%1)</source>
        <translation>&lt;b&gt;Запрос на изменение&lt;/b&gt; (%1)</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Apply</source>
        <translation>Применить</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Decline</source>
        <translation>Отклонить</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Applying…</source>
        <translation>Применение…</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Declined</source>
        <translation>Отклонено</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The user declined this change.</source>
        <translation>Пользователь отклонил изменение.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Choose a connection with … : Claude Code or Codex with your own subscription (no key), or a model server. Then ask about the open project: its layers, values on the map, parameters, or to change a palette.</source>
        <translation>Нажмите «…» и выберите Claude Code или Codex со своей подпиской (без ключа) либо сервер модели. Спросите о слоях открытого проекта, значениях на карте или параметрах. Можно также попросить сменить палитру.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>• %1</source>
        <translation>• %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Ask about the open project: its layers, values on the map, parameters, or to change a palette. Changes are applied only after you approve them, and Edit &gt; Undo reverts them.</source>
        <translation>Спросите о слоях открытого проекта, значениях на карте или параметрах. Можно также попросить сменить палитру. Изменения применяются после подтверждения. Их можно отменить через «Правка → Отменить».</translation>
    </message>
</context>
<context>
    <name>AssistantProfiles</name>
    <message>
        <location filename="../src/assistant/AssistantStores.cpp" line="+507"/>
        <source>Claude Haiku (subscription)</source>
        <translation>Claude Haiku (подписка)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Claude Opus (subscription)</source>
        <translation>Claude Opus (подписка)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>ChatGPT (Codex, subscription)</source>
        <translation>ChatGPT (Codex, подписка)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Local model (Ollama)</source>
        <translation>Локальная модель (Ollama)</translation>
    </message>
</context>
<context>
    <name>AssistantStores</name>
    <message>
        <location line="-434"/>
        <location line="+42"/>
        <location line="+508"/>
        <source>The assistant storage path is not a regular file.</source>
        <translation>Путь к хранилищу ассистента ведёт не к обычному файлу.</translation>
    </message>
    <message>
        <location line="-544"/>
        <location line="+7"/>
        <location line="+25"/>
        <location line="+459"/>
        <source>The assistant data file exceeds the size limit.</source>
        <translation>Размер файла данных ассистента превышает допустимый.</translation>
    </message>
    <message>
        <location line="-480"/>
        <source>The assistant data file contains invalid JSON.</source>
        <translation>Файл данных ассистента содержит некорректный JSON.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>The assistant data file has an unsupported version.</source>
        <translation>Версия файла данных ассистента не поддерживается.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Could not create the assistant storage directory.</source>
        <translation>Не удалось создать папку для данных ассистента.</translation>
    </message>
    <message>
        <location line="+165"/>
        <source>The assistant conversation has invalid metadata.</source>
        <translation>Метаданные диалога ассистента повреждены.</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+294"/>
        <source>The assistant conversation contains an invalid message.</source>
        <translation>Диалог ассистента содержит некорректное сообщение.</translation>
    </message>
    <message>
        <location line="-278"/>
        <source>The assistant conversation is being updated elsewhere.</source>
        <translation>Диалог ассистента редактируется другим процессом.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Could not lock the assistant conversation file.</source>
        <translation>Не удалось заблокировать файл диалога ассистента.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>No API key is stored for this assistant profile.</source>
        <translation>Для этого профиля ассистента ключ API не сохранён.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Windows Credential Manager returned error %1.</source>
        <translation>Диспетчер учётных данных Windows вернул ошибку %1.</translation>
    </message>
    <message>
        <location line="+18"/>
        <location line="+33"/>
        <location line="+26"/>
        <source>The assistant profile ID is invalid.</source>
        <translation>Недопустимый идентификатор профиля ассистента.</translation>
    </message>
    <message>
        <location line="-57"/>
        <source>The API key is empty.</source>
        <translation>Ключ API не указан.</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+5"/>
        <source>The API key exceeds the credential store size limit.</source>
        <translation>Размер ключа API превышает ограничение хранилища учётных данных.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>An API key output is required.</source>
        <translation>Некуда записать прочитанный ключ API.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>The stored API key has an invalid size.</source>
        <translation>Недопустимый размер сохранённого ключа API.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The stored API key has an invalid encoding.</source>
        <translation>Недопустимая кодировка сохранённого ключа API.</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>Assistant credential storage is only available on Windows.</source>
        <translation>Хранилище учётных данных ассистента доступно только в Windows.</translation>
    </message>
    <message>
        <location line="+21"/>
        <location line="+40"/>
        <source>The assistant profile storage location is unavailable.</source>
        <translation>Хранилище профилей ассистента недоступно.</translation>
    </message>
    <message>
        <location line="-24"/>
        <source>The assistant profile file has invalid metadata.</source>
        <translation>Метаданные файла профилей ассистента некорректны.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The assistant profile file has an invalid or duplicate profile.</source>
        <translation>В файле профилей ассистента есть некорректный или дублирующийся профиль.</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+21"/>
        <source>The active assistant profile is missing.</source>
        <translation>Активный профиль ассистента отсутствует.</translation>
    </message>
    <message>
        <location line="-4"/>
        <source>An assistant profile is invalid or has a duplicate ID.</source>
        <translation>Профиль ассистента некорректен или его идентификатор занят.</translation>
    </message>
    <message>
        <location line="+89"/>
        <source>The assistant conversation ID or timestamp is invalid.</source>
        <translation>Недопустимый идентификатор или метка времени диалога ассистента.</translation>
    </message>
    <message>
        <location line="+36"/>
        <location line="+12"/>
        <source>The assistant conversation ID is invalid.</source>
        <translation>Недопустимый идентификатор диалога ассистента.</translation>
    </message>
    <message>
        <location line="-10"/>
        <location line="+12"/>
        <source>The assistant history storage location is unavailable.</source>
        <translation>Хранилище истории диалогов ассистента недоступно.</translation>
    </message>
</context>
<context>
    <name>AsyncDomainPreparation</name>
    <message>
        <location filename="../src/io/AsyncDomainPreparation.cpp" line="+13"/>
        <source>Domain source lifetime is unavailable.</source>
        <translation>Источник расчётной области больше недоступен.</translation>
    </message>
</context>
<context>
    <name>AsyncGridLoader</name>
    <message>
        <location filename="../src/io/AsyncGridLoader.cpp" line="+20"/>
        <source>Grid loading was cancelled.</source>
        <translation>Grid loading was cancelled.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Grid loading was superseded by a newer project request.</source>
        <translation>Загрузка сетки прервана новым запросом проекта.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The target grid was closed before loading finished.</source>
        <translation>Сетка была закрыта до завершения загрузки.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Grid source lifetime is unavailable.</source>
        <translation>Источник сетки больше недоступен.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Loading grid: %1</source>
        <translation>Загрузка сетки: %1</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Loading grid: %1 (%2%)</source>
        <translation>Загрузка сетки: %1 (%2%)</translation>
    </message>
</context>
<context>
    <name>AsyncPackageLoader</name>
    <message>
        <location filename="../src/io/AsyncPackageLoader.cpp" line="+24"/>
        <location line="+60"/>
        <source>Result package loading was cancelled.</source>
        <translation>Загрузка пакета результатов отменена.</translation>
    </message>
    <message>
        <location line="-40"/>
        <source>Result package source lifetime is unavailable.</source>
        <translation>Источник пакета результатов больше недоступен.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Result package loading failed: %1</source>
        <translation>Не удалось загрузить пакет результатов: %1</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Result package loading failed unexpectedly.</source>
        <translation>Непредвиденная ошибка при загрузке пакета результатов.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Result package admission is not ready for publication.</source>
        <translation>Проверка пакета результатов ещё не завершена.</translation>
    </message>
</context>
<context>
    <name>AsyncResultFrameLoader</name>
    <message>
        <location line="+16"/>
        <location line="+53"/>
        <source>Result frame loading was cancelled.</source>
        <translation>Загрузка кадра результата отменена.</translation>
    </message>
    <message>
        <location line="-34"/>
        <source>Result frame source lifetime is unavailable.</source>
        <translation>Источник кадра результата больше недоступен.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Result frame could not be verified or decoded.</source>
        <translation>Не удалось проверить или прочитать кадр результата.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Result frame loading failed: %1</source>
        <translation>Не удалось загрузить кадр результата: %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Result frame loading failed unexpectedly.</source>
        <translation>Непредвиденная ошибка при загрузке кадра результата.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Result frame is not ready for publication.</source>
        <translation>Кадр результата ещё не готов к отображению.</translation>
    </message>
</context>
<context>
    <name>BuildingEditor</name>
    <message>
        <location filename="../src/ui/BuildingEditor.cpp" line="+208"/>
        <source>Tsunami loads and structural checks require a calculation provider.</source>
        <translation>Для расчёта нагрузок от цунами и проверки конструкций нужен расчётный модуль.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>New building</source>
        <translation>Новое здание</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Duplicate</source>
        <translation>Дублировать</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Identity</source>
        <translation>Общие сведения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Object ID</source>
        <translation>ID объекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+130"/>
        <source>Name</source>
        <translation>Название</translation>
    </message>
    <message>
        <location line="-129"/>
        <source>Object type</source>
        <translation>Тип объекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Purpose</source>
        <translation>Назначение</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coordinates</source>
        <translation>Координаты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cartesian CRS (metres)</source>
        <translation>Декартова СК (метры)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Vertical datum</source>
        <translation>Высотная система</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Geometry</source>
        <translation>Геометрия</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>0 0
10 0
10 10
0 10</source>
        <translation>0 0
10 0
10 10
0 10</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Footprint vertices (m), one X Y pair per line</source>
        <translation>Вершины контура (m), по одной паре X Y в строке</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Base elevation (m)</source>
        <translation>Отметка основания (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Height (m)</source>
        <translation>Высота (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Floor elevation (m)</source>
        <translation>Отметка пола (m)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Optional</source>
        <translation>Необязательно</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Openings fraction (0 to 1)</source>
        <translation>Доля проёмов (от 0 до 1)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Principal orientation (°)</source>
        <translation>Угол главной оси (°)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The footprint uses world coordinates. Changing the orientation leaves the vertices in place.</source>
        <translation>Вершины контура заданы в мировых координатах. Изменение угла их не перемещает.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Flow and structure</source>
        <translation>Поток и конструкция</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Rigid obstacle</source>
        <translation>Жёсткое препятствие</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Face barrier</source>
        <translation>Барьер на гранях</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Porous approximation</source>
        <translation>Модель пористой среды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Planned flow representation</source>
        <translation>Модель взаимодействия с потоком</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Material and structure</source>
        <translation>Материал и конструкция</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Foundation and soil</source>
        <translation>Фундамент и грунт</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Structural model reference</source>
        <translation>Ссылка на модель конструкции</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Geometry source</source>
        <translation>Источник геометрии</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+1"/>
        <source>Notes</source>
        <translation>Примечания</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Buildings</source>
        <translation>Здания</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Profile</source>
        <translation>Профиль</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>This profile is a draft. It records applicability and review details without calculating structural compliance.</source>
        <translation>Это черновик профиля. В нём фиксируют применимость норм и сведения о проверке. Расчёт соответствия конструкций нормам здесь не выполняется.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Profile ID</source>
        <translation>ID профиля</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Profile version</source>
        <translation>Версия профиля</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Object kind</source>
        <translation>Вид объекта</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Ordinary coastal building</source>
        <translation>Обычное береговое здание</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Hydraulic structure</source>
        <translation>Гидротехническое сооружение</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Bridge</source>
        <translation>Мост</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Special structure</source>
        <translation>Специальное сооружение</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Evacuation structure</source>
        <translation>Эвакуационное сооружение</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Project stage</source>
        <translation>Стадия проекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Project date</source>
        <translation>Дата проекта</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+5"/>
        <source>YYYY-MM-DD</source>
        <translation>YYYY-MM-DD</translation>
    </message>
    <message>
        <location line="-4"/>
        <source>Classification system</source>
        <translation>Система классификации</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Object class</source>
        <translation>Класс объекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Review</source>
        <translation>Проверка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Profile reviewer</source>
        <translation>Кто проверил профиль</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Review date</source>
        <translation>Дата проверки</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Catalogue checked</source>
        <translation>Проверка каталога</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Date the default catalogue metadata was checked.</source>
        <translation>Дата проверки метаданных исходного каталога.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Basis and notes</source>
        <translation>Обоснование и примечания</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Applicability basis</source>
        <translation>Обоснование применимости</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Assumptions and notes</source>
        <translation>Допущения и примечания</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Design basis</source>
        <translation>Исходные данные для проектирования</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Keep the selected edition, amendments and clauses. List entries are separated with &apos;;&apos;. Applicability: needs_review, applicable or not_applicable; exclusion requires a reason.</source>
        <translation>Укажите выбранную редакцию, изменения и пункты. Разделяйте элементы списка знаком &apos;;&apos;. Допустимые значения применимости: needs_review, applicable и not_applicable. Если документ не применим, укажите причину.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+20"/>
        <source>ID</source>
        <translation>ID</translation>
    </message>
    <message>
        <location line="-20"/>
        <source>Document</source>
        <translation>Документ</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Edition</source>
        <translation>Редакция</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Amendments</source>
        <translation>Изменения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Clauses</source>
        <translation>Пункты</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Source URL</source>
        <translation>URL источника</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Source SHA-256</source>
        <translation>SHA-256 источника</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Applicability</source>
        <translation>Применимость</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Justification</source>
        <translation>Обоснование</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Add document</source>
        <translation>Добавить документ</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove document</source>
        <translation>Удалить документ</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Normative references</source>
        <translation>Нормативные ссылки</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Design cases record the agreed inputs and assumptions. Empty direction or water level means unspecified, not zero.</source>
        <translation>В расчётных случаях фиксируют согласованные исходные данные и допущения. Если направление или уровень воды не указаны, значения считаются незаданными.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Direction [deg]</source>
        <translation>Направление [deg]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Water level [m]</source>
        <translation>Уровень воды [m]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Description / source</source>
        <translation>Описание / источник</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Add case</source>
        <translation>Добавить случай</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove case</source>
        <translation>Удалить случай</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Design cases</source>
        <translation>Расчётные случаи</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>RF profile</source>
        <translation>Профиль RF</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Apply edits to project</source>
        <translation>Внести изменения в проект</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Discard local edits</source>
        <translation>Отменить правки</translation>
    </message>
    <message>
        <location line="+61"/>
        <source>No project.</source>
        <translation>Проект не открыт.</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+171"/>
        <source>Unknown RF object kind: %1. Select a supported kind to apply profile changes.</source>
        <translation>Неизвестный вид объекта РФ-профиля: %1. Чтобы применить изменения профиля, выберите поддерживаемый вид.</translation>
    </message>
    <message>
        <location line="-166"/>
        <source>Local edits are not yet in the project. Apply or discard them before changing the document.</source>
        <translation>Правки ещё не внесены в проект. Примените или отмените их перед сменой документа.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 building(s). RF profile: draft; structural checks have not been executed.</source>
        <translation>Число зданий: %1. Профиль RF — черновик. Проверка конструкций не выполнена.</translation>
    </message>
    <message>
        <location line="+73"/>
        <source>Unknown object kind: %1</source>
        <translation>Неизвестный вид объекта: %1</translation>
    </message>
    <message>
        <location line="+59"/>
        <source>Base elevation</source>
        <translation>Отметка основания</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Height</source>
        <translation>Высота</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Floor elevation</source>
        <translation>Отметка пола</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Openings fraction</source>
        <translation>Доля проёмов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Orientation</source>
        <translation>Угол главной оси</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Each footprint line must contain exactly X Y in metres.</source>
        <translation>В каждой строке контура должна быть одна пара координат X Y в метрах.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Footprint X</source>
        <translation>Координата X вершины</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Footprint Y</source>
        <translation>Координата Y вершины</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The footprint exceeds its vertex limit.</source>
        <translation>Слишком много вершин контура.</translation>
    </message>
    <message>
        <location line="+38"/>
        <source>Case direction</source>
        <translation>Направление в расчётном случае</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Case water level</source>
        <translation>Уровень воды в расчётном случае</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+57"/>
        <location line="+13"/>
        <location line="+15"/>
        <location line="+14"/>
        <location line="+91"/>
        <location line="+36"/>
        <source>No project is attached.</source>
        <translation>Проект не подключён.</translation>
    </message>
    <message>
        <location line="-220"/>
        <source>This building changed in another view. Local edits are retained. Discard them to load the current building, or copy the text before resolving the conflict.</source>
        <translation>Здание изменено в другом окне карты. Ваши правки сохранены. Отмените их, чтобы загрузить текущие данные здания, или скопируйте введённый текст перед разрешением конфликта.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>The RF profile changed in another view. Local edits are retained; discard them to load the current profile.</source>
        <translation>Профиль RF изменён в другом окне карты. Отмените свои правки, чтобы загрузить текущую версию профиля.</translation>
    </message>
    <message>
        <location line="+45"/>
        <source>The selected building is not in this project.</source>
        <translation>Выбранного здания нет в проекте.</translation>
    </message>
    <message>
        <location line="+10"/>
        <location line="+15"/>
        <source>Apply or discard local edits first.</source>
        <translation>Сначала примените или отмените правки.</translation>
    </message>
    <message>
        <location line="-13"/>
        <source>Building IDs must be unique.</source>
        <translation>ID зданий должны быть уникальными.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Editing a building cannot change its stable ID.</source>
        <translation>Нельзя изменить ID существующего здания.</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+13"/>
        <source>The building no longer exists.</source>
        <translation>Здание удалено.</translation>
    </message>
    <message>
        <location line="-4"/>
        <source>Apply or discard local edits before removing a building.</source>
        <translation>Примените или отмените правки, прежде чем удалять здание.</translation>
    </message>
    <message>
        <location line="+16"/>
        <location line="+19"/>
        <source>Apply or discard the current pending form before creating another building.</source>
        <translation>Примените или отмените правки в форме, прежде чем создавать здание.</translation>
    </message>
    <message>
        <location line="-15"/>
        <source>Building %1</source>
        <translation>Здание %1</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Select a building to duplicate.</source>
        <translation>Выберите здание для дублирования.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source> (copy)</source>
        <translation> (копия)</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The RF profile reached its document limit.</source>
        <translation>Достигнут предел числа документов в профиле RF.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>The RF profile reached its case limit.</source>
        <translation>Достигнут предел числа расчётных случаев в профиле RF.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Design case %1</source>
        <translation>Расчётный случай %1</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Authoring generation exhausted; reopen the editor.</source>
        <translation>Счётчик изменений исчерпан. Откройте редактор заново.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>The staged command removes this building. Resolve that command before editing its form.</source>
        <translation>Ожидающая команда удаляет это здание. Выполните или отмените команду перед редактированием.</translation>
    </message>
</context>
<context>
    <name>BuildingFootprintPreview</name>
    <message>
        <location line="-693"/>
        <source>Footprint preview — Cartesian metres</source>
        <translation>Контур в декартовых координатах (метры)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Invalid footprint input</source>
        <translation>Ошибка в координатах контура</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>X %1…%2 m; Y %3…%4 m</source>
        <translation>X %1…%2 m; Y %3…%4 m</translation>
    </message>
</context>
<context>
    <name>BuildingLoadPanel</name>
    <message>
        <location filename="../src/ui/BuildingLoadPanel.cpp" line="+139"/>
        <source>Building loads from run:</source>
        <translation>Нагрузки на здания по расчёту:</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Recorded sample:</source>
        <translation>Запись:</translation>
    </message>
    <message>
        <location line="+29"/>
        <source>CSV: all load components</source>
        <translation>CSV со всеми компонентами нагрузки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export forces</source>
        <translation>Экспорт сил</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export moments</source>
        <translation>Экспорт моментов</translation>
    </message>
    <message>
        <location line="+30"/>
        <source> / %1</source>
        <translation> / %1</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>%1 [%2]</source>
        <translation>%1 [%2]</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>This result has no admitted building-load series.</source>
        <translation>В результате нет подтверждённых рядов нагрузок на здания.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>This result has no building-load series. Object loads require a supporting solver and recorded object geometry in the result package.</source>
        <translation>В результате нет рядов нагрузок на здания. Для расчёта нагрузок нужен соответствующий решатель, а в пакете результатов должна быть записана геометрия объектов.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>(%1, %2, %3) m</source>
        <translation>(%1, %2, %3) m</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>See recorded object metadata</source>
        <translation>См. метаданные объекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Run %1; object %2; method %3. Moment reference: %4; axes X/Y/Z in the recorded CRS %5; datum %6.</source>
        <translation>Расчёт %1, объект %2, метод %3. Точка приведения моментов: %4. Оси X/Y/Z заданы в СК %5, высотная система %6.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Hydrostatic pressure component only. %1 recorded sample(s); forces [%2], moments [%3], time [%4]. Structural strength and RF compliance were not evaluated.</source>
        <translation>Учтена только составляющая гидростатического давления. Число записей: %1. Силы [%2], моменты [%3], время [%4]. Прочность конструкций и соответствие требованиям RF не проверялись.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source> Display curves use at most %1 points per component, retaining each time bucket&apos;s minimum and maximum. CSV and graph exports contain every recorded sample.</source>
        <translation> На графике не более %1 точек на компоненту с сохранением минимума и максимума каждого интервала времени. При экспорте в CSV и графические форматы выводятся все записи.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Recorded load sample is unavailable.</source>
        <translation>Запись о нагрузке недоступна.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>t=%1 s; completed step %2. %3</source>
        <translation>t=%1 s, завершённый шаг %2. %3</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Force [%1]</source>
        <translation>Сила [%1]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Moment [%1]</source>
        <translation>Момент [%1]</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Building moment</source>
        <translation>Building moment</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Building force</source>
        <translation>Building force</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Object %1; method %2; hydrostatic pressure component; run manifest SHA-256 %3; recorded metadata %4</source>
        <translation>Object %1; method %2; hydrostatic pressure component; run manifest SHA-256 %3; recorded metadata %4</translation>
    </message>
    <message>
        <location line="+8"/>
        <location line="+7"/>
        <source>Select a recorded building load first.</source>
        <translation>Сначала выберите запись нагрузки на здание.</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+1"/>
        <location line="+1"/>
        <source>Time</source>
        <translation>Время</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose a .csv, .png, .svg or .pdf filename.</source>
        <translation>Укажите имя файла с расширением .csv, .png, .svg или .pdf.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Export recorded object loads</source>
        <translation>Экспорт записанных нагрузок на объекты</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>CSV (*.csv)</source>
        <translation>CSV (*.csv)</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+8"/>
        <source>Exported %1</source>
        <translation>Экспортировано в %1</translation>
    </message>
    <message>
        <location line="-4"/>
        <source>Export recorded moments</source>
        <translation>Экспорт записанных моментов</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Export recorded forces</source>
        <translation>Экспорт записанных сил</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>PNG (*.png);;SVG (*.svg);;PDF (*.pdf);;CSV (*.csv)</source>
        <translation>PNG (*.png);;SVG (*.svg);;PDF (*.pdf);;CSV (*.csv)</translation>
    </message>
</context>
<context>
    <name>BuildingMapController</name>
    <message>
        <location filename="../src/ui/BuildingMapController.cpp" line="+178"/>
        <source>Buildings are editable only on visible terrain without result layers or overlays.</source>
        <translation>Здания можно редактировать при включённом рельефе без слоёв результатов и наложений.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Building map requires registered terrain of at most 1,000,000 cells.</source>
        <translation>Для работы со зданиями нужен рельеф с координатной привязкой размером до 1 000 000 ячеек.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>The displayed terrain source or import settings are unresolved. Preview the source raster again.</source>
        <translation>Не удалось определить источник или параметры импорта отображаемого рельефа. Заново откройте предпросмотр исходного растра.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Declare the displayed source and its metric CRS/datum in Domain Builder, or open its verified prepared root.</source>
        <translation>Укажите отображаемый источник, его метрическую СК и высотную систему в редакторе расчётной области или откройте проверенную подготовленную сетку.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Declare the displayed source&apos;s supported Cartesian metric CRS and vertical datum in Domain Builder.</source>
        <translation>Задайте поддерживаемую декартову СК в метрах и высотную систему источника в редакторе расчётной области.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source> Pending map geometry is retained; restore its terrain context or Cancel it.</source>
        <translation> Незавершённый контур сохранён. Верните прежний рельеф или отмените построение.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Displayed terrain preview: checking the changed building mapping…</source>
        <translation>Проверка обновлённой привязки зданий к отображаемому рельефу…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Verifying displayed terrain source, registration and CRS/datum…</source>
        <translation>Проверка источника рельефа, привязки, СК и высотной системы…</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Displayed terrain rows changed or are inconsistent.</source>
        <translation>Строки отображаемого рельефа изменились или не согласуются между собой.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Displayed terrain is not rectangular.</source>
        <translation>Массив отображаемого рельефа не прямоугольный.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Displayed terrain contains nonfinite data.</source>
        <translation>Рельеф содержит неконечные значения.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Displayed terrain registration differs from the declared source.</source>
        <translation>Координатная привязка рельефа отличается от привязки указанного источника.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Displayed terrain differs from the declared source or its interpretation. Reload source preview.</source>
        <translation>Рельеф или его параметры отличаются от указанного источника. Заново откройте предпросмотр источника.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Displayed terrain is not the verified prepared root with matching CRS/datum.</source>
        <translation>Отображаемый рельеф не соответствует проверенной подготовленной сетке с заданными СК и высотной системой.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Displayed terrain values differ from the verified prepared root.</source>
        <translation>Значения рельефа отличаются от значений проверенной подготовленной сетки.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The verified terrain lacks a supported metric CRS/datum.</source>
        <translation>Для проверенного рельефа не заданы поддерживаемая метрическая СК или высотная система.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Mapped preview root identity disagrees with the displayed terrain.</source>
        <translation>Привязка сетки предпросмотра не соответствует отображаемому рельефу.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Building terrain preview failed: %1</source>
        <translation>Не удалось просмотреть рельеф для зданий: %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Building terrain preview failed unexpectedly.</source>
        <translation>Непредвиденная ошибка при просмотре рельефа для зданий.</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Pending map geometry belongs to another terrain context. It is retained; restore that context or Cancel the edit.</source>
        <translation>Незавершённый контур относится к другому рельефу. Верните прежний рельеф или отмените построение.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Displayed terrain preview (%1; %2). Source contours and mapped rigid cells apply to this grid; Run checks the final solver root.</source>
        <translation>Предпросмотр рельефа (%1, %2). На этой сетке показаны исходные контуры и ячейки жёстких препятствий. Итоговая сетка решателя проверяется при запуске расчёта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Displayed terrain preview needs attention: %1</source>
        <translation>Проверьте предпросмотр рельефа: %1</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>The terrain context changed. Verify its source preview before editing buildings.</source>
        <translation>Рельеф изменился. Проверьте предпросмотр источника перед редактированием зданий.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>There is no live polygon to apply.</source>
        <translation>Нет строящегося контура, который можно применить.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The drawing&apos;s CRS/datum changed.</source>
        <translation>Изменились СК или высотная система контура.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+88"/>
        <source>Building %1</source>
        <translation>Здание %1</translation>
    </message>
    <message>
        <location line="-76"/>
        <source>There is no live building geometry to apply.</source>
        <translation>Нет незавершённых изменений геометрии здания.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Another window or pending form changed this building. Cancel the map edit before retrying.</source>
        <translation>Здание изменено в другом окне или в открытой форме. Отмените правки на карте и повторите попытку.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Another view changed this building; deletion was not admitted.</source>
        <translation>Здание изменено в другом окне карты. Удаление отменено.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The selected building changed. Refresh selection before deleting it.</source>
        <translation>Выбранное здание изменилось. Выберите его заново перед удалением.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Finish or cancel the pending building geometry before continuing.</source>
        <translation>Сначала завершите или отмените редактирование контура здания.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Resolve the earlier pending building map command first.</source>
        <translation>Сначала выполните или отмените предыдущую команду редактирования здания на карте.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The project was closed.</source>
        <translation>Проект закрыт.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>The pending building geometry belongs to a changed terrain context.</source>
        <translation>Рельеф, с которым связан редактируемый контур, изменился.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The pending building changed in another view.</source>
        <translation>Редактируемое здание изменено в другом окне карты.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The pending building was removed in another view.</source>
        <translation>Редактируемое здание удалено в другом окне карты.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Draw a new polygon against the current source context.</source>
        <translation>Постройте новый контур на текущем рельефе.</translation>
    </message>
</context>
<context>
    <name>BuildingMapTools</name>
    <message>
        <location filename="../src/ui/BuildingMapTools.cpp" line="+49"/>
        <source>Building tools</source>
        <translation>Инструменты зданий</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Blue: source contour, orange: mapped cells, red: exterior faces.</source>
        <translation>Синий — исходный контур, оранжевый — ячейки здания, красный — внешние грани.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Navigate</source>
        <translation>Навигация</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Select</source>
        <translation>Выбрать</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Draw building</source>
        <translation>Нарисовать здание</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Move vertex</source>
        <translation>Переместить вершину</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Move building</source>
        <translation>Переместить здание</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Finish</source>
        <translation>Завершить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+36"/>
        <source>Building editing requires an editable registered metric root and explicit matching CRS/datum.</source>
        <translation>Для редактирования зданий нужна доступная для правки привязанная сетка в метрах с явно заданными совпадающими СК и высотной системой.</translation>
    </message>
    <message>
        <location line="+32"/>
        <source>Building edit suspended: the source context changed. Restore its context or Cancel; pending world coordinates are retained.</source>
        <translation>Источник изменился, редактирование приостановлено. Верните прежний источник или отмените редактирование. Введённые координаты сохранены.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Building overlay exceeds its object budget.</source>
        <translation>Слишком много объектов на слое зданий.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Building overlay exceeds its vertex budget.</source>
        <translation>Слишком много вершин на слое зданий.</translation>
    </message>
    <message>
        <location line="+19"/>
        <location line="+150"/>
        <source>Finish or cancel the pending building edit before changing selection.</source>
        <translation>Завершите или отмените правку здания перед сменой выделения.</translation>
    </message>
    <message>
        <location line="-112"/>
        <location line="+7"/>
        <source>Finish or cancel the pending building edit first.</source>
        <translation>Сначала завершите или отмените правку здания.</translation>
    </message>
    <message>
        <location line="-4"/>
        <source>Finish or cancel the other pending map interaction first.</source>
        <translation>Сначала завершите или отмените другую операцию на карте.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Click continuous world vertices; Enter/Finish closes the polygon, Backspace removes a vertex, Esc cancels.</source>
        <translation>Укажите вершины на карте. Enter или «Завершить» замыкает контур, Backspace удаляет вершину, Esc отменяет построение.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Select a compatible building; drag in a move mode. Esc cancels; Delete requests removal.</source>
        <translation>Выберите здание, доступное для правки, и перетащите его в режиме перемещения. Esc отменяет правку, Delete запрашивает удаление.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Choose a finite point inside the registered root.</source>
        <translation>Выберите точку с конечными координатами внутри привязанной сетки.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Building vertices require valid terrain support; this point is NODATA.</source>
        <translation>Вершине здания нужна точка с данными рельефа. В выбранной точке значение NODATA.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>World coordinates exceed the finite range.</source>
        <translation>Координаты точки вышли за допустимый диапазон.</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>Choose Draw building first.</source>
        <translation>Сначала выберите «Нарисовать здание».</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The footprint vertex limit has been reached.</source>
        <translation>Достигнут предел числа вершин контура.</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+31"/>
        <source>There is no drawn polygon to finish.</source>
        <translation>Нет строящегося контура.</translation>
    </message>
    <message>
        <location line="-15"/>
        <source>The footprint support exceeds the bounded authoring preview budget.</source>
        <translation>Контур охватывает слишком много ячеек для предпросмотра.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Terrain elevations exceed the building authoring range.</source>
        <translation>Отметки рельефа вышли за допустимый для здания диапазон.</translation>
    </message>
    <message>
        <location line="+28"/>
        <source>Choose a building move mode first.</source>
        <translation>Сначала включите режим перемещения здания или вершины.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Choose finite drag coordinates.</source>
        <translation>Выберите точку с конечными координатами для перемещения.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Select a building with matching CRS and datum.</source>
        <translation>Выберите здание с совпадающими СК и высотной системой.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Drag a selected vertex handle.</source>
        <translation>Перетащите маркер выбранной вершины.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Start the drag inside the selected building.</source>
        <translation>Начните перемещение внутри выбранного здания.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Choose finite registered drag coordinates.</source>
        <translation>Выберите точку с конечными координатами на привязанной сетке.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Drag coordinates exceed the finite range.</source>
        <translation>Координаты при перемещении вышли за допустимый диапазон.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>Choose an editing mode before removing a building.</source>
        <translation>Перед удалением здания включите режим редактирования.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Finish or cancel the pending building edit before removing it.</source>
        <translation>Завершите или отмените правку здания перед удалением.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Select a compatible building to remove.</source>
        <translation>Выберите здание, доступное для удаления.</translation>
    </message>
</context>
<context>
    <name>BuildingModel</name>
    <message>
        <location filename="../src/model/BuildingModel.cpp" line="+71"/>
        <source>Building</source>
        <translation>Здание</translation>
    </message>
</context>
<context>
    <name>BuildingResultMap</name>
    <message>
        <location filename="../src/ui/BuildingResultMap.cpp" line="+26"/>
        <source>Recorded building result map</source>
        <translation>Карта результатов по зданиям</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>No recorded building geometry.</source>
        <translation>Геометрия зданий не записана.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Recorded map exceeds its object display budget.</source>
        <translation>Слишком много объектов для отображения на карте.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Recorded map exceeds its vertex display budget or has invalid geometry.</source>
        <translation>Слишком много вершин или недопустимая геометрия.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Recorded map contains a nonfinite coordinate.</source>
        <translation>Карта содержит неконечную координату.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Recorded map extent cannot be displayed safely.</source>
        <translation>Границы записанной карты выходят за допустимый диапазон отображения.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Recorded Cartesian X/Y [m]; CRS %1; datum %2. Geometry from run %3; manifest SHA-256 %4.</source>
        <translation>Декартовы координаты X/Y [m], СК %1, высотная система %2. Геометрия из расчёта %3, SHA-256 манифеста %4.</translation>
    </message>
    <message>
        <location line="+92"/>
        <source>%1 [%2] at recorded t=%3 s</source>
        <translation>%1 [%2] при t=%3 s</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>X %1…%2 m; Y %3…%4 m ↑</source>
        <translation>X %1…%2 m; Y %3…%4 m ↑</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Orange: negative; blue: positive; colour range ±%1 %2. %3</source>
        <translation>Оранжевый — отрицательные значения, синий — положительные. Диапазон цветовой шкалы ±%1 %2. %3</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose an object</source>
        <translation>Выберите объект</translation>
    </message>
</context>
<context>
    <name>CoastHistogramTool</name>
    <message>
        <location filename="../src/ui/CoastHistogramTool.cpp" line="+72"/>
        <source>Show coastline</source>
        <translation>Показать береговую линию</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Reverse direction</source>
        <translation>Развернуть направление</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Count the distance from the other end of each stretch of coast</source>
        <translation>Считать расстояние от другого конца каждого участка берега</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Coast isobath:</source>
        <translation>Изобата берега:</translation>
    </message>
    <message>
        <location line="+7"/>
        <source> m</source>
        <translation> м</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Export</source>
        <translation>Экспорт</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Draw a polygon on the grid to see coastal maximum heights.</source>
        <translation>Начертите полигон на сетке, чтобы увидеть максимальные высоты волн у берега.</translation>
    </message>
    <message>
        <location line="+90"/>
        <source>%1 km</source>
        <translation>%1 км</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>%1 cells</source>
        <translation>%1 яч.</translation>
    </message>
    <message>
        <location line="+28"/>
        <source>Coast component %1</source>
        <translation>Составная часть береговой линии %1</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Finite, nonempty displayed coastline samples are required.</source>
        <translation>Для экспорта нужна хотя бы одна видимая точка береговой линии с конечным значением.</translation>
    </message>
    <message>
        <location line="+28"/>
        <location line="+1"/>
        <location line="+1"/>
        <source>Display index (gaps retained)</source>
        <translation>Порядковый номер точки с учётом пропусков</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose a PNG, SVG, or PDF graph filename.</source>
        <translation>Укажите имя файла графика в формате PNG, SVG или PDF.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Export displayed coastline</source>
        <translation>Экспорт видимой береговой линии</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 (*.%2)</source>
        <translation>%1 (*.%2)</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Coastline export failed</source>
        <translation>Не удалось экспортировать береговую линию</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Water-surface elevation</source>
        <translation>Уровень воды</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Distance is counted from the start mark of each stretch on the map (green circle).</source>
        <translation>Расстояние отсчитывается от метки начала каждого участка на карте (зелёный кружок).</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>To change the coast, drag the white vertices of the polygon on the map or change the isobath.</source>
        <translation>Чтобы изменить берег, перетащите белые вершины полигона на карте или измените изобату.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1 | Coastal elevation analysis is unavailable for this field.</source>
        <translation>%1 | Анализ уровня воды у берега для этого поля недоступен.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 | No selected elevation data.</source>
        <translation>%1 | Нет выбранных данных об уровне воды.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 | Draw a polygon on the grid.</source>
        <translation>%1 | Начертите полигон на сетке.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 | %2 small components filtered</source>
        <translation>%1 | Исключено мелких участков — %2</translation>
    </message>
    <message>
        <location line="+45"/>
        <source>Depth that separates the coast from the sea: cells shallower than this are land, and the coast is the sea cells next to them. Default: the minimum calculation depth of the parameters, %1 m. The vertices of the polygon can be dragged on the map.</source>
        <translation>Глубина, отделяющая берег от моря: ячейки мельче неё считаются сушей, а берег — соседние с ними морские ячейки. По умолчанию — минимальная глубина расчёта из параметров, %1 м. Вершины полигона можно перетаскивать на карте.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Changed here: type %1 to return to the default.</source>
        <translation>Изменено здесь: введите %1, чтобы вернуться к значению по умолчанию.</translation>
    </message>
    <message>
        <location line="+727"/>
        <source>Distance along the coast from the start of each stretch, km</source>
        <translation>Расстояние вдоль берега от начала участка, км</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Distance along the coast from the start of each stretch, grid cells</source>
        <translation>Расстояние вдоль берега от начала участка, ячейки сетки</translation>
    </message>
    <message>
        <location line="+75"/>
        <source>Stretch %1: %2 from the start, %3 %4</source>
        <translation>Участок %1: %2 от начала, %3 %4</translation>
    </message>
    <message>
        <location line="-864"/>
        <source>Coastal polygon (%1 nodes, %2)</source>
        <translation>Полигон (узлов — %1, %2)</translation>
    </message>
    <message>
        <location line="-2"/>
        <source>%L1 km of coast</source>
        <translation>%L1 км берега</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%L1 grid intervals of coast</source>
        <translation>%L1 шага сетки вдоль берега</translation>
    </message>
    <message>
        <location line="+682"/>
        <source>No coast data</source>
        <translation>Нет данных о береговой линии</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Select elevation or maximum elevation</source>
        <translation>Выберите уровень воды или максимальный уровень воды</translation>
    </message>
    <message>
        <location line="+38"/>
        <source>Absolute elevation (%1)</source>
        <translation>Абсолютная отметка (%1)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>unknown units</source>
        <translation>единицы неизвестны</translation>
    </message>
</context>
<context>
    <name>ColorSchemeCatalog</name>
    <message>
        <location filename="../src/ui/ColorSchemeCatalog.cpp" line="+83"/>
        <source>My scheme</source>
        <translation>Моя схема</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 (copy)</source>
        <translation>%1 (копия)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 (%2)</source>
        <translation>%1 (%2)</translation>
    </message>
    <message>
        <location line="+99"/>
        <source>The shared colour schemes cannot be read from %1.</source>
        <translation>Не удалось прочитать общие цветовые схемы из %1.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The shared colour scheme file %1 is not valid JSON.</source>
        <translation>Файл общих цветовых схем %1 содержит неверный JSON.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>The folder of %1 cannot be created.</source>
        <translation>Не удалось создать папку для %1.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The shared colour schemes exceed the size the catalogue reads back.</source>
        <translation>Файл общих цветовых схем превышает допустимый размер.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The shared colour schemes cannot be written to %1.</source>
        <translation>Не удалось записать общие цветовые схемы в %1.</translation>
    </message>
</context>
<context>
    <name>ColorSchemeDialog</name>
    <message>
        <location filename="../src/ui/ColorSchemeEditor.cpp" line="+1249"/>
        <source>Palette</source>
        <translation>Палитра</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Palette — %1</source>
        <translation>Палитра — %1</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>This scheme cannot be stored with the layer: %1</source>
        <translation>Не удалось сохранить схему вместе со слоем: %1</translation>
    </message>
</context>
<context>
    <name>ColorSchemeEditor</name>
    <message>
        <location line="-1058"/>
        <source>Shared scheme:</source>
        <translation>Общая схема:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The layer is drawn in a standard or shared scheme; changing its colours makes an own copy.</source>
        <translation>Слой использует стандартную или общую схему. При изменении цветов создаётся копия.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Own scheme of the layer</source>
        <translation>Собственная схема слоя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The layer keeps a scheme of its own, stored in the project with the layer.</source>
        <translation>Собственная схема сохраняется в проекте вместе со слоем.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Name:</source>
        <translation>Название:</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The name the scheme is shared under.</source>
        <translation>Название, под которым будет доступна общая схема.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Make shared</source>
        <translation>Сделать общей</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Offer this scheme to every layer (kept in the user profile).</source>
        <translation>Сохранить схему в профиле пользователя, чтобы она была доступна всем слоям.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Scale limits</source>
        <translation>Границы шкалы</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Defined</source>
        <translation>Заданные</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The ends of the scale are those set here (Max and Min).</source>
        <translation>Границы шкалы задаются полями «Макс.» и «Мин.».</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Automatic (data range)</source>
        <translation>По диапазону данных</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The ends of the scale follow the values shown.</source>
        <translation>Границы шкалы совпадают с диапазоном отображаемых значений.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>From data</source>
        <translation>Из данных</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Set Max and Min to the range of the values.</source>
        <translation>Установить границы шкалы по диапазону данных.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Selected interval</source>
        <translation>Выбранный интервал</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>One colour</source>
        <translation>Один цвет</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>One colour over the selected interval, without a gradient.</source>
        <translation>Заполнить выбранный интервал одним цветом.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Interpolation</source>
        <translation>Интерполяция</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>HSV (Max)</source>
        <translation>HSV (макс.)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The hue goes the long way round the colour circle.</source>
        <translation>Изменение тона по длинной дуге цветового круга.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>HSV (Min)</source>
        <translation>HSV (мин.)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The hue goes the short way round the colour circle.</source>
        <translation>Изменение тона по короткой дуге цветового круга.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Straight mix of red, green and blue.</source>
        <translation>Линейное смешивание красного, зелёного и синего.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Emphasize</source>
        <translation>Усилить контраст</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>HSV: hues near red, green and blue take less of the interval.</source>
        <translation>HSV: оттенки красного, зелёного и синего занимают меньшую часть интервала.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Non-linear</source>
        <translation>Нелинейно</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The colours are compressed towards one end; drag the middle line on the scale.</source>
        <translation>Цвета сгущаются к одному краю. Перетащите среднюю линию на шкале.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>HSV: saturation taken off (left - as is, right - white).</source>
        <translation>HSV: уменьшение насыщенности. Слева — исходный цвет, справа — белый.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>HSV: brightness taken off (left - as is, right - black).</source>
        <translation>HSV: уменьшение яркости. Слева — исходный цвет, справа — чёрный.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>No value:</source>
        <translation>Нет данных:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Colour of places without a value (NaN); not set - transparent.</source>
        <translation>Цвет участков без значения (NaN). По умолчанию они прозрачны.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Not set</source>
        <translation>Не задан</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Places without a value stay transparent.</source>
        <translation>Участки без значения прозрачны.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>The maximum of the scale. A number typed here fixes the limits.</source>
        <translation>Максимум шкалы. Введённое число задаёт пределы шкалы.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>The minimum of the scale. A number typed here fixes the limits.</source>
        <translation>Минимум шкалы. Введённое число задаёт пределы шкалы.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Max</source>
        <translation>Макс.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Min</source>
        <translation>Мин.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Scale</source>
        <translation>Шкала</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Add a level in the middle of the widest interval</source>
        <translation>Добавить уровень в середину самого широкого интервала</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Add a level above the selected one</source>
        <translation>Добавить уровень выше выбранного</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Add a level below the selected one</source>
        <translation>Добавить уровень ниже выбранного</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove the selected level</source>
        <translation>Удалить выбранный уровень</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+698"/>
        <source>Value</source>
        <translation>Значение</translation>
    </message>
    <message>
        <location line="-698"/>
        <location line="+696"/>
        <source>Colour</source>
        <translation>Цвет</translation>
    </message>
    <message>
        <location line="-696"/>
        <source>Colour above</source>
        <translation>Цвет выше</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Table</source>
        <translation>Таблица</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Auto-apply: the map follows every change at once</source>
        <translation>Применять изменения на карте сразу</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Make discrete: bands of one colour at a fixed step</source>
        <translation>Разбить шкалу на одноцветные полосы с заданным шагом</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Logarithmic scale (positive values only)</source>
        <translation>Логарифмическая шкала (только положительные значения)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Reverse the scheme</source>
        <translation>Обратить порядок цветов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Keep the levels on their values when the ends of the scale change</source>
        <translation>Сохранять значения уровней при изменении границ шкалы</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Keep a level at zero when the ends change</source>
        <translation>Сохранять уровень на нуле при изменении границ шкалы</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Delete the selected level</source>
        <translation>Удалить выбранный уровень</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Two-colour level: one colour below it, another above (a band edge)</source>
        <translation>Граница полосы: разные цвета ниже и выше уровня</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Back to the scheme the window opened with</source>
        <translation>Восстановить схему, с которой открыто окно</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Undo (Ctrl+Z)</source>
        <translation>Отменить (Ctrl+Z)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Redo (Ctrl+Y)</source>
        <translation>Повторить (Ctrl+Y)</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Delete level</source>
        <translation>Удалить уровень</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Two-colour level</source>
        <translation>Двухцветный уровень</translation>
    </message>
    <message>
        <location line="+231"/>
        <source>Enter the name the scheme is shared under.</source>
        <translation>Введите название общей схемы.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>«%1» is the name of a standard scheme; choose another.</source>
        <translation>«%1» — название стандартной схемы. Выберите другое.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>A shared scheme «%1» exists. Replace it?</source>
        <translation>Общая схема «%1» уже есть. Заменить её?</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>«%1» is offered to the layers, but it was not written: %2</source>
        <translation>Схема «%1» доступна слоям, но сохранить её не удалось: %2</translation>
    </message>
    <message>
        <location line="+129"/>
        <location line="+12"/>
        <source>Discrete scheme</source>
        <translation>Дискретная схема</translation>
    </message>
    <message>
        <location line="-12"/>
        <source>Band step%1:</source>
        <translation>Шаг полос%1:</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The step is too small: at most 256 bands.</source>
        <translation>Шаг слишком мал. Допускается не более 256 полос.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Number of bands:</source>
        <translation>Число полос:</translation>
    </message>
    <message>
        <location line="+74"/>
        <source>%1 is outside the scale.</source>
        <translation>Значение %1 вне границ шкалы.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>A scheme holds at most %1 levels.</source>
        <translation>В схеме может быть не более %1 уровней.</translation>
    </message>
    <message>
        <location line="+140"/>
        <source>Colour below</source>
        <translation>Цвет ниже</translation>
    </message>
    <message>
        <location line="+103"/>
        <source>%1 (shared)</source>
        <translation>%1 (общая)</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>the layer</source>
        <translation>слой</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>«%1» is drawn in its own scheme, made from «%2».</source>
        <translation>Для «%1» используется собственная схема на основе «%2».</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>«%1» is drawn in the shared scheme «%2».</source>
        <translation>Для «%1» используется общая схема «%2».</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Palette</source>
        <translation>Палитра</translation>
    </message>
</context>
<context>
    <name>ColorSwatchButton</name>
    <message>
        <location filename="../src/ui/ColorScaleWidget.cpp" line="+53"/>
        <source>%1 (opacity %2 %)</source>
        <translation>%1 (непрозрачность %2 %)</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Colour</source>
        <translation>Цвет</translation>
    </message>
</context>
<context>
    <name>DataSourceInspector</name>
    <message>
        <location filename="../src/ui/DataSourceInspector.cpp" line="+134"/>
        <source>unavailable</source>
        <translation>Недоступен</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>available</source>
        <translation>Доступен</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>checking</source>
        <translation>Проверка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>rechecking</source>
        <translation>Повторная проверка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>loading_preview</source>
        <translation>Загрузка предпросмотра</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>registered</source>
        <translation>С геопривязкой</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>unregistered (cell coordinates)</source>
        <translation>Без геопривязки (координаты ячеек)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>north_first</source>
        <translation>От севера к югу</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>positive_up</source>
        <translation>Положительное направление вверх</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>positive_down</source>
        <translation>Положительное направление вниз</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>declared_source</source>
        <translation>Указанный источник</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>prepared_root</source>
        <translation>Подготовленная корневая сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>unresolved</source>
        <translation>Не определена</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>not_loaded</source>
        <translation>Не загружен</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>yes</source>
        <translation>Да</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>no</source>
        <translation>Нет</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Unknown (not declared for this source)</source>
        <translation>Не указано для этого источника</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>cell</source>
        <translation>Ячейка</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Inspect the selected terrain before model preparation. CRS and datum are declarations; this panel does not transform coordinates.</source>
        <translation>Проверьте выбранный рельеф перед подготовкой модели. Панель показывает заявленные систему координат и высотную основу без преобразования координат.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Problems and required actions</source>
        <translation>Замечания и необходимые действия</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Recheck</source>
        <translation>Проверить заново</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cancel inspection</source>
        <translation>Отменить проверку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Preview source</source>
        <translation>Просмотреть источник</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Repair source link…</source>
        <translation>Восстановить связь с источником…</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Source files changed; previous inspection is invalidated.</source>
        <translation>Файлы источника изменились. Проверьте их заново.</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+91"/>
        <source>No project source selected.</source>
        <translation>Выберите источник данных проекта.</translation>
    </message>
    <message>
        <location line="-47"/>
        <source>Loading source preview; previous inspection is invalidated.</source>
        <translation>Загружается предварительный просмотр источника. Результаты прежней проверки устарели.</translation>
    </message>
    <message>
        <location line="+56"/>
        <location line="+1"/>
        <source>Unknown until source binding is verified</source>
        <translation>Неизвестны до проверки связи с источником</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Choose a terrain file or repair the project&apos;s source link.</source>
        <translation>Выберите файл рельефа или восстановите связь с источником проекта.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Inspecting source, normalization, coverage and loaded-preview identity…</source>
        <translation>Проверка источника данных, нормализации, покрытия и соответствия предпросмотра…</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Source inspection is unavailable while this workspace closes. Finish closing or reopen the project.</source>
        <translation>Проверка источника недоступна, пока рабочая область закрывается. Завершите закрытие или откройте проект заново.</translation>
    </message>
    <message>
        <location line="+48"/>
        <source>Inspection cancelled. Recheck or preview the source to obtain current metadata.</source>
        <translation>Проверка отменена. Для получения актуальных сведений проверьте или просмотрите источник заново.</translation>
    </message>
</context>
<context>
    <name>DomainBuilderWidget</name>
    <message>
        <location filename="../src/ui/DomainBuilderWidget.cpp" line="+412"/>
        <source>Source raster</source>
        <translation>Исходный растр</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Browse…</source>
        <translation>Обзор…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Raster file</source>
        <translation>Файл растра</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Supported formats: ASC, Z matrix and numerical HDF5 rasters in metres.</source>
        <translation>Поддерживаемые форматы: ASC, матрица Z и числовые растры HDF5 в метрах.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Preview source raster</source>
        <translation>Просмотр исходного растра</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Interpretation and registration</source>
        <translation>Интерпретация и координатная привязка</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Auto from source format / metadata</source>
        <translation>По формату и метаданным</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Elevations positive upward</source>
        <translation>Высоты положительны вверх</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Depths positive downward</source>
        <translation>Глубины положительны вниз</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Vertical values</source>
        <translation>Значения по вертикали</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Auto uses elevations for ASC and depths for Z and HDF5 bathymetry. HDF5 metadata takes precedence.</source>
        <translation>По умолчанию ASC содержит высоты, а Z и батиметрия HDF5 — глубины. Приоритет имеют метаданные HDF5.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Set grid coordinates for Z or unregistered HDF5</source>
        <translation>Задать координаты сетки для Z или HDF5 без привязки</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Lower-left corner X [m]</source>
        <translation>X левого нижнего угла [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Lower-left corner Y [m]</source>
        <translation>Y левого нижнего угла [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Square cell size [m]</source>
        <translation>Сторона квадратной ячейки [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Declare a NODATA value for Z input</source>
        <translation>Задать значение NODATA для файла Z</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Source NODATA value</source>
        <translation>Исходное значение NODATA</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Row 0 is north. Use the lower-left grid corner as the origin. Overrides must agree with embedded HDF5 metadata.</source>
        <translation>Строка 0 — северная. Начало координат — левый нижний угол сетки. Заданные координаты должны совпадать с метаданными HDF5.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Coordinates</source>
        <translation>Координаты</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Declared Cartesian CRS in metres</source>
        <translation>Исходная декартова система координат в метрах</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Declared vertical datum</source>
        <translation>Исходная высотная система</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Horizontal CRS</source>
        <translation>Горизонтальная система координат</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Vertical datum</source>
        <translation>Высотная система</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Enter the raster’s existing Cartesian CRS and vertical datum. Preparation uses those coordinates as supplied.</source>
        <translation>Укажите декартову систему координат и высотную систему исходного растра. Подготовка использует координаты без преобразования.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Crop / region</source>
        <translation>Обрезка / область</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Crop input (zero-based, northern row first)</source>
        <translation>Обрезать растр (с нуля, первая строка — север)</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>First column</source>
        <translation>Первый столбец</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>First row</source>
        <translation>Первая строка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Column count</source>
        <translation>Число столбцов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Row count</source>
        <translation>Число строк</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Grid refinement ratio</source>
        <translation>Коэффициент сгущения сетки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Refinement repeats each input cell value across the finer cells.</source>
        <translation>При сгущении все новые ячейки получают значение исходной ячейки, которую они делят.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Output</source>
        <translation>Выходные данные</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Choose…</source>
        <translation>Выбрать…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>New output folder</source>
        <translation>Новая папка для результатов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export triangular mesh</source>
        <translation>Экспорт треугольной сетки</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Coastal FV profiles use grids. The prepared-mesh DG profile uses the verified mesh.</source>
        <translation>Прибрежные профили FV используют расчётные сетки. Профиль DG для подготовленной треугольной сетки использует проверенную сетку.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepare domain</source>
        <translation>Подготовить расчётную область</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Check source and inspect geometry</source>
        <translation>Проверить растр и геометрию</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Preparation</source>
        <translation>Подготовка</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Prepare a hierarchy / adaptive mesh package</source>
        <translation>Подготовить пакет вложенных сеток или адаптивной сетки</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Hierarchy and adaptation</source>
        <translation>Вложенные сетки и адаптация</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Solver</source>
        <translation>Решатель</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Legacy coastal FV (CPU)</source>
        <translation>Классический прибрежный FV (CPU)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Reference coastal FV (CPU)</source>
        <translation>Эталонный прибрежный FV (CPU)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Buildings FV (CPU, hydrostatic pressure only)</source>
        <translation>FV со зданиями (CPU, только гидростатическое давление)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared hierarchy FV (CPU)</source>
        <translation>FV на подготовленных вложенных сетках (CPU)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared mesh DG (CPU)</source>
        <translation>DG на подготовленной сетке (CPU)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Adaptive wet/dry DG (CPU)</source>
        <translation>Адаптивный DG с затоплением и осушением (CPU)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Solver profile</source>
        <translation>Профиль решателя</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Water level and time</source>
        <translation>Уровень воды и время</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Still-water elevation [m]</source>
        <translation>Уровень воды в покое [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time step [s]</source>
        <translation>Шаг по времени [s]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Step count</source>
        <translation>Число шагов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum CFL</source>
        <translation>Максимальное CFL</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Hierarchy time stepping</source>
        <translation>Шаги по времени на вложенных сетках</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Synchronous SSPRK2</source>
        <translation>Синхронный SSPRK2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Local conservative steps</source>
        <translation>Локальные консервативные шаги</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time stepping</source>
        <translation>Шаги по времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Local steps exchange integrated face fluxes and synchronize at each root interval. This coupling is first order in time.</source>
        <translation>При локальных шагах сетки обмениваются интегральными потоками через грани и синхронизируются на каждом шаге корневой сетки. Схема сопряжения имеет первый порядок по времени.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Wet/dry mesh</source>
        <translation>Сетка для затопления и осушения</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Dry depth [m]</source>
        <translation>Порог осушения [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Depth threshold for dry cells and the momentum limiter.</source>
        <translation>Порог глубины для сухих ячеек и ограничителя импульса.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Adapt the mesh during the calculation</source>
        <translation>Адаптировать сетку в ходе расчёта</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Refine the moving wet/dry front</source>
        <translation>Сгущать сетку у движущейся границы затопления</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Adapt every N steps</source>
        <translation>Адаптировать каждые N шагов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Number of output steps between mesh adaptations.</source>
        <translation>Число шагов выдачи результатов между адаптациями сетки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Max. refinement depth</source>
        <translation>Макс. глубина сгущения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum triangles</source>
        <translation>Макс. число треугольников</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Refine threshold [m]</source>
        <translation>Порог сгущения [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coarsen threshold [m]</source>
        <translation>Порог укрупнения [m]</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Each refined triangle inherits its parent’s bed elevation. Refining and coarsening conserve water. Each output step can contain several internal steps.</source>
        <translation>После сгущения каждый треугольник наследует отметку дна исходного треугольника. Сгущение и укрупнение сохраняют объём воды. На один шаг выдачи результатов может приходиться несколько внутренних шагов.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Boundary and coastal patches</source>
        <translation>Граница и прибрежные участки</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Reflective</source>
        <translation>Отражающая</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Absorbing</source>
        <translation>Поглощающая</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Outer boundary</source>
        <translation>Внешняя граница</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coupled coarse/fine coastal patches</source>
        <translation>Сопрячь прибрежные сетки с разным шагом</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Interface column</source>
        <translation>Столбец сопряжения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Y spacing / time step ratio</source>
        <translation>Отношение шагов по Y и времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The western MacCormack patch uses coarser Y spacing. The eastern FV patch uses the input grid. Both use the same X spacing. Preflight checks the initial wave and wet offshore cells.</source>
        <translation>На западном участке схема Маккормака использует более крупный шаг по Y. Схема FV на восточном участке использует исходную сетку. Шаг по X одинаков. Перед запуском проверяются начальная волна и затопленные ячейки в море.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Initial wave</source>
        <translation>Начальная волна</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Add initial wave ellipse</source>
        <translation>Задать эллипс начальной волны</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Wave centre X [m]</source>
        <translation>X центра волны [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Wave centre Y [m]</source>
        <translation>Y центра волны [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Semi-axis X [m]</source>
        <translation>Полуось X [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Semi-axis Y [m]</source>
        <translation>Полуось Y [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Amplitude [m]</source>
        <translation>Амплитуда [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Rotation [degrees]</source>
        <translation>Угол поворота [degrees]</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Scenario</source>
        <translation>Сценарий</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Input licence</source>
        <translation>Лицензия на исходные данные</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Input version</source>
        <translation>Версия исходных данных</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Save and open run scenario…</source>
        <translation>Сохранить и открыть сценарий расчёта…</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Runup</source>
        <translation>Накат</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>No prepared domain loaded.</source>
        <translation>Расчётная область не загружена.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Show triangular mesh</source>
        <translation>Показать треугольную сетку</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Show nested regions</source>
        <translation>Показать вложенные области</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Geometry and quality</source>
        <translation>Геометрия и качество</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Open prepared domain…</source>
        <translation>Открыть подготовленную расчётную область…</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Show grid</source>
        <translation>Показать сетку</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Verify saved domain</source>
        <translation>Проверить сохранённую расчётную область</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Reload shared draft</source>
        <translation>Перезагрузить общий черновик</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Choose an elevation grid and declare its coordinate systems.</source>
        <translation>Выберите сетку высот и укажите её системы координат.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Input elevations</source>
        <translation>Исходные высоты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Raster data (*.asc *.grd *.z *.h5 *.hdf5);;ESRI ASCII grid (*.asc *.grd);;Z matrix (*.z);;Numerical HDF5 raster (*.h5 *.hdf5);;All files (*)</source>
        <translation>Растровые данные (*.asc *.grd *.z *.h5 *.hdf5);;Сетка ESRI ASCII (*.asc *.grd);;Матрица Z (*.z);;Числовой растр HDF5 (*.h5 *.hdf5);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Parent folder for new domain</source>
        <translation>Родительская папка для новой расчётной области</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Open prepared domain</source>
        <translation>Открыть подготовленную расчётную область</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared domain manifest (prepared-domain.json);;JSON files (*.json)</source>
        <translation>Описание подготовленной расчётной области (prepared-domain.json);;Файлы JSON (*.json)</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Save canonical run scenario</source>
        <translation>Сохранить сценарий в формате расчёта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>RunConfig JSON (*.json)</source>
        <translation>RunConfig JSON (*.json)</translation>
    </message>
    <message>
        <location line="+70"/>
        <source>Choose an existing source raster.</source>
        <translation>Выберите существующий исходный растр.</translation>
    </message>
    <message>
        <location line="+92"/>
        <source>Complete the finite numeric source field %1.</source>
        <translation>Введите конечное число в поле «%1» источника данных.</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>The domain editor has not finished initialization.</source>
        <translation>Редактор расчётной области ещё загружается.</translation>
    </message>
    <message>
        <location line="+82"/>
        <source>The saved authoring draft needs explicit prepared-domain verification.</source>
        <translation>Проверьте подготовленную расчётную область, чтобы использовать сохранённый черновик.</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+382"/>
        <location line="+345"/>
        <source>Wait for the current domain operation to finish.</source>
        <translation>Дождитесь завершения операции над расчётной областью.</translation>
    </message>
    <message>
        <location line="-697"/>
        <source>Shared domain draft could not be restored: %1</source>
        <translation>Не удалось восстановить общий черновик расчётной области: %1</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Another window changed the shared domain draft. Commit is blocked; reload the shared draft to discard this local edit.</source>
        <translation>Общий черновик расчётной области изменён в другом окне. Чтобы сбросить местные правки и продолжить, перезагрузите общий черновик.</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+49"/>
        <source>Wait for the current domain operation before saving its draft.</source>
        <translation>Перед сохранением черновика дождитесь завершения операции над расчётной областью.</translation>
    </message>
    <message>
        <location line="-44"/>
        <location line="+49"/>
        <source>Complete the numeric field %1 before saving the domain draft.</source>
        <translation>Перед сохранением черновика расчётной области заполните числовое поле «%1».</translation>
    </message>
    <message>
        <location line="-27"/>
        <source>The authored hierarchy root dimensions exceed their integer range.</source>
        <translation>Размеры корневой сетки выходят за допустимый диапазон целых чисел.</translation>
    </message>
    <message>
        <location line="+31"/>
        <source>Another window changed the domain draft. Reload it before committing these local edits.</source>
        <translation>Черновик расчётной области изменён в другом окне. Перезагрузите его перед применением правок.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Domain preparation settings changed. Prepare or verify the matching domain before saving a scenario.</source>
        <translation>Настройки подготовки изменились. Подготовьте или проверьте соответствующую расчётную область перед сохранением сценария.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Domain settings are local to this editor.</source>
        <translation>Настройки расчётной области действуют только в этом редакторе.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Domain edits are pending. Apply the field or save the project to commit them.</source>
        <translation>Правки расчётной области ещё не применены. Примените изменения поля или сохраните проект.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Domain draft belongs to the shared project. Undo/Redo restores its settings.</source>
        <translation>Черновик расчётной области хранится в общем проекте. Настройки можно восстановить отменой или повтором действия.</translation>
    </message>
    <message>
        <location line="+69"/>
        <source>Wait for the current preparation to finish.</source>
        <translation>Дождитесь окончания подготовки.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>A preparation is already running.</source>
        <translation>Подготовка уже выполняется.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Choose an existing ASC, Z or numerical HDF5 raster.</source>
        <translation>Выберите существующий растр в формате ASC, Z или числовом HDF5.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Choose a new output folder inside an existing parent folder.</source>
        <translation>Выберите новую папку для результатов внутри существующей папки.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Declare the Cartesian horizontal CRS and vertical datum before preparation.</source>
        <translation>Перед подготовкой укажите декартову горизонтальную систему координат и высотную систему.</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+95"/>
        <source>Complete the numeric field %1.</source>
        <translation>Заполните числовое поле «%1».</translation>
    </message>
    <message>
        <location line="-87"/>
        <source>Z preparation requires explicit lower-left grid coordinates and cell size.</source>
        <translation>Для подготовки файла Z явно задайте координаты левого нижнего угла сетки и размер ячейки.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>Legacy preparation arguments describe default ASC input. Use the local Prepare domain workflow for other raster interpretations.</source>
        <translation>Параметры прежнего способа подготовки рассчитаны на стандартный ASC. Для остальных вариантов используйте команду «Подготовить расчётную область» в редакторе.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Could not create the private preparation definition: %1</source>
        <translation>Не удалось создать временное описание подготовки: %1</translation>
    </message>
    <message>
        <location line="+43"/>
        <source>The hierarchy form has unapplied edits. Apply the region to include it in this report.</source>
        <translation>Есть неприменённые правки вложенных сеток. Примените правки области, чтобы включить её в отчёт.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Source inspection is unavailable while this workspace closes.</source>
        <translation>Проверка источника данных недоступна, пока рабочая область закрывается.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Complete the crop rectangle before checking source quality.</source>
        <translation>Перед проверкой растра заполните параметры прямоугольника обрезки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Choose an existing source raster to inspect.</source>
        <translation>Выберите существующий растр для проверки.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Checking source registration, terrain validity and selected crop…</source>
        <translation>Проверка привязки растра, значений рельефа и области обрезки…</translation>
    </message>
    <message>
        <location line="+64"/>
        <source>Source inspection cancelled or superseded; its result was discarded.</source>
        <translation>Результат проверки растра отброшен: проверка отменена или запущена заново.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source inspection finished. Review geometry, quality and budgets before preparation.</source>
        <translation>Проверка растра завершена. Перед подготовкой проверьте геометрию, качество и ограничения.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source inspection failed: %1</source>
        <translation>Не удалось проверить исходный растр: %1</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Preparation is unavailable while this workspace closes.</source>
        <translation>Подготовка недоступна, пока рабочая область закрывается.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Preparing grid and geometry…</source>
        <translation>Подготовка сетки и геометрии…</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Preparation timed out. No domain was opened.</source>
        <translation>Истекло время подготовки. Расчётная область не открыта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Preparation cancelled. No domain was opened.</source>
        <translation>Подготовка отменена. Расчётная область не открыта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Preparation failed: %1</source>
        <translation>Не удалось завершить подготовку: %1</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Wait for the current preparation or cancel it first.</source>
        <translation>Дождитесь завершения текущей подготовки или отмените её.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared-domain manifest does not exist.</source>
        <translation>Файл описания подготовленной расчётной области отсутствует.</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+13"/>
        <source>Domain could not be opened: %1</source>
        <translation>Не удалось открыть расчётную область: %1</translation>
    </message>
    <message>
        <location line="-10"/>
        <source>Verifying prepared grid, hashes and geometry…</source>
        <translation>Проверка подготовленной сетки, контрольных сумм и геометрии…</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Domain loading cancelled.</source>
        <translation>Загрузка расчётной области отменена.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The shared domain draft changed; the previous admission was discarded.</source>
        <translation>Общий черновик расчётной области изменился. Результат предыдущей проверки отброшен.</translation>
    </message>
    <message>
        <location line="+43"/>
        <source>Domain verified, but its draft could not be saved: %1</source>
        <translation>Расчётная область проверена, но не удалось сохранить её черновик: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared domain verified. Configure the runup scenario or show the grid.</source>
        <translation>Подготовленная расчётная область проверена. Настройте сценарий наката или покажите сетку.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Preparation timed out; stopping…</source>
        <translation>Истекло время подготовки. Остановка…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cancelling…</source>
        <translation>Отмена…</translation>
    </message>
    <message>
        <location line="+29"/>
        <source>Checking scenario settings…</source>
        <translation>Проверка настроек сценария…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Wait for the scenario settings check.</source>
        <translation>Дождитесь завершения проверки настроек сценария.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Wait for domain preparation or verification to finish.</source>
        <translation>Дождитесь завершения подготовки или проверки расчётной области.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Prepare or open a verified domain before saving a scenario.</source>
        <translation>Перед сохранением сценария подготовьте расчётную область или откройте проверенную.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Scenario is ready to save. Validate and dry-run it before launch.</source>
        <translation>Сценарий готов к сохранению. Перед запуском проверьте его и выполните пробный запуск.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Scenario needs attention: %1</source>
        <translation>Требуется исправить сценарий: %1</translation>
    </message>
    <message>
        <location line="+58"/>
        <source>Open a verified prepared domain first.</source>
        <translation>Сначала откройте проверенную подготовленную расчётную область.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose a scenario file path.</source>
        <translation>Выберите путь к файлу сценария.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>The scenario must not overwrite a prepared-domain asset or input grid.</source>
        <translation>Сценарий нельзя сохранять поверх исходной сетки или файла подготовленной расчётной области.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The scenario must not overwrite a child-grid asset.</source>
        <translation>Сценарий нельзя сохранять поверх файла вложенной сетки.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Saving scenario…</source>
        <translation>Сохранение сценария…</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Scenario saved. Review it, then start with a compatible solver library.</source>
        <translation>Сценарий сохранён. Проверьте его и запустите расчёт с совместимой библиотекой решателя.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Scenario saved. Review it, then use Validate / Dry-run in the run panel.</source>
        <translation>Сценарий сохранён. Проверьте его, затем выполните проверку и пробный запуск на панели расчёта.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>Requires a compatible solver library. One static Cartesian grid, sealed rigid buildings and hydrostatic pressure loads only; no mesh, hierarchy, coastal patch, openings or raised floors. The current geometry is retained and incompatible inputs block scenario generation. Structural strength and RF compliance are not calculated.</source>
        <translation>Требуется совместимая библиотека решателя. Поддерживаются одна неподвижная декартова сетка, жёсткие водонепроницаемые здания и нагрузки только от гидростатического давления. Треугольные и вложенные сетки, прибрежные участки сопряжения, проёмы и поднятые этажи не поддерживаются. Геометрия сохраняется. При несовместимых данных сценарий не создаётся. Прочность конструкций и соответствие требованиям RF не рассчитываются.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Developer profile: P1 DG with moving wet/dry shoreline, optional mesh refinement and coarsening during the run, and reflective walls. Scientific qualification is not complete.</source>
        <translation>Профиль для разработчиков: P1 DG с движущейся границей затопления, возможностью сгущать и укрупнять сетку в ходе расчёта и отражающими стенками. Научная валидация не завершена.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Developer profile: P2 DG on the prepared triangular mesh; fully wet domains only, reflective boundary. Mesh adaptation occurs before the run.</source>
        <translation>Профиль для разработчиков: P2 DG на подготовленной треугольной сетке. Поддерживаются полностью затопленные расчётные области с отражающей границей. Сетка адаптируется перед расчётом.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Conservative FV on the prepared hierarchy leaves; choose synchronous or local time stepping. Reflective boundary.</source>
        <translation>Консервативная схема FV на конечных уровнях подготовленных вложенных сеток. Выберите синхронные или локальные шаги по времени. Граница отражающая.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Wet/dry coastal FV; optional coupled coarse/fine patches.</source>
        <translation>Прибрежная схема FV с затоплением и осушением. Можно сопрягать участки с разным шагом сетки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Reference wet/dry FV on one structured grid.</source>
        <translation>Эталонная схема FV с затоплением и осушением на одной структурированной сетке.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Geometry settings have changed. The previous prepared package is not a preview of these edits; prepare or verify matching geometry.</source>
        <translation>Настройки геометрии изменились. Чтобы посмотреть новую геометрию, подготовьте её или проверьте подходящий пакет.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1 × %2 cells (%3 total); spacing %4 m
X: %5 … %6 m; Y: %7 … %8 m
CRS: %9; vertical datum: %10</source>
        <translation>%1 × %2 ячеек (всего %3), шаг %4 m
X: %5 … %6 m; Y: %7 … %8 m
Система координат: %9; высотная система: %10</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>
Prepared mesh: %1 triangles, %2 vertices. DG uses this mesh; FV uses grid cells.</source>
        <translation>
Подготовленная сетка: треугольников — %1, вершин — %2. DG использует эту сетку, FV — ячейки расчётной сетки.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>
Hierarchy: root + %1 child regions.</source>
        <translation>
Вложенные сетки: корневая и подчинённые области (%1).</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>
Coastal coupling: interface column %1; western dy = %2 m, eastern dy = %3 m; equal dx = %3 m. Time-step ratio %4.</source>
        <translation>
Сопряжение прибрежных участков: столбец %1; на западе dy = %2 m, на востоке dy = %3 m, общий шаг dx = %3 m. Отношение шагов по времени: %4.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>No project is attached.</source>
        <translation>Проект не подключён.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Authoring generation exhausted; reopen the editor.</source>
        <translation>Исчерпан счётчик версий черновика. Откройте редактор заново.</translation>
    </message>
    <message>
        <location filename="../src/ui/DomainSourceInspectionTask_p.inc" line="+19"/>
        <source>Source inspection failed without publication.</source>
        <translation>Не удалось проверить источник данных. Результат проверки не сохранён.</translation>
    </message>
</context>
<context>
    <name>DomainGeometryPreview</name>
    <message>
        <location filename="../src/ui/DomainBuilderWidget.cpp" line="-1591"/>
        <source>Prepare or open a domain to preview geometry.</source>
        <translation>Для просмотра геометрии подготовьте или откройте расчётную область.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>North ↑   Elevation preview</source>
        <translation>Север ↑   Высоты</translation>
    </message>
    <message>
        <location line="+83"/>
        <source>Elevation preview: at most 100 × 100 samples</source>
        <translation>Просмотр высот: до 100 × 100 отсчётов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Mesh hidden; %1 verified triangles</source>
        <translation>Сетка скрыта. Проверено треугольников: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Mesh: %1 triangles; %2 triangle edges shown</source>
        <translation>Сетка: треугольников — %1, показано рёбер — %2</translation>
    </message>
</context>
<context>
    <name>DomainHierarchyEditor</name>
    <message>
        <location filename="../src/ui/DomainHierarchyEditor.cpp" line="+75"/>
        <source>Child regions use parent-cell indices, northern row first. Keep one parent cell around every region; siblings cannot overlap.</source>
        <translation>Координаты вложенных областей задаются индексами ячеек родительской сетки, начиная с северной строки. Оставляйте вокруг каждой области по одной ячейке родительской сетки. Области с одним родителем не должны пересекаться.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Region</source>
        <translation>Область</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Parent ROI / ratio</source>
        <translation>Положение / сгущение</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Add child</source>
        <translation>Добавить область</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Remove branch</source>
        <translation>Удалить ветвь</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Region ID</source>
        <translation>Идентификатор области</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Parent</source>
        <translation>Родительская область</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>First row</source>
        <translation>Первая строка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>First column</source>
        <translation>Первый столбец</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Row count in parent</source>
        <translation>Число строк в родительской сетке</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Column count in parent</source>
        <translation>Число столбцов в родительской сетке</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Refinement ratio</source>
        <translation>Коэффициент сгущения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Apply region edits</source>
        <translation>Применить правки области</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Adapt mesh during preparation</source>
        <translation>Адаптировать сетку при подготовке</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Maximum passes</source>
        <translation>Макс. число проходов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum triangles</source>
        <translation>Макс. число треугольников</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coastal elevation band [m]</source>
        <translation>Диапазон прибрежных высот [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Bed-slope threshold</source>
        <translation>Порог уклона дна</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Target edge size [m]</source>
        <translation>Целевая длина ребра [m]</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Zero disables a terrain criterion. Region target sizes follow their refinement ratios. Adaptation prepares the initial mesh; it does not change the mesh during a run.</source>
        <translation>Ноль отключает критерий рельефа. Целевой размер в каждой области определяется коэффициентом сгущения. Адаптация выполняется только при подготовке начальной сетки.</translation>
    </message>
    <message>
        <location line="+46"/>
        <location line="+157"/>
        <source>%1 × %2 cells</source>
        <translation>%1 × %2 ячеек</translation>
    </message>
    <message>
        <location line="-157"/>
        <location line="+157"/>
        <source>Input dimensions not read yet</source>
        <translation>Размеры исходного растра ещё не загружены</translation>
    </message>
    <message>
        <location line="-151"/>
        <source>Apply the edited region before preparing or saving the definition.</source>
        <translation>Примените правки области перед подготовкой или сохранением описания.</translation>
    </message>
    <message>
        <location line="+54"/>
        <source>Select an existing child region.</source>
        <translation>Выберите существующую вложенную область.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Complete the numeric field %1 before saving the hierarchy.</source>
        <translation>Перед сохранением вложенных сеток заполните числовое поле «%1».</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>The root grid cannot be removed.</source>
        <translation>Корневую сетку нельзя удалить.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Region does not exist.</source>
        <translation>Область не найдена.</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Root</source>
        <translation>Корневая сетка</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>r%1 c%2; %3 × %4; ×%5</source>
        <translation>r%1 c%2; %3 × %4; ×%5</translation>
    </message>
    <message>
        <location line="+51"/>
        <source>root</source>
        <translation>Корневая сетка</translation>
    </message>
    <message>
        <location line="+64"/>
        <source>Cannot add a 2 × 2 child here: %1</source>
        <translation>Здесь нельзя добавить область 2 × 2: %1</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Definition valid: %1 child regions. Backend validates the final prepared geometry.</source>
        <translation>Описание корректно. Вложенных областей: %1. Итоговую геометрию проверит модуль подготовки.</translation>
    </message>
</context>
<context>
    <name>DomainMapController</name>
    <message>
        <location filename="../src/ui/DomainMapController.cpp" line="+133"/>
        <source>ROI editing requires the visible source terrain without results or overlays.</source>
        <translation>Для редактирования области на карте оставьте видимым только исходный рельеф. Отключите результаты и наложения.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>ROI editing requires a bounded registered source raster.</source>
        <translation>Для редактирования области нужен исходный растр с заданными границами и привязкой.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Preview and verify the declared source raster. Prepared grids are not editable source geometry.</source>
        <translation>Откройте и проверьте указанный исходный растр. Геометрию можно редактировать только на исходном растре.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>ROI editing requires an explicit supported metric CRS and vertical datum; no reprojection is performed.</source>
        <translation>Для редактирования области укажите поддерживаемую систему координат в метрах и систему высот. Перепроецирование не выполняется.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Source interpretation changed; reload and verify the displayed preview.</source>
        <translation>Параметры интерпретации источника изменились. Загрузите и проверьте растр снова.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Source-cell ROI authoring. Root crop uses source cells; each child uses its parent&apos;s refined cells.</source>
        <translation>Область задаётся по ячейкам. Обрезка корневой сетки идёт по исходным ячейкам, вложенной сетки — по измельчённым ячейкам родительской сетки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The pending ROI belongs to another source context. Restore it or Cancel.</source>
        <translation>Незавершённое выделение относится к другому источнику. Восстановите прежний источник или нажмите «Отмена».</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Resolve the hierarchy edits before changing the region.</source>
        <translation>Примените или отмените изменения иерархии перед выбором другой области.</translation>
    </message>
    <message>
        <location line="+8"/>
        <location line="+65"/>
        <source>The project was closed.</source>
        <translation>Проект закрыт.</translation>
    </message>
    <message>
        <location line="-62"/>
        <source>ROI requires a nonnegative origin and positive cell dimensions.</source>
        <translation>Начальные индексы области должны быть неотрицательными, а размеры в ячейках — положительными.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>The selected child no longer exists; Cancel and select the current region.</source>
        <translation>Выбранная вложенная область больше не существует. Нажмите «Отмена» и выберите существующую область.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Root crop/refinement exceeds the source extent or 1,000,000-cell geometry budget.</source>
        <translation>Обрезка или измельчение корневой сетки выходит за границы источника или превышает предел в 1 000 000 ячеек.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>The selected crop includes NODATA or nonfinite terrain. Correct the ROI; masked cells outside it are allowed.</source>
        <translation>В выбранной области есть ячейки NODATA или неконечные значения рельефа. Скорректируйте область. Вне неё допускаются ячейки, исключённые маской.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>The pending ROI&apos;s original region binding is invalid. Cancel and select it again.</source>
        <translation>Привязка незавершённого выделения к исходной области недействительна. Нажмите «Отмена» и снова выберите область.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Resolve pending model forms before applying the ROI.</source>
        <translation>Перед применением выделения завершите редактирование модели.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Another window changed the domain or source. The ROI is retained; Cancel and retry against the new draft.</source>
        <translation>В другом окне изменён источник или расчётная область. Выделение сохранено. Нажмите «Отмена» и повторите действие с обновлённым черновиком.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Finish or cancel the pending ROI.</source>
        <translation>Завершите или отмените выделение.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>The pending ROI belongs to a changed source or domain; its geometry is retained.</source>
        <translation>Источник или расчётная область изменились. Геометрия незавершённого выделения сохранена.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The pending ROI has a different original region.</source>
        <translation>Незавершённое выделение относится к другой исходной области.</translation>
    </message>
</context>
<context>
    <name>DomainMapTools</name>
    <message>
        <location filename="../src/ui/DomainMapTools.cpp" line="+48"/>
        <source>Domain tools</source>
        <translation>Инструменты расчётной области</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Choose region to edit</source>
        <translation>Выбрать редактируемую область</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Navigate</source>
        <translation>Навигация</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Draw ROI</source>
        <translation>Выделить область</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Move ROI</source>
        <translation>Переместить область</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Resize ROI</source>
        <translation>Изменить размер области</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Finish</source>
        <translation>Завершить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+57"/>
        <source>Root crop</source>
        <translation>Обрезка корневой сетки</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Child: %1</source>
        <translation>Вложенная область: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 (pending)</source>
        <translation>%1 (не завершено)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>ROI edit suspended: restore its source context or Cancel. The cell rectangle is retained.</source>
        <translation>Редактирование области приостановлено. Восстановите прежний источник или нажмите «Отмена». Прямоугольник выделения сохранён.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Finish or cancel the other pending map interaction first.</source>
        <translation>Сначала завершите или отмените другую операцию на карте.</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+3"/>
        <source>Finish or cancel the pending ROI before changing its target.</source>
        <translation>Завершите или отмените выделение перед выбором другой области.</translation>
    </message>
    <message>
        <location line="-1"/>
        <location line="+15"/>
        <source>The source context changed while activating ROI tools. Verify the displayed source again.</source>
        <translation>При включении инструментов выделения изменился источник. Снова проверьте показанный растр.</translation>
    </message>
    <message>
        <location line="-12"/>
        <source>Select the root or an existing hierarchy child.</source>
        <translation>Выберите корневую или существующую вложенную область.</translation>
    </message>
    <message>
        <location line="+9"/>
        <location line="+4"/>
        <source>Finish or cancel the pending ROI first.</source>
        <translation>Сначала завершите или отмените выделение.</translation>
    </message>
    <message>
        <location line="-3"/>
        <source>ROI editing requires the verified displayed source raster.</source>
        <translation>Для редактирования области откройте и проверьте исходный растр.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Drag a cell-aligned rectangle, its interior to move, or a corner to resize. Esc cancels.</source>
        <translation>Выделите прямоугольник по ячейкам. Чтобы переместить его, потяните за внутреннюю часть, чтобы изменить размер — за угол. Esc отменяет операцию.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Choose a ROI editing mode on the verified source.</source>
        <translation>Выберите режим редактирования области на проверенном исходном растре.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>ROI parent registration is invalid.</source>
        <translation>Некорректная привязка родительской сетки выделенной области.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Start the move inside the selected ROI.</source>
        <translation>Начните перетаскивание внутри выделенной области.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>ROI context changed; restore it or Cancel.</source>
        <translation>Параметры источника выделенной области изменились. Восстановите их или нажмите «Отмена».</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>There is no pending ROI.</source>
        <translation>Незавершённых выделений нет.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The pending ROI belongs to another source context. Restore it or Cancel.</source>
        <translation>Незавершённое выделение относится к другому источнику. Восстановите прежний источник или нажмите «Отмена».</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>ROI must contain positive whole parent-grid cells inside its parent.</source>
        <translation>Выделенная область должна состоять из одной или нескольких целых ячеек внутри родительской сетки.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The ROI transaction was not accepted; correct it or Cancel.</source>
        <translation>Изменение области отклонено. Исправьте выделение или нажмите «Отмена».</translation>
    </message>
</context>
<context>
    <name>EngineeringPanel</name>
    <message>
        <location filename="../src/ui/EngineeringPanel.cpp" line="+94"/>
        <source>PASS</source>
        <translation>Пройдено</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>FAIL</source>
        <translation>Не пройдено</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>NEEDS_INPUT</source>
        <translation>Нужны данные</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>NOT_EXECUTED</source>
        <translation>Не выполнено</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>NOT_APPLICABLE</source>
        <translation>Неприменимо</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Prepare declared structural inputs and explicit load combinations; exchange requests with an engineering provider. Imported findings belong to their captured request. RF applicability remains subject to review.</source>
        <translation>Задайте исходные данные конструкции и сочетания нагрузок для передачи исполнителю инженерного расчёта. Импортированные результаты привязаны к сохранённому запросу. Применимость норм RF требует проверки.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Blank properties mean unknown. Zero friction or tie-down capacity is an explicit known zero. No mass, weight or resistance is inferred.</source>
        <translation>Пустое поле означает, что значение неизвестно. Для коэффициента трения и несущей способности анкеров ноль — допустимое заданное значение. Масса, вес и сопротивление автоматически не определяются.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Project asset ID</source>
        <translation>Идентификатор ресурса проекта</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Model ID</source>
        <translation>Идентификатор модели</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Explicit model revision</source>
        <translation>Версия модели</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Declared mass [kg]</source>
        <translation>Заданная масса [kg]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Centre of mass X [m]</source>
        <translation>Центр масс X [m]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Centre of mass Y [m]</source>
        <translation>Центр масс Y [m]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Centre of mass Z [m]</source>
        <translation>Центр масс Z [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Friction coefficient [1]</source>
        <translation>Коэффициент трения [1]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Bearing limit [Pa]</source>
        <translation>Допустимое давление на основание [Pa]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Tie-down capacity [N]</source>
        <translation>Несущая способность анкеров [N]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Support elevation Z [m]</source>
        <translation>Отметка опоры Z [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>One world X Y point per line; review the support footprint explicitly.</source>
        <translation>Одна точка X Y в координатах проекта на строку. Проверьте контур опоры.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Support footprint [m]</source>
        <translation>Контур опоры [m]</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Property</source>
        <translation>Свойство</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Captured RF reference ID (optional)</source>
        <translation>ID сохранённой ссылки на нормы RF (необязательно)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Declared basis / source note</source>
        <translation>Обоснование или источник</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Copy building outline/base</source>
        <translation>Скопировать контур и отметку здания</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Load current model</source>
        <translation>Загрузить текущую модель</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Import structural model…</source>
        <translation>Импортировать модель конструкции…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Apply structural model</source>
        <translation>Применить модель конструкции</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Structural inputs</source>
        <translation>Данные конструкции</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Open recorded run package…</source>
        <translation>Открыть сохранённый пакет результатов…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Recorded run package</source>
        <translation>Сохранённый пакет результатов расчёта</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Recorded case binding ID</source>
        <translation>ID привязки варианта расчёта</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Captured RF design case</source>
        <translation>Сохранённый расчётный случай RF</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Declared action ID</source>
        <translation>ID заданного воздействия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Load-selection basis</source>
        <translation>Обоснование выбора нагрузки</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Bind / replace recorded case</source>
        <translation>Привязать или заменить вариант расчёта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Add explicit static action</source>
        <translation>Добавить статическое воздействие</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove selected case</source>
        <translation>Удалить выбранный вариант</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+7"/>
        <source>Case ID</source>
        <translation>ID варианта</translation>
    </message>
    <message>
        <location line="-7"/>
        <source>RF case ID</source>
        <translation>ID случая RF</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Action ID</source>
        <translation>ID воздействия</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Basis</source>
        <translation>Основание</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Kind</source>
        <translation>Вид</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Source</source>
        <translation>Источник данных</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Reference X [m]</source>
        <translation>Точка приведения X [m]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Reference Y [m]</source>
        <translation>Точка приведения Y [m]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Reference Z [m]</source>
        <translation>Точка приведения Z [m]</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Static actions are whole declared vectors on the building, in the displayed world frame. Enter all six components and the exact reference point. No self-weight or moment transfer is calculated.</source>
        <translation>Введите вектор статического воздействия на здание в указанной системе координат. Укажите все шесть компонент и точку приведения. Собственный вес и перенос момента автоматически не рассчитываются.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Recorded and static actions</source>
        <translation>Расчётные и статические воздействия</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Each combination needs exactly one recorded history. Every term requires an explicit coefficient and purpose. Clauses and ID lists use semicolons; no coefficient or method is supplied implicitly.</source>
        <translation>Каждое сочетание должно содержать один временной ряд нагрузок из расчёта. Укажите коэффициент и назначение каждого слагаемого. Разделяйте списки пунктов и идентификаторов точкой с запятой. Коэффициент и метод нужно указать явно.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Combination ID</source>
        <translation>ID сочетания</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Name</source>
        <translation>Название</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Coefficient</source>
        <translation>Коэффициент</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Purpose</source>
        <translation>Назначение</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+5"/>
        <source>RF reference ID</source>
        <translation>ID ссылки на нормы RF</translation>
    </message>
    <message>
        <location line="-5"/>
        <location line="+5"/>
        <source>Clauses</source>
        <translation>Пункты норм</translation>
    </message>
    <message>
        <location line="-2"/>
        <source>Add combination term</source>
        <translation>Добавить слагаемое</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove term</source>
        <translation>Удалить слагаемое</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Check ID</source>
        <translation>ID проверки</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Combination IDs</source>
        <translation>ID сочетаний</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Method ID</source>
        <translation>ID метода</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Method version</source>
        <translation>Версия метода</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Basis kind</source>
        <translation>Вид основания</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Applicability</source>
        <translation>Применимость</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Required properties</source>
        <translation>Обязательные свойства</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Justification</source>
        <translation>Обоснование</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Choose captured RF clauses, a declared engineering criterion or an artificial contract test. Exclusion needs an explicit justification. Required property IDs: mass_kg, centre_of_mass_xyz_m, friction_coefficient, bearing_limit_pa, tie_down_capacity_n. Capturing an RF reference does not establish compliance.</source>
        <translation>Выберите сохранённые пункты норм RF, заданный инженерный критерий или искусственный тест формата обмена. Исключение проверки требует обоснования. ID обязательных свойств: mass_kg, centre_of_mass_xyz_m, friction_coefficient, bearing_limit_pa, tie_down_capacity_n. Наличие ссылки на нормы RF не подтверждает соответствие.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Add requested check</source>
        <translation>Добавить проверку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove check</source>
        <translation>Удалить проверку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Combinations and checks</source>
        <translation>Сочетания и проверки</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Export new request…</source>
        <translation>Экспортировать новый запрос…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Open exact request…</source>
        <translation>Открыть сохранённый запрос…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Exact request package</source>
        <translation>Пакет сохранённого запроса</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Import response…</source>
        <translation>Импортировать ответ…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Response package</source>
        <translation>Пакет ответа</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Object</source>
        <translation>Объект</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Combination</source>
        <translation>Сочетание</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Check</source>
        <translation>Проверка</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Status</source>
        <translation>Состояние</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Demand</source>
        <translation>Расчётное воздействие</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Resistance</source>
        <translation>Несущая способность</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Reported utilization</source>
        <translation>Коэффициент использования</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Governing sample</source>
        <translation>Определяющий отсчёт</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Missing inputs</source>
        <translation>Недостающие данные</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Reason / limitations</source>
        <translation>Причина и ограничения</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Evidence IDs</source>
        <translation>ID подтверждающих данных</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Results are read-only provider declarations bound to the exact request. Completeness and failures are independent. This view does not establish execution by a DLL or overall RF compliance.</source>
        <translation>Результаты исполнителя относятся к конкретному запросу и доступны только для чтения. Полнота ответа и наличие ошибок оцениваются отдельно. По этим данным нельзя подтвердить выполнение проверок в DLL или соответствие всем нормам RF.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Request and response</source>
        <translation>Запрос и ответ</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Apply all pending views</source>
        <translation>Применить все правки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Discard local engineering edits</source>
        <translation>Отменить местные правки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Detach engineering plan…</source>
        <translation>Отвязать план проверок…</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Detach selected building&apos;s engineering plan</source>
        <translation>Отвязать план проверок выбранного здания</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cancel operation</source>
        <translation>Отменить операцию</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Apply/discard local edits and finish/cancel the active operation before changing projects.</source>
        <translation>Перед сменой проекта примените или отмените местные правки и завершите или отмените текущую операцию.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>%1: %2 / %3 bytes</source>
        <translation>%1: %2 из %3 байт</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Accepted project data changed. Local form text is retained and will be merged/checked before Apply.</source>
        <translation>Данные проекта изменились. Введённый текст сохранён. При применении правок данные будут объединены и проверены.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Editor generation is exhausted. Reopen the view before editing.</source>
        <translation>Редактор достиг предела числа изменений. Откройте его заново.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Local engineering edits are pending. Apply the structural/source operation or settle all pending views.</source>
        <translation>Есть неприменённые правки. Примените изменения модели конструкции или источника нагрузок либо завершите редактирование во всех формах.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Building %1; %2 vertices; CRS %3; datum %4. World XYZ, Z up; force N, moment N*m. Geometry is bound from the merged project on Apply.</source>
        <translation>Здание %1. Вершин: %2. Система координат: %3. Система высот: %4. Оси XYZ, Z вверх. Сила — N, момент — N*m. При применении используется геометрия из объединённых данных проекта.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Add/select a building in the shared building catalogue first.</source>
        <translation>Добавьте или выберите здание в общем каталоге зданий.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Select an RF design case</source>
        <translation>Выберите расчётный случай RF</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Asset %1; model %2 revision %3; SHA %4; %5 bytes.</source>
        <translation>Ресурс %1. Модель %2, версия %3. SHA %4. Размер: %5 байт.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>No structural asset. Create a declared model or import a matching model.</source>
        <translation>Ресурс конструкции отсутствует. Создайте модель или импортируйте подходящую.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Run %1; object %2; %3 exact samples; SHA %4</source>
        <translation>Расчёт %1, объект %2. Точных отсчётов: %3. SHA %4</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+185"/>
        <source>Declared static resultant</source>
        <translation>Заданная равнодействующая статической нагрузки</translation>
    </message>
    <message>
        <location line="-184"/>
        <source>recorded</source>
        <translation>из расчёта</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Create/import the building&apos;s structural model before editing its plan.</source>
        <translation>Перед редактированием плана проверок создайте или импортируйте модель конструкции здания.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Engineering tables exceed the authoring bounds.</source>
        <translation>Превышено допустимое число строк в инженерных таблицах.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Recorded source identity is missing; bind an admitted result again.</source>
        <translation>Не указан идентификатор источника нагрузок. Повторно привяжите проверенный пакет результатов.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Unknown action kind; choose a declared static action or bind an admitted recorded source.</source>
        <translation>Неизвестный вид воздействия. Задайте статическое воздействие или привяжите проверенный источник нагрузок.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Selected building was removed.</source>
        <translation>Выбранное здание удалено.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Static component</source>
        <translation>Компонента статической нагрузки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Static reference</source>
        <translation>Координата точки приведения</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Combination coefficient</source>
        <translation>Коэффициент слагаемого</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Rows of one combination must have the same explicit name.</source>
        <translation>Во всех строках одного сочетания укажите одинаковое название.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Apply or discard the pending structural model / recorded-source form before settling the project.</source>
        <translation>Перед сохранением правок проекта примените или отмените изменения модели конструкции или источника нагрузок.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The selected engineering plan is no longer in the captured model.</source>
        <translation>Выбранного плана проверок больше нет в сохранённой модели.</translation>
    </message>
    <message>
        <location line="+9"/>
        <location line="+67"/>
        <source>Editor generation is exhausted. Reopen the view.</source>
        <translation>Редактор достиг предела числа изменений. Откройте его заново.</translation>
    </message>
    <message>
        <location line="-63"/>
        <source>The shared authoring coordinator is unavailable, busy or retiring.</source>
        <translation>Общий координатор правок занят, завершает работу или недоступен.</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+5"/>
        <source>All pending views committed as one project operation.</source>
        <translation>Все правки применены одной операцией.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Finish/cancel the active operation before detaching a plan, or reopen an exhausted editor.</source>
        <translation>Перед отвязкой плана завершите или отмените текущую операцию. Если редактор достиг предела числа изменений, откройте его заново.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Apply/discard the structural or recorded-source form before detaching its plan. Its text is retained.</source>
        <translation>Перед отвязкой плана примените или отмените правки в форме модели конструкции или источника нагрузок. Введённый текст сохранён.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Select an existing engineering plan.</source>
        <translation>Выберите существующий план проверок.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Select an existing engineering plan and review the detachment preview.</source>
        <translation>Выберите существующий план проверок и просмотрите последствия отвязки.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Project state does not admit a detachment preview.</source>
        <translation>Текущее состояние проекта не позволяет показать последствия отвязки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>• %1: run %2; snapshot SHA %3</source>
        <translation>• %1: расчёт %2, SHA снимка %3</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Detach engineering plan for building %1?

Remove %2 case bindings, %3 combinations and %4 requested checks from this building.
Recorded associations:
%5

Retain the structural asset catalogue (asset %6) and immutable run packages. This command changes project references only; Undo restores the associations.

Unapplied rows for this plan are discarded on success. Other valid pending views are committed in the same Undo operation.</source>
        <translation>Отвязать план проверок здания %1?

Будут удалены привязки вариантов расчёта (%2), сочетания (%3) и проверки (%4).
Существующие привязки:
%5

Каталог моделей конструкций (ресурс %6) и неизменяемые пакеты результатов расчётов сохранятся. Изменятся только ссылки в проекте. Отменой действия можно восстановить привязки.

После отвязки неприменённые строки плана будут удалены. Допустимые правки в других формах будут применены той же операцией.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>None</source>
        <translation>Нет</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The engineering view was closed during confirmation.</source>
        <translation>Инженерная панель была закрыта во время подтверждения.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Detachment cancelled; the project and local form are unchanged.</source>
        <translation>Отвязка отменена. Проект и форма не изменились.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Project or pending views changed while the preview was open. Review the current plan again.</source>
        <translation>Пока окно просмотра было открыто, изменился проект или правки в формах. Проверьте текущий план ещё раз.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>An operation started or retirement began while the preview was open. Review the plan again after the operation completes.</source>
        <translation>Пока окно просмотра было открыто, началась операция или завершение работы. Повторите просмотр плана после окончания операции.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Accepted Project data changed while the preview was open. Review the current plan again.</source>
        <translation>Пока окно просмотра было открыто, изменились данные проекта. Проверьте текущий план ещё раз.</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+2"/>
        <source>The selected plan changed while its preview was open. Review the current plan again.</source>
        <translation>Выбранный план изменился во время просмотра. Проверьте текущий план ещё раз.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cancel and wait for the current operation before discarding its form.</source>
        <translation>Перед отменой правок остановите текущую операцию и дождитесь её завершения.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Local engineering edits discarded.</source>
        <translation>Правки в инженерной панели отменены.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Apply/discard local edits and finish/cancel the operation before selecting another building.</source>
        <translation>Перед выбором другого здания примените или отмените местные правки и завершите или отмените текущую операцию.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Building is not in the accepted project catalogue.</source>
        <translation>Здания нет в каталоге проекта.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Select a building first.</source>
        <translation>Сначала выберите здание.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Mass</source>
        <translation>Масса</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Friction</source>
        <translation>Трение</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Bearing limit</source>
        <translation>Допустимое давление на основание</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Tie-down capacity</source>
        <translation>Несущая способность анкеров</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>All centre-of-mass coordinates</source>
        <translation>Все координаты центра масс</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Support elevation</source>
        <translation>Отметка опоры</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Support footprint text exceeds its authoring bound.</source>
        <translation>Превышена допустимая длина описания контура опоры.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Support X</source>
        <translation>Координата опоры X</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Support Y</source>
        <translation>Координата опоры Y</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>No engineering controller is attached.</source>
        <translation>Контроллер инженерных операций не подключён.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Structural model JSON</source>
        <translation>Модель конструкции в формате JSON</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Structural JSON (*.json)</source>
        <translation>Модели конструкций (*.json)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Apply/discard local edits before reading the current model.</source>
        <translation>Перед загрузкой текущей модели примените или отмените местные правки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Select a building with a structural asset.</source>
        <translation>Выберите здание с моделью конструкции.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Load-selection basis exceeds4096 characters.</source>
        <translation>Длина обоснования выбора нагрузки превышает 4096 символов.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>A building plan supports at most16 cases.</source>
        <translation>Для здания можно задать не более 16 вариантов расчёта.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Combination term limit reached.</source>
        <translation>Достигнут предел числа слагаемых.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Requested-check limit reached.</source>
        <translation>Достигнут предел числа проверок.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>New request directory (must not exist)</source>
        <translation>Выберите папку для нового запроса (её ещё не должно быть)</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Recorded run %1; manifest SHA %2; %3 objects; CRS %4; datum %5. Bind by exact object identity; current geometry does not replace recorded geometry.</source>
        <translation>Сохранённый расчёт %1. SHA манифеста: %2. Объектов: %3. Система координат: %4. Система высот: %5. Привязка выполняется по точному идентификатору объекта. Для нагрузок используется сохранённая геометрия.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 completed. Draft edits use the shared project Undo/Redo; request/response views remain read-only captured assessments.</source>
        <translation>Операция %1 завершена. Правки черновика можно отменять и повторять средствами проекта. Сохранённые запросы и ответы доступны только для чтения.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>No captured request. Export this building or open an exact saved request package.</source>
        <translation>Сохранённого запроса нет. Экспортируйте запрос для этого здания или откройте пакет сохранённого запроса.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>No response admitted.</source>
        <translation>Ответ не принят.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Request %1; exact manifest SHA %2; captured object %3; CRS %4; datum %5; directory %6. Later project edits do not retarget this request.</source>
        <translation>Запрос %1. SHA манифеста: %2. Сохранённый объект: %3. Система координат: %4. Система высот: %5. Папка: %6. Последующие правки проекта не меняют привязку запроса.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>No response admitted. Requested checks have not been executed by this UI.</source>
        <translation>Ответ не принят. Приложение не выполняло запрошенные проверки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>complete</source>
        <translation>полный</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>partial</source>
        <translation>частичный</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Declared provider %1 version %2; row coverage %3. Complete: %4; failures: %5; PASS %6, FAIL %7, NEEDS_INPUT %8, NOT_EXECUTED %9, NOT_APPLICABLE %10. No overall RF compliance conclusion.</source>
        <translation>Исполнитель %1, версия %2. Охват ответа: %3. Ответ полон: %4. Есть ошибки: %5. Пройдено (PASS): %6, не пройдено (FAIL): %7, нужны данные (NEEDS_INPUT): %8, не выполнено (NOT_EXECUTED): %9, неприменимо (NOT_APPLICABLE): %10. Общий вывод о соответствии нормам RF не сделан.</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+0"/>
        <source>yes</source>
        <translation>да</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+0"/>
        <source>no</source>
        <translation>нет</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>%1; index %2; step %3; t=%4 s</source>
        <translation>%1. Индекс %2, шаг %3, t=%4 s</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>No response row supplied; assessment remains incomplete.</source>
        <translation>Строка в ответе отсутствует. Оценка остаётся неполной.</translation>
    </message>
</context>
<context>
    <name>EngineeringWorkflowController</name>
    <message>
        <location filename="../src/ui/EngineeringWorkflowController.cpp" line="+63"/>
        <source>Authoring coordinator disappeared before actual worker completion. Retirement remains blocked.</source>
        <translation>Координатор правок стал недоступен до завершения фоновой операции. Завершение работы пока невозможно.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Engineering controller requires an owner-thread authoring coordinator.</source>
        <translation>Контроллеру инженерных операций требуется координатор правок в потоке владельца.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Engineering retirement token belongs to another Project.</source>
        <translation>Маркер завершения инженерных операций относится к другому проекту.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Engineering retirement registration belongs to another coordinator.</source>
        <translation>Инженерная операция зарегистрирована у другого координатора завершения.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Engineering action requires its live Project owner thread.</source>
        <translation>Инженерную операцию нужно запускать в действующем потоке владельца проекта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Engineering admission is closed by application retirement.</source>
        <translation>Приложение завершает работу. Новые инженерные операции недоступны.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Engineering operation serial is exhausted.</source>
        <translation>Достигнут предел счётчика инженерных операций.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Wait for the current authoring/engineering operation or cancel it first.</source>
        <translation>Дождитесь завершения текущей операции или отмените её.</translation>
    </message>
    <message>
        <location line="+29"/>
        <source>Engineering pure-task quiescence was not proved; retirement remains blocked.</source>
        <translation>Завершение инженерной задачи не подтверждено. Приложение пока не может завершить работу.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Engineering worker failed without publishing a result.</source>
        <translation>Инженерная операция завершилась ошибкой. Результат не получен.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Source transforms must execute on a worker.</source>
        <translation>Преобразование исходных данных должно выполняться в рабочем потоке.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Engineering source transform failed.</source>
        <translation>Не удалось обработать исходные данные для инженерной операции.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Pending views could not settle.</source>
        <translation>Не удалось применить правки в открытых представлениях.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Engineering operation cancelled; no authoring result was published.</source>
        <translation>Инженерная операция отменена. Изменения не применены.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Engineering operation failed; local edits are retained.</source>
        <translation>Инженерная операция не выполнена. Местные правки сохранены.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source> Captured request was written to %1; newer project edits were not replaced.</source>
        <translation> Запрос записан в %1. Более поздние правки проекта сохранены.</translation>
    </message>
    <message>
        <location line="+17"/>
        <location line="+25"/>
        <source>Selected building was removed.</source>
        <translation>Выбранное здание было удалено.</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Open an admitted recorded building-load package first.</source>
        <translation>Сначала откройте проверенный пакет нагрузок на здания.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Create/import the building&apos;s structural model first.</source>
        <translation>Сначала создайте или импортируйте конструктивную модель здания.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Selected building has no engineering plan.</source>
        <translation>У выбранного здания нет плана инженерного расчёта.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Choose a building with an engineering plan.</source>
        <translation>Выберите здание с планом инженерного расчёта.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The selected structural model is missing.</source>
        <translation>Выбранная конструктивная модель отсутствует.</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>Export or open the exact immutable request package before importing its response.</source>
        <translation>Перед импортом ответа экспортируйте или откройте исходный неизменённый пакет запроса.</translation>
    </message>
</context>
<context>
    <name>GaugeChart</name>
    <message>
        <location filename="../src/ui/GaugePanel.cpp" line="+52"/>
        <source>Select gauge traces to plot eta(t).</source>
        <translation>Выберите ряды мареографов для графика eta(t).</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Physical time [s]</source>
        <translation>Время [s]</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Water level eta [m]</source>
        <translation>Уровень воды eta [m]</translation>
    </message>
</context>
<context>
    <name>GaugePanel</name>
    <message>
        <location line="+28"/>
        <source>Observation coordinates use the registered input grid CRS.</source>
        <translation>Координаты точек наблюдения указаны в системе координат исходной сетки.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Add point</source>
        <translation>Добавить точку</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Place on map</source>
        <translation>Указать на карте</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Remove</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Import points…</source>
        <translation>Импорт точек…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export points…</source>
        <translation>Экспорт точек…</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>ID</source>
        <translation>ID</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>X</source>
        <translation>X</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Y</source>
        <translation>Y</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Observe every solver steps:</source>
        <translation>Запись через заданное число шагов:</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+220"/>
        <source>No point-gauge series loaded.</source>
        <translation>Ряды мареографов не загружены.</translation>
    </message>
    <message>
        <location line="-209"/>
        <source>Export selected traces as CSV…</source>
        <translation>Экспорт выбранных рядов в CSV…</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Import observation points</source>
        <translation>Импорт точек наблюдения</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+10"/>
        <location line="+25"/>
        <source>CSV (*.csv)</source>
        <translation>CSV (*.csv)</translation>
    </message>
    <message>
        <location line="-25"/>
        <source>Export observation points</source>
        <translation>Экспорт точек наблюдения</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Observation interval must be a positive whole number of solver steps.</source>
        <translation>Интервал наблюдения задаётся целым положительным числом шагов расчёта.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Export gauge traces</source>
        <translation>Экспорт рядов мареографов</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Gauge package source lifetime is unavailable.</source>
        <translation>Источник данных мареографов недоступен.</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+32"/>
        <source>Gauge series unavailable: %1</source>
        <translation>Ряды мареографов недоступны: %1</translation>
    </message>
    <message>
        <location line="-24"/>
        <source>Loading point-gauge series for run %1…</source>
        <translation>Загрузка рядов мареографов для расчёта %1…</translation>
    </message>
    <message>
        <location line="+93"/>
        <source>Coordinate must be a finite number.</source>
        <translation>Координата должна быть конечным числом.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Run %1 | %2 | time [s], eta [m] | CRS: %3 | datum: %4</source>
        <translation>Расчёт %1 | %2 | время [s], eta [m] | СК: %3 | высотная основа: %4</translation>
    </message>
</context>
<context>
    <name>GeometryPreview</name>
    <message>
        <location filename="../src/ui/ScenarioEditor.cpp" line="+58"/>
        <source>Grid geometry preview</source>
        <translation>Предпросмотр геометрии сетки</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>FV patch</source>
        <translation>Участок FV</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>X / easting -&gt;</source>
        <translation>X / восток →</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>North / Y</source>
        <translation>Север / Y</translation>
    </message>
</context>
<context>
    <name>GradientEditor</name>
    <message>
        <location filename="../src/ui/GradientEditor.cpp" line="+18"/>
        <source>Legend. Double-click to open the palette window.</source>
        <translation>Легенда. Откройте палитру двойным щелчком.</translation>
    </message>
    <message>
        <location line="+130"/>
        <source>Palette...</source>
        <translation>Палитра...</translation>
    </message>
</context>
<context>
    <name>GridScene</name>
    <message>
        <location filename="../src/ui/GridScene.cpp" line="+900"/>
        <source>© OpenStreetMap contributors</source>
        <translation>© OpenStreetMap contributors</translation>
    </message>
    <message>
        <location line="+123"/>
        <source>Computed hierarchy: %1 level outlines. Field shown as %2.</source>
        <translation>Иерархия расчётных сеток: контуров уровней — %1. Отображение поля: %2.</translation>
    </message>
    <message>
        <location line="-2"/>
        <source>Unstructured mesh: %1 triangles. Field shown as %2.</source>
        <translation>Неструктурированная сетка: %1 треугольников. Отображаемое поле: %2.</translation>
    </message>
    <message>
        <location line="+735"/>
        <source>%1 on the unstructured mesh</source>
        <translation>%1 на неструктурированной сетке</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Unstructured mesh: %1 triangles</source>
        <translation>Неструктурированная сетка: %1 треугольников</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Line %1: columns %2–%3, %4</source>
        <translation>Строка %1: столбцы %2–%3, %4</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>discontinuous Galerkin (P2)</source>
        <translation>разрывный метод Галёркина (P2)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>MacCormack</source>
        <translation>Мак-Кормак</translation>
    </message>
</context>
<context>
    <name>GridViewerWidget</name>
    <message>
        <location filename="../src/ui/GridViewerWidget.cpp" line="+268"/>
        <location line="+1281"/>
        <source>No result selected</source>
        <translation>Результат не выбран</translation>
    </message>
    <message>
        <location line="-1279"/>
        <source>Building map: load registered terrain and declare its source CRS/datum.</source>
        <translation>Чтобы работать со зданиями на карте, загрузите привязанный рельеф и укажите исходную систему координат (CRS) и датум.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Finish or cancel the pending building geometry before changing map tools.</source>
        <translation>Завершите или отмените редактирование контура здания перед сменой инструмента.</translation>
    </message>
    <message>
        <location line="+166"/>
        <source>Zoom in</source>
        <translation>Увеличить масштаб</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Zoom out</source>
        <translation>Уменьшить масштаб</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Zoom to rectangle</source>
        <translation>Приблизить выбранный прямоугольник</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Fit whole grid</source>
        <translation>Показать всю расчётную сетку</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Fit</source>
        <translation>Вписать</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Coastal maximum heights in a polygon</source>
        <translation>Максимальные высоты волн у берега в полигоне</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Measure distance</source>
        <translation>Измерить расстояние</translation>
    </message>
    <message>
        <location line="+227"/>
        <source>Distance in kilometres requires a grid with a supported coordinate reference.</source>
        <translation>Для измерения в километрах нужна сетка с поддерживаемой системой координат.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Distance: %L1 km</source>
        <translation>Расстояние — %L1 км</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Choose at least three vertices that enclose an area.</source>
        <translation>Укажите хотя бы три вершины, образующие область.</translation>
    </message>
    <message>
        <location line="+132"/>
        <source>Load a calculation grid before picking map points.</source>
        <translation>Загрузите расчётную сетку, чтобы выбирать точки на карте.</translation>
    </message>
    <message>
        <location line="-370"/>
        <location line="+584"/>
        <source>Computational mesh / grid</source>
        <translation>Расчётная сетка</translation>
    </message>
    <message>
        <location line="-640"/>
        <source>Cursor</source>
        <translation>Курсор</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Info cursor</source>
        <translation>Инфо-курсор</translation>
    </message>
    <message>
        <location line="+41"/>
        <source>Marigram</source>
        <translation>Мареограмма</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Show the computed triangular mesh or nested grid outlines</source>
        <translation>Показать треугольную сетку или контуры вложенных расчётных сеток</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Finish</source>
        <translation>Завершить</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Enter, or double-click on the map</source>
        <translation>Enter или двойной щелчок по карте</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+1543"/>
        <location line="+6"/>
        <location line="+6"/>
        <source>Remove</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="-1555"/>
        <source>Delete</source>
        <translation>Delete</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Esc, or right-click on the map</source>
        <translation>Esc или щелчок правой кнопкой мыши по карте</translation>
    </message>
    <message>
        <location line="+136"/>
        <source>Plot water level over time at a map point.</source>
        <translation>Построить график уровня воды в точке карты.</translation>
    </message>
    <message>
        <location line="+94"/>
        <source>start</source>
        <translation>начало</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>end, %1</source>
        <translation>конец, %1</translation>
    </message>
    <message>
        <location line="+153"/>
        <source>Drag a rectangle to zoom in. Esc returns to the cursor.</source>
        <translation>Обведите прямоугольник, чтобы приблизить. Esc возвращает курсор.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Click polygon vertices. Enter or double-click finishes, Backspace removes a vertex. Shift-drag draws a rectangle.</source>
        <translation>Укажите вершины полигона. Enter или двойной щелчок завершает ввод, Backspace удаляет вершину. Перетаскивание с Shift рисует прямоугольник.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Click points along the route. Enter or double-click finishes, Backspace removes a point.</source>
        <translation>Укажите точки маршрута. Enter или двойной щелчок завершает измерение, Backspace удаляет точку.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Click a cell for its marigram. Shift+click adds a point. Esc cancels reading and returns to the cursor.</source>
        <translation>Щёлкните по ячейке, чтобы построить мареограмму. Shift+щелчок добавляет точку. Esc прерывает чтение и возвращает курсор.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Region editing needs the verified source terrain on the map (see Data Sources).</source>
        <translation>Для редактирования области на карте нужен проверенный исходный рельеф (см. «Источники данных»).</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Esc cancels the tool.</source>
        <translation>Esc отменяет действие инструмента.</translation>
    </message>
    <message>
        <location line="+79"/>
        <source>Layers</source>
        <translation>Слои</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Document Layers</source>
        <translation>Слои проекта</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Bathymetry Controls</source>
        <translation>Настройки батиметрии</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Results</source>
        <translation>Результаты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Parameters</source>
        <translation>Параметры</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Map overlays</source>
        <translation>Объекты на карте</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Computed triangular mesh or nested grid outlines. Double-click to change the colour.</source>
        <translation>Треугольная сетка или контуры вложенных расчётных сеток. Двойной щелчок меняет цвет.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Shoreline</source>
        <translation>Береговая линия</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Water / land boundary of the open terrain</source>
        <translation>Граница воды и суши по загруженному рельефу</translation>
    </message>
    <message>
        <location line="+73"/>
        <location line="+55"/>
        <source>Isolines</source>
        <translation>Изолинии</translation>
    </message>
    <message>
        <location line="-51"/>
        <location line="+55"/>
        <source>Double-click to change color</source>
        <translation>Двойной щелчок меняет цвет</translation>
    </message>
    <message>
        <location line="-52"/>
        <location line="+55"/>
        <source>Auto 10 levels [dbl-click]</source>
        <translation>10 уровней автоматически [двойной щелчок]</translation>
    </message>
    <message>
        <location line="-35"/>
        <source>Bathymetry cleared</source>
        <translation>Батиметрия удалена с карты</translation>
    </message>
    <message>
        <location line="+103"/>
        <source>Select a result layer.</source>
        <translation>Выберите слой результатов.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The selected frame is not available in this field&apos;s indexed series.</source>
        <translation>Выбранный кадр отсутствует в списке кадров поля результата.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The result package must finish loading before selecting its frames.</source>
        <translation>Дождитесь загрузки пакета результатов, чтобы выбрать кадр.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Cannot open result file &apos;%1&apos;: expected a readable, rectangular matrix of finite numbers.</source>
        <translation>Не удалось открыть файл результатов «%1». Требуется читаемая прямоугольная матрица конечных чисел.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The standalone result frame is unavailable: %1</source>
        <translation>Отдельный кадр результата недоступен: %1</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+16"/>
        <source>unknown</source>
        <translation>неизвестно</translation>
    </message>
    <message>
        <location line="-13"/>
        <source>Standalone preview: %1 | units unknown | physical time unavailable</source>
        <translation>Отдельный просмотр: %1 | единицы измерения и физическое время неизвестны</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>This preview is not saved in the project. Select a document result layer to return to its map.</source>
        <translation>Этот просмотр не сохраняется в проекте. Выберите слой результатов проекта, чтобы вернуться к его карте.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Standalone preview</source>
        <translation>Отдельный просмотр</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Standalone preview: %1</source>
        <translation>Отдельный просмотр: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Loaded standalone preview (%1x%2)</source>
        <translation>Отдельный кадр загружен (%1x%2)</translation>
    </message>
    <message>
        <location line="+71"/>
        <source>%1%2 s</source>
        <translation>%1%2 s</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>segment maximum accumulated through </source>
        <translation>максимум за сегмент к </translation>
    </message>
    <message>
        <location line="+1"/>
        <source>accumulated through </source>
        <translation>накоплено к </translation>
    </message>
    <message>
        <location line="+1"/>
        <source>evidence through </source>
        <translation>данные до </translation>
    </message>
    <message>
        <location line="+0"/>
        <source>t = </source>
        <translation>t = </translation>
    </message>
    <message>
        <location line="+2"/>
        <source>physical time unavailable</source>
        <translation>физическое время неизвестно</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 | %2 [%3] | %4</source>
        <translation>%1 | %2 [%3] | %4</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Maximum water level</source>
        <translation>Максимальный уровень воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Water level</source>
        <translation>Уровень воды</translation>
    </message>
    <message>
        <location line="+3"/>
        <source> | Values apply only where land and inundation-extent masks are 1; zero outside is not an observed value</source>
        <translation> | Значения действительны, только если маски суши и области затопления равны 1. Вне этой области ноль не получен при наблюдении.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> | Arrival is the first observed wet time (upper bound)</source>
        <translation> | Время прихода — первая отметка, при которой зарегистрировано затопление (верхняя граница).</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> | Duration uses right-endpoint wet intervals</source>
        <translation> | В длительность входят интервалы, в конце которых зарегистрировано затопление.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> | 1 marks output without scientific qualification</source>
        <translation> | 1 отмечает результат без подтверждённой научной достоверности</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Selected: %1</source>
        <translation>Выбрано: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Legend, cursor probe and analysis use this selected layer. Other visible layers may be composited on the map.</source>
        <translation>Легенда, значения под курсором и анализ относятся к выбранному слою. На карте могут быть видны и другие слои.</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Loading %1 / %2</source>
        <translation>Загрузка %1 / %2</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Reading the selected frame; cancellation is available in the status bar.</source>
        <translation>Читается выбранный кадр. Отменить загрузку можно в строке состояния.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>No visible result selected</source>
        <translation>Выберите результат</translation>
    </message>
    <message>
        <location line="+36"/>
        <source>opacity=%1 palette=%2 blend=%3
%4</source>
        <translation>непрозрачность=%1, палитра=%2, наложение=%3
%4</translation>
    </message>
    <message>
        <location line="+310"/>
        <source>Sources</source>
        <translation>Очаги</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Computation Mask</source>
        <translation>Маска расчёта</translation>
    </message>
    <message>
        <location line="+59"/>
        <source>Bath Isoline Color</source>
        <translation>Цвет изолиний батиметрии</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Result Isoline Color</source>
        <translation>Цвет изолиний результата</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Subgrid Line Color</source>
        <translation>Цвет линий подсетки</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Set Opacity...</source>
        <translation>Задать непрозрачность...</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Layer Opacity</source>
        <translation>Непрозрачность слоя</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Opacity (0..1):</source>
        <translation>Непрозрачность (0..1):</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+641"/>
        <source>Palette</source>
        <translation>Палитра</translation>
    </message>
    <message>
        <location line="-640"/>
        <source>Palette window...</source>
        <translation>Окно палитры...</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Set Palette Range...</source>
        <translation>Задать диапазон палитры...</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+8"/>
        <source>Palette Range</source>
        <translation>Диапазон палитры</translation>
    </message>
    <message>
        <location line="-8"/>
        <source>Minimum:</source>
        <translation>Минимум:</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Maximum:</source>
        <translation>Максимум:</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Invalid Palette Range</source>
        <translation>Неверный диапазон палитры</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum must be greater than minimum.</source>
        <translation>Максимум должен быть больше минимума.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Use Automatic Palette Range</source>
        <translation>Определять диапазон палитры автоматически</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Blend Mode</source>
        <translation>Режим наложения</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Remove Computational Mesh</source>
        <translation>Удалить расчётную сетку</translation>
    </message>
    <message>
        <location line="+622"/>
        <source>Subdomain boundaries</source>
        <translation>Границы подобластей</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Unstructured mesh</source>
        <translation>Неструктурированная сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Structured grid (zoom in)</source>
        <translation>Структурированная сетка (при увеличении)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Field on the unstructured mesh</source>
        <translation>Поле на неструктурированной сетке</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Open Computational Mesh</source>
        <translation>Открыть расчётную сетку</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Computational mesh (*.json);;All Files (*)</source>
        <translation>Расчётная сетка (*.json);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="-630"/>
        <location line="+637"/>
        <location line="+5"/>
        <location line="+4"/>
        <source>Computational mesh</source>
        <translation>Расчётная сетка</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>The computational mesh uses a %1 x %2 grid. The open bathymetry uses a %3 x %4 grid.</source>
        <translation>Размер расчётной сетки %1 × %2, размер открытой батиметрии %3 × %4.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The computational mesh uses a different georeference (xllcorner %1, yllcorner %2, cellsize %3) than the open bathymetry.</source>
        <translation>Геопривязка расчётной сетки (xllcorner %1, yllcorner %2, cellsize %3) отличается от геопривязки открытой батиметрии.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>%1
Right-click to remove the computational mesh.</source>
        <translation>%1
Чтобы удалить расчётную сетку, откройте контекстное меню.</translation>
    </message>
    <message>
        <location line="-522"/>
        <source>Results cleared</source>
        <translation>Результаты удалены с карты</translation>
    </message>
    <message>
        <location line="+49"/>
        <source>(%1, %2)</source>
        <translation>(%1, %2)</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>  D: %1 m</source>
        <translation>  Глубина: %1 m</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>  %1: %2 %3</source>
        <translation>  %1: %2 %3</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>  Eta: %1 m</source>
        <translation>  Уровень воды: %1 m</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>  |  %1, %2</source>
        <translation>  |  %1, %2</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>%1: %2</source>
        <translation>%1: %2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 %2</source>
        <translation>%1 %2</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>no value</source>
        <translation>нет значения</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Depth: %1 m</source>
        <translation>Глубина: %1 м</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Land elevation: %1 m</source>
        <translation>Высота суши: %1 м</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Longitude %1°, latitude %2°</source>
        <translation>Долгота %1°, широта %2°</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cell: row %1, column %2</source>
        <translation>Ячейка: строка %1, столбец %2</translation>
    </message>
    <message>
        <location line="+178"/>
        <location line="+5"/>
        <source>Open Result Package</source>
        <translation>Открыть пакет результатов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>No calculation results in %1.
Choose the calculation folder that contains run_manifest.json, or the folder above several such folders to open them all.</source>
        <translation>В папке %1 нет результатов расчёта.
Выберите папку расчёта, в которой лежит run_manifest.json, или папку над несколькими такими папками, чтобы открыть их все.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Scanning %1...</source>
        <translation>Проверка %1...</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Rejected result package: %1</source>
        <translation>Не удалось открыть пакет результатов: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Rejected result package</source>
        <translation>Не удалось открыть пакет результатов</translation>
    </message>
    <message>
        <location line="+5"/>
        <source> (%1 frames)</source>
        <translation> (кадров: %1)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Loaded: %1 frames from %2</source>
        <translation>Загружено кадров: %1, источник: %2</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Open Result File (Preview)</source>
        <translation>Открыть файл результатов для просмотра</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Text Files (*.txt);;All Files (*)</source>
        <translation>Текстовые файлы (*.txt);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Rejected result file</source>
        <translation>Не удалось открыть файл результатов</translation>
    </message>
    <message>
        <location line="+54"/>
        <source>The palette was not applied: %1</source>
        <translation>Не удалось применить палитру: %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Map</source>
        <translation>Карта</translation>
    </message>
</context>
<context>
    <name>Hdf5ProjectArchive</name>
    <message>
        <location filename="../src/model/Hdf5ProjectArchive.cpp" line="+434"/>
        <location line="+12"/>
        <location line="+6"/>
        <location line="+19"/>
        <location line="+26"/>
        <location line="+37"/>
        <location line="+15"/>
        <location line="+14"/>
        <location line="+8"/>
        <location line="+16"/>
        <source>HDF5 project open cancelled.</source>
        <translation>Открытие проекта HDF5 отменено.</translation>
    </message>
    <message>
        <location line="-150"/>
        <source>HDF5 project is missing, unsafe or oversized.</source>
        <translation>Проект HDF5 отсутствует, небезопасен или превышает допустимый размер.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Cannot open HDF5 project archive %1: %2</source>
        <translation>Не удалось открыть архив проекта HDF5 %1: %2</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>HDF5 project changed while hashing.</source>
        <translation>Проект HDF5 изменился во время вычисления контрольной суммы.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>HDF5 initialization failed.</source>
        <translation>Не удалось инициализировать HDF5.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>HDF5 project root, manifest or entry count is invalid.</source>
        <translation>Недопустимая корневая группа, манифест или количество записей проекта HDF5.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cannot decode the bounded HDF5 project manifest.</source>
        <translation>Не удалось прочитать манифест проекта HDF5 с учётом допустимого размера.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>HDF5 project manifest format, version or mode is unsupported.</source>
        <translation>Формат, версия или режим хранения в манифесте проекта HDF5 не поддерживается.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>HDF5 project manifest must bind every file dataset exactly once.</source>
        <translation>Каждый набор данных файла HDF5 должен быть указан в манифесте проекта ровно один раз.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>HDF5 project contains an unsafe, ambiguous or oversized file binding.</source>
        <translation>В проекте HDF5 есть привязка файла с небезопасным или неоднозначным путём либо недопустимым размером.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>HDF5 project dataset storage, type or declared size is invalid.</source>
        <translation>Недопустимый способ хранения, тип или заявленный размер набора данных проекта HDF5.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>HDF5 project is missing workspace.json.</source>
        <translation>В проекте HDF5 отсутствует файл workspace.json.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>HDF5 project cache is unavailable or unsafe.</source>
        <translation>Кеш проекта HDF5 недоступен или небезопасен.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Cannot create a confined HDF5 project payload directory.</source>
        <translation>Не удалось создать каталог для файлов внутри распакованного проекта HDF5.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Cannot extract HDF5 project payload %1: %2</source>
        <translation>Не удалось извлечь файл проекта HDF5 %1: %2</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Insufficient free space to extract the HDF5 project and preserve its 64 MiB reserve.</source>
        <translation>Недостаточно места для распаковки проекта HDF5 с сохранением резерва в 64 МиБ.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>HDF5 project payload checksum, size or decoding failed: %1</source>
        <translation>Не удалось проверить контрольную сумму, размер или декодировать файл проекта HDF5: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Cannot finish HDF5 project admission.</source>
        <translation>Не удалось завершить проверку проекта HDF5.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>HDF5 project changed during loading.</source>
        <translation>Проект HDF5 изменился во время загрузки.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+10"/>
        <location line="+7"/>
        <source>Cannot retain the verified HDF5 project manifest.</source>
        <translation>Не удалось сохранить проверенный манифест проекта HDF5.</translation>
    </message>
    <message>
        <location line="-9"/>
        <location line="+7"/>
        <source>Insufficient free space to retain the HDF5 project manifest and preserve its 64 MiB reserve.</source>
        <translation>Недостаточно места для сохранения манифеста проекта HDF5 и резерва в 64 МиБ.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Insufficient free space to publish the HDF5 project mount and preserve its 64 MiB reserve.</source>
        <translation>Недостаточно места для подключения распакованного проекта HDF5 с сохранением резерва в 64 МиБ.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>HDF5 project open failed: %1</source>
        <translation>Не удалось открыть проект HDF5: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>HDF5 project open failed while processing metadata or resource limits.</source>
        <translation>Не удалось открыть проект HDF5 при обработке метаданных или проверке ограничений ресурсов.</translation>
    </message>
</context>
<context>
    <name>HybridOverlay</name>
    <message>
        <location filename="../src/ui/HybridOverlay.cpp" line="+48"/>
        <location line="+7"/>
        <source>Cannot open %1.</source>
        <translation>Не удалось открыть %1.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1 exceeds the computational mesh size limit.</source>
        <translation>Файл %1 превышает ограничение размера расчётной сетки.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>%1: a line has %2 numbers, expected %3.</source>
        <translation>%1: в строке %2 чисел, требуется %3.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>%1 contains a value that is not a finite number.</source>
        <translation>%1 содержит значение, которое не является конечным числом.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>%1: the last line is incomplete.</source>
        <translation>%1: последняя строка неполная.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1 does not hold whole rows.</source>
        <translation>В %1 неполные строки.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>The structured grid has invalid dimensions or spacing (rows, columns, dx_m, dy_m).</source>
        <translation>Недопустимый размер или шаг структурированной сетки (rows, columns, dx_m, dy_m).</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The structured grid has an invalid georeference (xllcorner, yllcorner, cellsize).</source>
        <translation>Недопустимая геопривязка структурированной сетки (xllcorner, yllcorner, cellsize).</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Subdomain %1 must have a supported method and start at the end of the preceding subdomain.</source>
        <translation>Для подобласти %1 нужно указать поддерживаемый метод и начать её на границе предыдущей подобласти.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The subdomains must cover all %1 columns.</source>
        <translation>Подобласти должны покрывать все %1 столбцов.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>The unstructured mesh is empty or exceeds the size limit.</source>
        <translation>Неструктурированная сетка пуста или превышает допустимый размер.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Unstructured mesh node %1 lies outside the grid.</source>
        <translation>Узел %1 неструктурированной сетки лежит за пределами сетки.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Triangle %1 refers to a missing node.</source>
        <translation>Треугольник %1 ссылается на отсутствующий узел.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>There must be one row of field values per triangle.</source>
        <translation>Для каждого треугольника нужна одна строка значений поля.</translation>
    </message>
    <message>
        <location line="+32"/>
        <location line="+3"/>
        <source>Cannot read the computational mesh description %1.</source>
        <translation>Не удалось прочитать описание расчётной сетки %1.</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectStorage.cpp" line="+32"/>
        <source>%1 is not a JSON object.</source>
        <translation>%1 не является объектом JSON.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>%1 is not a version 1 computational mesh description.</source>
        <translation>Файл %1 не является описанием расчётной сетки версии 1.</translation>
    </message>
    <message>
        <location filename="../src/ui/HybridOverlay.cpp" line="-86"/>
        <source>The mesh node registration is not supported.</source>
        <translation>Эта привязка узлов сетки не поддерживается.</translation>
    </message>
    <message>
        <location line="+47"/>
        <source>The element value column is invalid.</source>
        <translation>Недопустимый столбец значений по элементам.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>The element value dataset ID is invalid.</source>
        <translation>Недопустимый идентификатор набора значений по элементам.</translation>
    </message>
</context>
<context>
    <name>LayerListWidget</name>
    <message>
        <location filename="../src/ui/LayerListWidget.cpp" line="+81"/>
        <source>To the top: drawn over all others</source>
        <translation>В самый верх: поверх всех слоёв</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Up one layer</source>
        <translation>На один слой выше</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Down one layer</source>
        <translation>На один слой ниже</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>To the bottom: drawn under all others</source>
        <translation>В самый низ: под всеми слоями</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Hide in this window (the object tree shows it again)</source>
        <translation>Скрыть в этом окне (вернуть слой можно в панели «Объекты»)</translation>
    </message>
</context>
<context>
    <name>LayerPropertiesWidget</name>
    <message>
        <location filename="../src/ui/LayerPropertiesWidget.cpp" line="+31"/>
        <source>Group</source>
        <translation>Группа</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Bathymetry</source>
        <translation>Батиметрия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Result field</source>
        <translation>Поле результата</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Result frames</source>
        <translation>Кадры результата</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Structures</source>
        <translation>Сооружения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Gauges</source>
        <translation>Мареографы</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Annotation</source>
        <translation>Аннотация</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Parameters</source>
        <translation>Параметры</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Input raster</source>
        <translation>Входной растр</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Map overlay</source>
        <translation>Слой карты</translation>
    </message>
    <message>
        <location line="+73"/>
        <source>Select a document layer to see its properties.</source>
        <translation>Выберите слой проекта, чтобы увидеть его свойства.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Layer</source>
        <translation>Слой</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Name</source>
        <translation>Название</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Kind</source>
        <translation>Тип</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source</source>
        <translation>Источник</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Dataset</source>
        <translation>Набор</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Display</source>
        <translation>Отображение</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Visible</source>
        <translation>Видимость</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Opacity</source>
        <translation>Непрозрачность</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Normal</source>
        <translation>Обычный</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Multiply</source>
        <translation>Умножение</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Screen</source>
        <translation>Экран</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Blend</source>
        <translation>Наложение</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Colour scale</source>
        <translation>Цветовая шкала</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>own scheme</source>
        <translation>собственная схема</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Palette window: levels, intervals, limits, shared schemes</source>
        <translation>Окно палитры: уровни, интервалы, пределы, общие цветовые схемы</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Palette</source>
        <translation>Палитра</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Automatic (data range)</source>
        <translation>Автоматически (по данным)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Defined limits</source>
        <translation>Заданные пределы</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>Scale</source>
        <translation>Шкала</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Minimum</source>
        <translation>Минимум</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum</source>
        <translation>Максимум</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Automatic</source>
        <translation>Авто</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Draw the colour scale of this layer over the map</source>
        <translation>Показывать цветовую шкалу этого слоя поверх карты</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Legend</source>
        <translation>Легенда</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Bottom right</source>
        <translation>Справа внизу</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Bottom left</source>
        <translation>Слева внизу</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Top right</source>
        <translation>Справа вверху</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Top left</source>
        <translation>Слева вверху</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Legend corner</source>
        <translation>Угол</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Same scale in all maps</source>
        <translation>Одна шкала во всех картах</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Give every field of this quantity shown in the map windows this palette and one range from the lowest to the highest of their values, to compare colours</source>
        <translation>Дать всем полям этой величины в окнах карт эту палитру и один диапазон — от наименьшего до наибольшего из их значений, чтобы цвета можно было сравнивать</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Compare</source>
        <translation>Сравнение</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Lines</source>
        <translation>Линии</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Choose the colour of the lines</source>
        <translation>Выбрать цвет линий</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Line Colour</source>
        <translation>Цвет линий</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+42"/>
        <source>Colour</source>
        <translation>Цвет</translation>
    </message>
    <message>
        <location line="-36"/>
        <source> px</source>
        <translation> px</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Width</source>
        <translation>Толщина</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Isolines</source>
        <translation>Изолинии</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Show</source>
        <translation>Показывать</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Number of evenly spaced depth levels</source>
        <translation>Число уровней глубины с равным шагом</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Levels</source>
        <translation>Уровни</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Isoline Colour</source>
        <translation>Цвет изолиний</translation>
    </message>
    <message>
        <location line="+126"/>
        <source>The layer&apos;s own scheme (edited in the palette window)</source>
        <translation>Собственная цветовая схема слоя (изменяется в окне палитры)</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Automatic now: a number typed here fixes the limits</source>
        <translation>Сейчас автоматически; введённое число задаёт пределы</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 .. %2 %3</source>
        <translation>%1 .. %2 %3</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>not loaded</source>
        <translation>не загружено</translation>
    </message>
</context>
<context>
    <name>MainWindow</name>
    <message>
        <location filename="../src/ui/MainWindow.cpp" line="+174"/>
        <source>Tsunami Simulator UI</source>
        <translation>Tsunami Simulator UI</translation>
    </message>
    <message>
        <location line="+49"/>
        <source>Cancel loading</source>
        <translation>Отменить загрузку</translation>
    </message>
    <message>
        <location line="+16"/>
        <location line="+65"/>
        <source>%1: %2</source>
        <translation>%1: %2</translation>
    </message>
    <message>
        <location line="-41"/>
        <source>The map the results were opened for is closed; they are in the object tree, drag them onto a map.</source>
        <translation>Карта, для которой открывались результаты, закрыта; они в дереве объектов — перетащите их на карту.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Result loading stopped: %1</source>
        <translation>Загрузка результатов остановлена: %1</translation>
    </message>
    <message>
        <location line="+96"/>
        <source>Ready</source>
        <translation>Готово</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>&amp;File</source>
        <translation>&amp;Файл</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>&amp;New Project</source>
        <translation>&amp;Новый проект</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Open &amp;Project...</source>
        <translation>&amp;Открыть проект...</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Open Project</source>
        <translation>Открыть проект</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+1536"/>
        <source>Tsunami Project (*.tsunamiproj);;All Files (*)</source>
        <translation>Проект Tsunami (*.tsunamiproj);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="-1530"/>
        <source>Open &amp;Recent</source>
        <translation>Н&amp;едавние проекты</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>&amp;Save Project</source>
        <translation>&amp;Сохранить проект</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Save Project &amp;As...</source>
        <translation>Сохранить проект &amp;как...</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>New Map &amp;Window</source>
        <translation>Новое окно &amp;карты</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>&amp;Edit</source>
        <translation>&amp;Правка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Undo</source>
        <translation>Отменить</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Redo</source>
        <translation>Повторить</translation>
    </message>
    <message>
        <location line="+31"/>
        <source>Open .&amp;par file...</source>
        <translation>Открыть файл &amp;параметров .par...</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+2327"/>
        <source>Open Parameter File</source>
        <translation>Открыть файл параметров</translation>
    </message>
    <message>
        <location line="-2325"/>
        <location line="+28"/>
        <location line="+2298"/>
        <source>Parameter Files (*.par);;All Files (*)</source>
        <translation>Файлы параметров (*.par);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="-2321"/>
        <source>Open Parameter File Failed</source>
        <translation>Ошибка открытия файла параметров</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+2405"/>
        <source>Could not load %1:
%2</source>
        <translation>Не удалось загрузить %1:
%2</translation>
    </message>
    <message>
        <location line="-2388"/>
        <source>Sa&amp;ve .par file...</source>
        <translation>Со&amp;хранить файл .par...</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Save Parameter File</source>
        <translation>Сохранить файл параметров</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Save Parameter File Failed</source>
        <translation>Ошибка сохранения файла параметров</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+1468"/>
        <source>Could not save %1:
%2</source>
        <translation>Не удалось сохранить %1:
%2</translation>
    </message>
    <message>
        <location line="-1458"/>
        <source>Open &amp;Bathymetry...</source>
        <translation>Открыть &amp;батиметрию...</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+2270"/>
        <source>Open Bathymetry</source>
        <translation>Открыть батиметрию</translation>
    </message>
    <message>
        <location line="-2268"/>
        <source>Grid Files (*.asc *.z *.h5 *.hdf5);;HDF5 Raster (*.h5 *.hdf5);;ASC Files (*.asc);;Z Files (*.z);;All Files (*)</source>
        <translation>Файлы сеток (*.asc *.z *.h5 *.hdf5);;Растр HDF5 (*.h5 *.hdf5);;Файлы ASC (*.asc);;Файлы Z (*.z);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Open &amp;Result Package...</source>
        <translation>Открыть пакет &amp;результатов...</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Add the result fields of a calculation folder (run_manifest.json) as layers</source>
        <translation>Добавляет поля результата из папки расчёта (run_manifest.json) как слои</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Open Result File (Preview)...</source>
        <translation>Открыть файл результатов (предпросмотр)...</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Show one result text matrix as a preview; it is not added to the project</source>
        <translation>Показывает один файл результатов в виде текстовой матрицы без добавления в проект</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Export Bathymetry as HDF5...</source>
        <translation>Экспортировать батиметрию в HDF5...</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+2143"/>
        <source>Load a bathymetry grid before exporting HDF5.</source>
        <translation>Перед экспортом в HDF5 загрузите сетку батиметрии.</translation>
    </message>
    <message>
        <location line="-2140"/>
        <source>Export Bathymetry as HDF5</source>
        <translation>Экспортировать батиметрию в HDF5</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>HDF5 Raster (*.h5 *.hdf5)</source>
        <translation>Растр HDF5 (*.h5 *.hdf5)</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>HDF5 Export Failed</source>
        <translation>Ошибка экспорта в HDF5</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Prepare Domain and Runup...</source>
        <translation>Подготовить расчётную область и накат...</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Repair Project Inputs...</source>
        <translation>Восстановить входные данные проекта...</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>E&amp;xit</source>
        <translation>В&amp;ыход</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>&amp;Help</source>
        <translation>&amp;Справка</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Open Run Data Directory</source>
        <translation>Открыть папку данных расчётов</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Export Diagnostic Bundle...</source>
        <translation>Экспортировать пакет диагностики...</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Export Diagnostic Bundle</source>
        <translation>Экспортировать пакет диагностики</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Diagnostic JSON (*.json)</source>
        <translation>Диагностика JSON (*.json)</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Diagnostic Export Failed</source>
        <translation>Ошибка экспорта диагностики</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Diagnostic bundle exported: %1</source>
        <translation>Пакет диагностики сохранён: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+3"/>
        <source>About TsunamiSimUI</source>
        <translation>О TsunamiSimUI</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>TsunamiSimUI %1
Qt %2

The UI uses versioned RunRequest, terminal RunManifest and ResultIndex contracts. Viewer-only startup does not require a solver.</source>
        <translation>TsunamiSimUI %1
Qt %2

Интерфейс использует версионируемые форматы RunRequest, итоговый RunManifest и ResultIndex. Для просмотра результатов не требуется решатель.</translation>
    </message>
    <message>
        <location line="+56"/>
        <source>Replace Terrain Source</source>
        <translation>Заменить источник рельефа</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Terrain (*.asc *.z *.h5 *.hdf5);;All Files (*)</source>
        <translation>Рельеф (*.asc *.z *.h5 *.hdf5);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Objects</source>
        <translation>Объекты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Layers</source>
        <translation>Слои</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Select an object or a layer to see its properties.</source>
        <translation>Выберите объект или слой, чтобы увидеть его свойства.</translation>
    </message>
    <message>
        <location line="+15"/>
        <location line="+554"/>
        <source>Properties</source>
        <translation>Свойства</translation>
    </message>
    <message>
        <location line="-551"/>
        <source>Profile</source>
        <translation>Профиль</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Coast Histogram</source>
        <translation>Береговая гистограмма</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Simulation Console</source>
        <translation>Панель расчёта</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Compare and Export</source>
        <translation>Сравнение и экспорт</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+1144"/>
        <source>Compare and Export: %1</source>
        <translation>Сравнение и экспорт: %1</translation>
    </message>
    <message>
        <location line="-1126"/>
        <source>Assistant</source>
        <translation>Помощник</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Marigram</source>
        <translation>Мареограмма</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Not removed: %1</source>
        <translation>Не удалось удалить: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Removed from the project. Edit &gt; Undo brings it back.</source>
        <translation>Удалено из проекта. Чтобы восстановить, выберите «Правка → Отменить».</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectNode.cpp" line="+223"/>
        <location filename="../src/ui/MainWindow.cpp" line="-709"/>
        <location line="+1054"/>
        <source>Map %1</source>
        <translation>Карта %1</translation>
    </message>
    <message>
        <location filename="../src/ui/MainWindow.cpp" line="-184"/>
        <source>Not shown in the map: %1</source>
        <translation>Не отображается на карте: %1</translation>
    </message>
    <message>
        <location line="+186"/>
        <source>No more map windows can be added to this project.</source>
        <translation>Достигнут предел числа окон карты в проекте.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Map window deleted. Edit &gt; Undo brings it back.</source>
        <translation>Окно карты удалено. Чтобы вернуть его, выберите «Правка → Отменить».</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>&amp;Window</source>
        <translation>О&amp;кно</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>&amp;New Map Window</source>
        <translation>&amp;Новое окно карты</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Another map of this project with its own layers, colours and position</source>
        <translation>Ещё одна карта этого проекта со своими слоями, цветами и положением</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>As &amp;Tabs</source>
        <translation>&amp;Вкладками</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>&amp;Side by Side</source>
        <translation>&amp;Рядом</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>&amp;Delete This Map Window</source>
        <translation>&amp;Удалить это окно карты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Removes this map and its settings from the project (Edit &gt; Undo does not restore it)</source>
        <translation>Удаляет карту и её настройки из проекта без возможности отмены через меню «Правка»</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Layer Properties</source>
        <translation>Свойства слоя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Calculation Parameters</source>
        <translation>Параметры расчёта</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Data Sources</source>
        <translation>Источники данных</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Domain and Runup</source>
        <translation>Расчётная область и накат</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Buildings and RF Design Profile</source>
        <translation>Здания и расчётный профиль RF</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Gauges</source>
        <translation>Мареографы</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Scenario</source>
        <translation>Сценарий</translation>
    </message>
    <message>
        <location line="+42"/>
        <source>Workflow</source>
        <translation>Этапы работы</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>&amp;Workflow</source>
        <translation>Э&amp;тапы работы</translation>
    </message>
    <message>
        <location line="+36"/>
        <source>1 Data</source>
        <translation>1 Данные</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Inspect sources, units, registration, missing data and repair links.</source>
        <translation>Проверьте источники, единицы, привязку и пропуски в данных. Восстановите ссылки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>2 Build Model</source>
        <translation>2 Подготовка модели</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Prepare and inspect the root, nested grids and mesh; draw calculation regions on the map.</source>
        <translation>Подготовьте и проверьте основную и вложенные сетки и треугольную сетку. Нарисуйте области расчёта на карте.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>3 Edit Model</source>
        <translation>3 Правка модели</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Edit buildings, the scenario, gauges and parameters; draw and move buildings on the map.</source>
        <translation>Настройте здания, сценарий, мареографы и параметры. Нарисуйте или переместите здания на карте.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>4 Run</source>
        <translation>4 Расчёт</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Check model and provider capabilities, run, cancel and reopen recorded calculations.</source>
        <translation>Проверьте модель и возможности решателя. Запускайте, отменяйте и открывайте сохранённые расчёты.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>5 Analyze</source>
        <translation>5 Анализ</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Profiles, gauges, labels and region histograms on the map; compare results and export reports.</source>
        <translation>Стройте профили и гистограммы по областям, ставьте мареографы и метки, сравнивайте результаты и экспортируйте отчёты.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>&amp;View</source>
        <translation>&amp;Вид</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Synchronize this view: camera, time and legend</source>
        <translation>Синхронизировать этот вид: положение карты, время и легенду</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>&amp;Panels</source>
        <translation>&amp;Панели</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>&amp;Assistant</source>
        <translation>Помо&amp;щник</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>&amp;Language</source>
        <translation>&amp;Язык</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>System Language</source>
        <translation>Язык системы</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>The language could not be saved.</source>
        <translation>Не удалось сохранить выбранный язык.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Language</source>
        <translation>Язык</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The new language is used after the application is restarted.</source>
        <translation>Новый язык будет применён после перезапуска приложения.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>&amp;Reset Layout</source>
        <translation>&amp;Сбросить расположение</translation>
    </message>
    <message>
        <location line="+255"/>
        <source>m</source>
        <translation>m</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>%1: selected frame is not in this field&apos;s indexed series</source>
        <translation>%1: выбранного кадра нет в индексе серии этого поля</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>%1: missing or ambiguous %2 support</source>
        <translation>%1: опорная геометрия %2 отсутствует или неоднозначна</translation>
    </message>
    <message>
        <location line="+86"/>
        <source>Some workspace layers were not rendered: %1</source>
        <translation>Не удалось отобразить некоторые слои: %1</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>Compare and Export stays with its map until its recipe is fixed or reloaded: %1</source>
        <translation>«Сравнение и экспорт» остаётся со своей картой, пока её рецепт не исправлен или не перезагружен: %1</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>Select a result package to view gauge series.</source>
        <translation>Выберите пакет результатов, чтобы просмотреть ряды мареографов.</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+24"/>
        <source>Save Project</source>
        <translation>Сохранить проект</translation>
    </message>
    <message>
        <location line="-9"/>
        <location line="+23"/>
        <location line="+5"/>
        <source>Save Project Failed</source>
        <translation>Ошибка сохранения проекта</translation>
    </message>
    <message>
        <location line="-8"/>
        <source>Saving project…</source>
        <translation>Сохранение проекта…</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Project saved; newer workspace changes are still unsaved.</source>
        <translation>Проект сохранён. Последующие изменения ещё не сохранены.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Project saved.</source>
        <translation>Проект сохранён.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The calculation was not started: %1</source>
        <translation>Расчёт не запущен: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>pending edits could not be applied.</source>
        <translation>не удалось применить отложенные изменения.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>a project file operation is running.</source>
        <translation>выполняется операция с файлом проекта.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>select a canonical RunConfig JSON.</source>
        <translation>выберите канонический файл RunConfig JSON.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>The application data folder is not writable.</source>
        <translation>В папку данных приложения нельзя записать файлы.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The stored scenario snapshot %1 differs from its name; remove it.</source>
        <translation>Снимок сценария %1 не соответствует своему имени. Удалите его.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The scenario snapshot cannot be written: %1</source>
        <translation>Не удалось записать снимок сценария: %1</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Opening project…</source>
        <translation>Открытие проекта…</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+7"/>
        <location line="+592"/>
        <source>Error</source>
        <translation>Ошибка</translation>
    </message>
    <message>
        <location line="-598"/>
        <source>Failed to open project: %1
%2</source>
        <translation>Не удалось открыть проект: %1
%2</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Failed to load project: %1
%2</source>
        <translation>Не удалось загрузить проект: %1
%2</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Cannot open project view</source>
        <translation>Не удалось открыть вид проекта</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Project inputs need attention (%1). &lt;a href=&quot;repair&quot;&gt;Repair inputs...&lt;/a&gt;</source>
        <translation>Проверьте входные данные проекта (%1). &lt;a href=&quot;repair&quot;&gt;Восстановить входные данные...&lt;/a&gt;</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Repair Project Inputs</source>
        <translation>Восстановить входные данные проекта</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Choose an input to replace in this project.</source>
        <translation>Выберите входные данные, которые нужно заменить.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Import a parameter file to replace the project settings, or choose a replacement bathymetry file. Save the project after repairing its inputs.</source>
        <translation>Импортируйте файл параметров, чтобы заменить настройки проекта, или выберите другой файл батиметрии. После восстановления входных данных сохраните проект.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Parameter import/export path: %1
Bathymetry: %2</source>
        <translation>Путь импорта и экспорта параметров: %1
Батиметрия: %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Choose Parameter File...</source>
        <translation>Выбрать файл параметров...</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose Bathymetry...</source>
        <translation>Выбрать батиметрию...</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Domain operation</source>
        <translation>Операция с расчётной областью</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel the current domain operation and close this window?</source>
        <translation>Отменить текущую операцию с расчётной областью и закрыть окно?</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Unapplied model edits</source>
        <translation>Неприменённые изменения модели</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>
Discard these pending edits and close?</source>
        <translation>
Отменить эти изменения и закрыть окно?</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Unsaved Project</source>
        <translation>Несохранённый проект</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save changes to %1 before closing the last window?</source>
        <translation>Сохранить изменения в проекте %1 перед закрытием последнего окна?</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>The saved project has newer unsaved changes. Save them before closing.</source>
        <translation>После сохранения проект изменился. Сохраните изменения перед закрытием.</translation>
    </message>
    <message>
        <location line="+62"/>
        <source>Source interpretation changed. Preview the source raster again before running.</source>
        <translation>Интерпретация источника изменилась. Перед расчётом снова откройте растр источника в режиме предпросмотра.</translation>
    </message>
    <message>
        <location line="+66"/>
        <source>Cannot open generated scenario: %1</source>
        <translation>Не удалось открыть созданный сценарий: %1</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>Cannot restore run inputs: %1</source>
        <translation>Не удалось восстановить входные данные расчёта: %1</translation>
    </message>
    <message>
        <location line="+351"/>
        <source>The map the results were meant for is closed; nothing was opened.</source>
        <translation>Карта, для которой предназначались результаты, закрыта; ничего не открыто.</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Grid Files (*.asc *.grd *.z *.h5 *.hdf5);;All Files (*)</source>
        <translation>Файлы сеток (*.asc *.grd *.z *.h5 *.hdf5);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Open Result Package</source>
        <translation>Открыть пакет результатов</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>This node does not load files.</source>
        <translation>В этот узел нельзя загрузить файлы.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Open one terrain or parameter file at a time.</source>
        <translation>Открывайте по одному файлу рельефа или параметров.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>The terrain loader does not support GeoTIFF. Open an ASC, Z or HDF5 raster.</source>
        <translation>Загрузка рельефа из GeoTIFF не поддерживается. Откройте растр ASC, Z или HDF5.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>%1 cannot be opened in this data type.</source>
        <translation>Файл или папка «%1» не подходит для этого типа данных.</translation>
    </message>
    <message>
        <location line="+85"/>
        <source>Could not restore run inputs: %1</source>
        <translation>Не удалось восстановить входные данные расчёта: %1</translation>
    </message>
    <message>
        <location line="-435"/>
        <source>Terrain loading is unavailable while this workspace closes.</source>
        <translation>Загрузка рельефа недоступна, пока проект закрывается.</translation>
    </message>
    <message>
        <location line="-1966"/>
        <source>Open Computational Mesh...</source>
        <translation>Открыть расчётную сетку…</translation>
    </message>
    <message>
        <location line="+333"/>
        <source>Same scale not applied: %1</source>
        <translation>Общая шкала не применена: %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>One scale %1 … %2 for %3 fields in the map windows. Edit &gt; Undo reverts it.</source>
        <translation>Одна шкала %1 … %2 для полей в окнах карт: %3. «Правка &gt; Отменить» вернёт прежнюю.</translation>
    </message>
    <message>
        <location line="+986"/>
        <source>Computational mesh: %1</source>
        <translation>Расчётная сетка: %1</translation>
    </message>
    <message>
        <location line="+95"/>
        <source>The project keeps links to these computational meshes:
%1

Copy them with the project file, or save with input data, to open it on another computer.</source>
        <translation>Проект хранит ссылки на следующие расчётные сетки:
%1

Чтобы открыть проект на другом компьютере, скопируйте проект вместе с этими файлами или сохраните его вместе с входными данными.</translation>
    </message>
    <message>
        <location line="+553"/>
        <source>Terrain replacement blocked: %1</source>
        <translation>Не удалось заменить рельеф: %1</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>The terrain request counter is exhausted. Reopen the project.</source>
        <translation>Достигнут предел числа запросов на загрузку рельефа. Откройте проект заново.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Terrain publication requires the current registered source owner.</source>
        <translation>Опубликовать рельеф может текущий зарегистрированный владелец источника.</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>Terrain loading was superseded by a newer request.</source>
        <translation>Загрузка рельефа заменена более новым запросом.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Reading bathymetry</source>
        <translation>Чтение батиметрии</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Loading bathymetry: %1...</source>
        <translation>Загрузка батиметрии: %1...</translation>
    </message>
    <message>
        <location line="+28"/>
        <source>Terrain repair cancelled because its source binding changed.</source>
        <translation>Восстановление рельефа отменено: привязка к источнику изменилась.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Terrain repair could not be applied: %1</source>
        <translation>Не удалось восстановить рельеф: %1</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Loaded: %1 (%2x%3)</source>
        <translation>Загружено: %1 (%2x%3)</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Failed to load: %1</source>
        <translation>Не удалось загрузить: %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Failed to load bathymetry file: %1
%2</source>
        <translation>Не удалось загрузить файл батиметрии: %1
%2</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Another project file operation is active.</source>
        <translation>Выполняется другая операция с файлом проекта.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Exporting bathymetry as HDF5…</source>
        <translation>Экспорт батиметрии в HDF5…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+44"/>
        <source>HDF5 bathymetry exported: %1</source>
        <translation>Батиметрия экспортирована в HDF5: %1</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Cannot load results: %1</source>
        <translation>Не удалось загрузить результаты: %1</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Open Computational Mesh</source>
        <translation>Открыть расчётную сетку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Computational mesh (*.json);;All Files (*)</source>
        <translation>Расчётная сетка (*.json);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+68"/>
        <location line="+5"/>
        <source>Cannot load computational mesh: %1</source>
        <translation>Не удалось загрузить расчётную сетку: %1</translation>
    </message>
    <message>
        <location line="+90"/>
        <source>Run profile not restored: %1</source>
        <translation>Профиль запуска не восстановлен: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Gauges not restored: %1</source>
        <translation>Мареографы не восстановлены: %1</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Cannot display solver results: durable application storage is unavailable.</source>
        <translation>Не удалось показать результаты расчёта: хранилище приложения недоступно.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Cannot display solver results: the completed run journal is missing, invalid or does not match the result package.</source>
        <translation>Не удалось показать результаты расчёта: журнал завершённого расчёта отсутствует, недействителен или не соответствует пакету результатов.</translation>
    </message>
</context>
<context>
    <name>MapToolBox</name>
    <message>
        <location filename="../src/ui/MapToolBox.cpp" line="+29"/>
        <source>Map tools</source>
        <translation>Инструменты карты</translation>
    </message>
    <message>
        <location line="+85"/>
        <source>%1 (%2)</source>
        <translation>%1 (%2)</translation>
    </message>
</context>
<context>
    <name>MarigramSeries</name>
    <message>
        <location filename="../src/model/MarigramSeries.cpp" line="+230"/>
        <source>Choose a cell inside the result grid.</source>
        <translation>Выберите ячейку внутри расчётной сетки результата.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>The result package changed or can no longer be verified.</source>
        <translation>Пакет результатов изменился или его не удалось проверить.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Could not read native DG samples: %1</source>
        <translation>Не удалось прочитать отсчёты нативного DG: %1</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Recorded gauge unavailable: %1</source>
        <translation>Запись мареографа недоступна: %1</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Could not read wet/dry field %1.</source>
        <translation>Не удалось прочитать поле затопления %1.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Could not read frame %1.</source>
        <translation>Не удалось прочитать кадр %1.</translation>
    </message>
</context>
<context>
    <name>MarigramTool</name>
    <message>
        <location filename="../src/ui/MarigramTool.cpp" line="+165"/>
        <source>%1 m</source>
        <translation>%1 м</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Gap</source>
        <translation>Пропуск</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 min</source>
        <translation>%1 мин</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Click a cell on the map.</source>
        <translation>Щёлкните по ячейке на карте.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Water level η (m)</source>
        <translation>Уровень воды η (м)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Time (hh:mm)</source>
        <translation>Время (чч:мм)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Time (min)</source>
        <translation>Время (мин)</translation>
    </message>
    <message>
        <location line="+47"/>
        <source>All samples are gaps.</source>
        <translation>Все отсчёты пропущены.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Marigram points</source>
        <translation>Точки мареограмм</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Marigram reading progress</source>
        <translation>Ход чтения кадров мареограммы</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Remove point</source>
        <translation>Удалить точку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save as gauge</source>
        <translation>Сохранить как мареограф</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Gauge added to the project.</source>
        <translation>Мареограф добавлен в проект.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Export CSV</source>
        <translation>Экспорт CSV</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export PNG</source>
        <translation>Экспорт PNG</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>Select a result package with water-level frames.</source>
        <translation>Выберите пакет результатов с кадрами уровня воды.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The package has no time frames — only maxima.</source>
        <translation>В пакете нет кадров по времени — только максимумы.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>The package has no water-level time frames.</source>
        <translation>В пакете нет кадров уровня воды по времени.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Wait for the selected result to load.</source>
        <translation>Дождитесь загрузки выбранного результата.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Select a water-level field with time frames.</source>
        <translation>Выберите поле уровня воды с кадрами по времени.</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Choose a cell inside the result grid.</source>
        <translation>Выберите ячейку внутри расчётной сетки результата.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Remove a point before adding another (limit %1).</source>
        <translation>Удалите точку, прежде чем добавить новую. Предел — %1.</translation>
    </message>
    <message>
        <location line="+31"/>
        <source>Reading water-level frames…</source>
        <translation>Чтение кадров уровня воды…</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>The marigram could not be calculated.</source>
        <translation>Не удалось построить мареограмму.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Marigram reading cancelled.</source>
        <translation>Чтение кадров мареограммы отменено.</translation>
    </message>
    <message>
        <location line="+31"/>
        <source>lon %1, lat %2</source>
        <translation>долгота %1, широта %2</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>x %1, y %2</source>
        <translation>x %1, y %2</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>grid x %1, y %2</source>
        <translation>сетка x %1, y %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>row %1, column %2</source>
        <translation>строка %1, столбец %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Recorded gauge %1</source>
        <translation>Запись мареографа %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Native DG</source>
        <translation>Нативный DG</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Native DG and raster</source>
        <translation>Нативный DG и растр</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Raster</source>
        <translation>Растр</translation>
    </message>
    <message>
        <location line="+51"/>
        <location line="+29"/>
        <source>Select a point registered to the project grid.</source>
        <translation>Выберите точку с координатами в расчётной сетке проекта.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>A gauge already exists at this point.</source>
        <translation>В этой точке уже есть мареограф.</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+35"/>
        <source>Select a point on the map before exporting.</source>
        <translation>Перед экспортом выберите точку на карте.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Could not write the marigram PNG.</source>
        <translation>Не удалось записать PNG мареограммы.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Export marigram PNG</source>
        <translation>Экспорт мареограммы в PNG</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Export marigram CSV</source>
        <translation>Экспорт мареограммы в CSV</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>PNG images (*.png)</source>
        <translation>Изображения PNG (*.png)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>CSV files (*.csv)</source>
        <translation>Файлы CSV (*.csv)</translation>
    </message>
</context>
<context>
    <name>NativeAnalysisPanel</name>
    <message>
        <location filename="../src/ui/NativeAnalysisPanel.cpp" line="+44"/>
        <source>Valid</source>
        <translation>Допустимо</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Outside mesh</source>
        <translation>За пределами сетки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>No terrain support</source>
        <translation>Нет данных рельефа</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Shared edge: choose side</source>
        <translation>Общее ребро — выберите сторону</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Outside selected element</source>
        <translation>За пределами выбранного элемента</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Water surface elevation</source>
        <translation>Уровень воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Water depth</source>
        <translation>Глубина воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Discharge X</source>
        <translation>Удельный расход по X</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Discharge Y</source>
        <translation>Удельный расход по Y</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Bed elevation</source>
        <translation>Отметка дна</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Velocity X</source>
        <translation>Скорость по X</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Velocity Y</source>
        <translation>Скорость по Y</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Unknown quantity</source>
        <translation>Неизвестная величина</translation>
    </message>
    <message>
        <location line="+121"/>
        <source>Native export is empty or its provenance exceeds 64 MiB.</source>
        <translation>Нет точек для экспорта, либо объём сведений об источнике превышает 64 MiB.</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+18"/>
        <source>Native export cancelled.</source>
        <translation>Экспорт анализа на исходной сетке отменён.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Native mesh analysis</source>
        <translation>Анализ на исходной сетке</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Use active result for native analysis</source>
        <translation>Использовать активный результат для анализа на исходной сетке</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Point value</source>
        <translation>Значение в точке</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Element degrees of freedom</source>
        <translation>Степени свободы элемента</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Polyline profile</source>
        <translation>Профиль по ломаной</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Point time series</source>
        <translation>Временной ряд в точке</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Report ambiguous shared edge</source>
        <translation>Отмечать неоднозначность на общем ребре</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Take lowest element number</source>
        <translation>Брать элемент с меньшим номером</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Take specified element side</source>
        <translation>Брать сторону указанного элемента</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Operation:</source>
        <translation>Операция:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Saved field:</source>
        <translation>Сохранённое поле:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Shared edge:</source>
        <translation>Общее ребро:</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Mesh X:</source>
        <translation>X сетки:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Mesh Y:</source>
        <translation>Y сетки:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Element in saved epoch:</source>
        <translation>Элемент сохранённой сетки:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Mesh X,Y polyline:</source>
        <translation>Вершины ломаной (X,Y):</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Profile samples:</source>
        <translation>Точек профиля:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Calculate native analysis</source>
        <translation>Выполнить анализ</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Status</source>
        <translation>Состояние</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>X</source>
        <translation>X</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Y</source>
        <translation>Y</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Time [s]</source>
        <translation>Время [s]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Epoch</source>
        <translation>Состояние сетки</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Element</source>
        <translation>Элемент</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Value</source>
        <translation>Значение</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Export native CSV / JSON</source>
        <translation>Экспорт в CSV / JSON</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>%1 | t=%2 s | epoch %3 | P%4</source>
        <translation>%1 | t=%2 s | состояние %3 | P%4</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Saved artifact: %1
SHA-256: %2</source>
        <translation>Сохранённый файл — %1
SHA-256: %2</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>m</source>
        <translation>m</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>declared units</source>
        <translation>указанные единицы</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Run %1 | mesh X,Y [%2] | CRS: %3 | datum: %4. Values come directly from the saved mesh; shared-edge choices are explicit.</source>
        <translation>Расчёт %1 | X,Y сетки [%2] | система координат: %3 | высотная система: %4. Значения взяты непосредственно из сохранённой сетки. Для общих рёбер задаётся правило выбора.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The active result has no saved native mesh fields. Select a run that records them to use this tool.</source>
        <translation>В активном результате нет сохранённых полей на исходной сетке. Выберите расчёт, в котором они записаны.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Choose a saved field and calculate. Raster row/column coordinates do not apply here. Missing terrain and ambiguous edges become gaps; native wet/dry masks are unavailable in this format.</source>
        <translation>Выберите сохранённое поле и выполните анализ. Используйте координаты сетки, а не строки и столбцы растра. Пропуски рельефа и неоднозначные рёбра дают пропуски в результатах. Маски сухих и затопленных ячеек в этом формате недоступны.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>No native field selected.</source>
        <translation>Поле на исходной сетке не выбрано.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Inputs changed. Calculate native analysis to update the result.</source>
        <translation>Исходные данные изменились. Повторите анализ, чтобы обновить результат.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Enter finite native mesh X and Y coordinates.</source>
        <translation>Введите конечные значения X и Y исходной сетки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Element number must be a nonnegative decimal integer.</source>
        <translation>Номер элемента должен быть целым неотрицательным числом в десятичной записи.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Select an admitted native field before selecting its element.</source>
        <translation>Перед выбором элемента выберите проверенное поле на исходной сетке.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Enter 2..4096 native mesh X,Y vertices, one per line.</source>
        <translation>Введите от 2 до 4096 вершин ломаной в координатах X,Y исходной сетки, по одной на строку.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Each native polyline line must contain two finite coordinates.</source>
        <translation>В каждой строке задайте две конечные координаты вершины ломаной.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Native analysis is already running.</source>
        <translation>Анализ на исходной сетке уже выполняется.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Select a result with admitted native fields.</source>
        <translation>Выберите результат с проверенными полями на исходной сетке.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The field from the saved native recipe is unavailable; select its matching run or choose another field explicitly.</source>
        <translation>Поле из сохранённых настроек недоступно. Выберите соответствующий расчёт или укажите другое поле.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The saved native field is unavailable in this run.</source>
        <translation>Сохранённое поле на исходной сетке недоступно в этом расчёте.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The native field does not belong to the mesh epoch saved in this recipe.</source>
        <translation>Поле относится к другому состоянию сетки, чем указано в сохранённых настройках.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Enter an element number in this saved epoch.</source>
        <translation>Введите номер элемента в сохранённом состоянии сетки.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>For a multi-element profile choose ambiguity reporting or the lowest element number.</source>
        <translation>Для профиля по нескольким элементам выберите отметку неоднозначных рёбер или элемент с меньшим номером.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Reading verified native fields and analysing in the background…</source>
        <translation>Чтение проверенных полей и анализ на исходной сетке в фоновом режиме…</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Native field identity changed after selection.</source>
        <translation>Поле на исходной сетке изменилось после выбора.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Native analysis could not be allocated or completed.</source>
        <translation>Не удалось выделить память или завершить анализ на исходной сетке.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Cancelling native analysis/export…</source>
        <translation>Отмена анализа или экспорта…</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Native analysis/export cancelled.</source>
        <translation>Анализ или экспорт отменён.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cancelled or discarded because the native source/input changed.</source>
        <translation>Результат отменён или отброшен из-за изменения источника или входных данных.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Native analysis exported with sample statuses and immutable source provenance.</source>
        <translation>Экспортированы результаты анализа с состояниями точек и сведениями о неизменных исходных данных.</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+16"/>
        <source>Profile lines stop at element boundaries; no interpolation between elements is drawn.</source>
        <translation>Линии профиля обрываются на границах элементов. Интерполяция между элементами не выполняется.</translation>
    </message>
    <message>
        <location line="-11"/>
        <source>Value [%1]</source>
        <translation>Значение [%1]</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>—</source>
        <translation>—</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>No observation</source>
        <translation>Нет данных</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Native analysis: %1 valid, %2 excluded/ambiguous samples. Table shows the first %3; CSV/JSON retain all samples. Preview never joins across gaps. Native wet/dry masks are not recorded.</source>
        <translation>Допустимых точек — %1, исключённых или неоднозначных — %2. В таблице показаны первые %3, в CSV/JSON сохраняются все точки. На графике сохраняются разрывы. Маски сухих и затопленных ячеек не записываются.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Calculate native analysis before exporting.</source>
        <translation>Перед экспортом выполните анализ на исходной сетке.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Choose a .csv or .json native analysis destination.</source>
        <translation>Укажите файл .csv или .json для экспорта результатов анализа.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Exporting all native samples in the background…</source>
        <translation>Экспорт всех точек в фоновом режиме…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Native export could not be completed.</source>
        <translation>Не удалось завершить экспорт анализа на исходной сетке.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Export native analysis</source>
        <translation>Экспорт анализа на исходной сетке</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>CSV (*.csv);;JSON (*.json)</source>
        <translation>CSV (*.csv);;JSON (*.json)</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Finish the stored element number in Operation: Element degrees of freedom before saving or calculating. Use a nonnegative decimal integer.</source>
        <translation>Перед сохранением или расчётом заполните номер элемента в операции «Степени свободы элемента». Введите целое неотрицательное число в десятичной записи.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Finish the stored Mesh X/Y coordinates in Operation: Point value before saving or calculating. Both coordinates must be finite numbers.</source>
        <translation>Перед сохранением или расчётом заполните X и Y сетки в операции «Значение в точке». Обе координаты должны быть конечными числами.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Finish the stored mesh X,Y polyline in Operation: Polyline profile before saving or calculating. %1</source>
        <translation>Перед сохранением или расчётом заполните координаты X,Y вершин в операции «Профиль по ломаной». %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Finish the stored mesh X,Y polyline in Operation: Polyline profile before saving or calculating. Enter at least two vertices.</source>
        <translation>Перед сохранением или расчётом заполните координаты X,Y вершин в операции «Профиль по ломаной». Введите не менее двух вершин.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Saved native analysis recipe is malformed or unsupported.</source>
        <translation>Настройки анализа на исходной сетке повреждены или сохранены в неподдерживаемом формате.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Saved native profile contains an invalid coordinate.</source>
        <translation>В сохранённом профиле указана недопустимая координата.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Native recipe restored without calculation. Choose its matching result package and calculate explicitly.</source>
        <translation>Настройки анализа на исходной сетке восстановлены. Выберите соответствующий пакет результатов и выполните анализ.</translation>
    </message>
</context>
<context>
    <name>NativePreviewLabel</name>
    <message>
        <location line="-371"/>
        <location line="+25"/>
        <source>No valid observations; see sample status.</source>
        <translation>Нет допустимых точек. См. состояния точек.</translation>
    </message>
    <message>
        <location line="-2"/>
        <source>Value range: %1 to %2 %3
Horizontal range: %4 to %5 %6</source>
        <translation>Диапазон значений от %1 до %2 %3
Диапазон по горизонтали от %4 до %5 %6</translation>
    </message>
</context>
<context>
    <name>ObjectTreeWidget</name>
    <message>
        <location filename="../src/model/ProjectNode.cpp" line="-127"/>
        <location line="+110"/>
        <location line="+99"/>
        <source>Gauges</source>
        <translation>Мареографы</translation>
    </message>
    <message>
        <location filename="../src/ui/ObjectTreeWidget.cpp" line="+337"/>
        <source>Preview: %1</source>
        <translation>Просмотр: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>A result file shown in this map window only; it is not part of the project.</source>
        <translation>Файл результатов показан только в этом окне карты и не входит в проект.</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectNode.cpp" line="-3"/>
        <source>Data sources</source>
        <translation>Источники данных</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Domain and runup</source>
        <translation>Расчётная область и накат</translation>
    </message>
    <message>
        <location filename="../src/ui/ObjectTreeWidget.cpp" line="-13"/>
        <source>Calculation regions, nested grids and the runup mesh</source>
        <translation>Расчётные области, вложенные сетки и сетка наката</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectNode.cpp" line="-205"/>
        <location line="+206"/>
        <source>Buildings</source>
        <translation>Здания</translation>
    </message>
    <message>
        <location filename="../src/ui/ObjectTreeWidget.cpp" line="+1"/>
        <source>Buildings and the RF design profile</source>
        <translation>Здания и расчётный профиль RF</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Gauge points and their recorded series</source>
        <translation>Точки мареографов и записанные временные ряды</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectNode.cpp" line="+2"/>
        <source>Scenario</source>
        <translation>Сценарий</translation>
    </message>
    <message>
        <location filename="../src/ui/ObjectTreeWidget.cpp" line="+300"/>
        <source>Place Gauge</source>
        <translation>Поставить мареограф</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Add Label</source>
        <translation>Добавить метку</translation>
    </message>
    <message>
        <location line="-300"/>
        <source>The canonical scenario of the calculation</source>
        <translation>Канонический сценарий расчёта</translation>
    </message>
    <message>
        <location line="+313"/>
        <source>Close Preview</source>
        <translation>Закрыть просмотр</translation>
    </message>
    <message>
        <location line="-27"/>
        <location line="+15"/>
        <source>New Folder...</source>
        <translation>Новая папка...</translation>
    </message>
    <message>
        <location line="-515"/>
        <source>Name</source>
        <translation>Наименование</translation>
    </message>
    <message>
        <location line="+59"/>
        <source>Collapse to Sections</source>
        <translation>Свернуть до разделов</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Add</source>
        <translation>Добавить</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Search</source>
        <translation>Поиск</translation>
    </message>
    <message>
        <location line="+132"/>
        <source>Project input files and the current model’s terrain interpretation</source>
        <translation>Входные файлы проекта и параметры интерпретации рельефа текущей модели</translation>
    </message>
    <message>
        <location line="+31"/>
        <source>No data. Open it with “+” or the context menu, or drag a file here.</source>
        <translation>Нет данных. Откройте через «+» или контекстное меню, либо перетащите файл сюда</translation>
    </message>
    <message>
        <location line="+244"/>
        <source>New Model</source>
        <translation>Новая модель</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Copy Model</source>
        <translation>Копировать модель</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Rename...</source>
        <translation>Переименовать…</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Delete</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>The project must keep at least one model.</source>
        <translation>В проекте должна остаться хотя бы одна модель.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Open Data…</source>
        <translation>Открыть данные…</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Rename Folder...</source>
        <translation>Переименовать папку...</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Delete Folder</source>
        <translation>Удалить папку</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Hide in This Window</source>
        <translation>Скрыть в этом окне</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Show in This Window</source>
        <translation>Показать в этом окне</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Remove from Project</source>
        <translation>Удалить из проекта</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Remove Computational Mesh</source>
        <translation>Удалить расчётную сетку</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>New Folder</source>
        <translation>Новая папка</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Rename Folder</source>
        <translation>Переименовать папку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Folder name:</source>
        <translation>Имя папки:</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Rename Model</source>
        <translation>Переименование модели</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Name:</source>
        <translation>Имя:</translation>
    </message>
    <message>
        <location line="+51"/>
        <source>Drop local files or folders from Explorer.</source>
        <translation>Перетащите локальные файлы или папки из Проводника.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>These objects belong to another project.</source>
        <translation>Эти объекты находятся в другом проекте.</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectNode.cpp" line="-272"/>
        <source>Water surface elevation</source>
        <translation>Уровень поверхности воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum water surface elevation (full run)</source>
        <translation>Максимальный уровень воды за расчёт</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum water surface elevation (current segment)</source>
        <translation>Максимальный уровень воды за текущий этап</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>X velocity</source>
        <translation>Скорость по оси X</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Y velocity</source>
        <translation>Скорость по оси Y</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Result bathymetry depth</source>
        <translation>Глубина по батиметрии из результатов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Water depth</source>
        <translation>Глубина воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Wet/dry mask</source>
        <translation>Маска затопленных и сухих ячеек</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Initial land mask</source>
        <translation>Исходная маска суши</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Observed inundation extent</source>
        <translation>Область затопления</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum inundation depth</source>
        <translation>Максимальная глубина затопления</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time of maximum inundation depth</source>
        <translation>Время максимальной глубины затопления</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum inundation speed</source>
        <translation>Максимальная скорость потока при затоплении</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>First observed inundation arrival time</source>
        <translation>Время начала затопления</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Observed inundation duration</source>
        <translation>Продолжительность затопления</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Scientifically unreliable region mask</source>
        <translation>Маска области недостоверных результатов</translation>
    </message>
    <message>
        <location line="+43"/>
        <source>Terrain (bathymetry)</source>
        <translation>Рельеф (батиметрия)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Calculation parameters</source>
        <translation>Параметры расчёта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Calculation results</source>
        <translation>Результаты расчётов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Computational meshes</source>
        <translation>Расчётные сетки</translation>
    </message>
    <message>
        <location line="+141"/>
        <source>Model %1</source>
        <translation>Модель %1</translation>
    </message>
    <message>
        <location line="-52"/>
        <source>Bathymetry</source>
        <translation>Батиметрия</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Parameters</source>
        <translation>Параметры</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Shoreline</source>
        <translation>Береговая линия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Sources</source>
        <translation>Очаги</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Computation mask</source>
        <translation>Расчётная маска</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Computational grid</source>
        <translation>Расчётная сетка</translation>
    </message>
    <message>
        <location line="-95"/>
        <location line="+111"/>
        <source>Labels</source>
        <translation>Метки</translation>
    </message>
    <message>
        <location line="-109"/>
        <source>Models</source>
        <translation>Модели</translation>
    </message>
    <message>
        <location line="+100"/>
        <source>Subdomain boundaries</source>
        <translation>Границы подобластей</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Field on the unstructured mesh</source>
        <translation>Поле на неструктурированной сетке</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Unstructured mesh</source>
        <translation>Неструктурированная сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Structured grid</source>
        <translation>Структурированная сетка</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Current result</source>
        <translation>Текущий результат</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Result</source>
        <translation>Результат</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Untitled</source>
        <translation>Без названия</translation>
    </message>
</context>
<context>
    <name>ParameterEditorWidget</name>
    <message>
        <location filename="../src/ui/ParameterEditorWidget.cpp" line="+50"/>
        <source>Simulation</source>
        <translation>Расчёт</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>delta_t</source>
        <translation>delta_t</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Time step of the solver, seconds</source>
        <translation>Шаг расчёта по времени, в секундах</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Timesteps</source>
        <translation>Число шагов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Threads</source>
        <translation>Число потоков</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Subgrids</source>
        <translation>Число подсеток</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Boundary exchange</source>
        <translation>Гран. усл. (полушаг 1)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Hat boundary exchange</source>
        <translation>Гран. усл. (полушаг 2)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Grid</source>
        <translation>Расчётная сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coordinate system</source>
        <translation>Система координат</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>delta_x type</source>
        <translation>Тип шага delta_x</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>delta_x step</source>
        <translation>Шаг delta_x</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>delta_y type</source>
        <translation>Тип шага delta_y</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>delta_y step</source>
        <translation>Шаг delta_y</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Bathymetry</source>
        <translation>Батиметрия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Generation type</source>
        <translation>Способ задания дна</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Input type</source>
        <translation>Формат файла</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Min depth</source>
        <translation>Мин. глубина</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cells shallower than this are not calculated</source>
        <translation>Ячейки с меньшей глубиной исключаются из расчёта</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>CFL estimate (advisory)</source>
        <translation>Оценка CFL (справочно)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Max depth</source>
        <translation>Макс. глубина</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>CFL number</source>
        <translation>Число CFL</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>This still-water estimate does not approve a calculation. The solver checks the effective grid, flow and numerical scheme.</source>
        <translation>Оценка для покоящейся воды носит справочный характер. Решатель сам проверяет фактическую сетку, течение и численную схему.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Sources</source>
        <translation>Очаги</translation>
    </message>
    <message>
        <location line="+23"/>
        <source> s</source>
        <translation> s</translation>
    </message>
    <message>
        <location line="+20"/>
        <location line="+11"/>
        <source>0 - Free wave exit</source>
        <translation>0 - Свободный выход волны</translation>
    </message>
    <message>
        <location line="-10"/>
        <location line="+11"/>
        <source>1 - Reflection</source>
        <translation>1 - Отражение</translation>
    </message>
    <message>
        <location line="-10"/>
        <location line="+11"/>
        <source>2 - Periodic</source>
        <translation>2 - Периодические</translation>
    </message>
    <message>
        <location line="-10"/>
        <location line="+11"/>
        <source>3 - Sponge layer</source>
        <translation>3 - Поглощающий слой</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+16"/>
        <source>0 - Uniform</source>
        <translation>0 - Постоянный</translation>
    </message>
    <message>
        <location line="-15"/>
        <location line="+16"/>
        <source>1 - Variable</source>
        <translation>1 - Переменный</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Cartesian</source>
        <translation>Декартова</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Spherical</source>
        <translation>Сферическая</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>0 - Flat bottom</source>
        <translation>0 - Плоское дно</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>1 - From file</source>
        <translation>1 - Из файла</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>0 - Z format</source>
        <translation>0 - Формат Z</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>1 - ASC format</source>
        <translation>1 - Формат ASC</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Name</source>
        <translation>Название</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Type</source>
        <translation>Тип</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Center X</source>
        <translation>Центр X</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Center Y</source>
        <translation>Центр Y</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Radius 1</source>
        <translation>Радиус 1</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Radius 2</source>
        <translation>Радиус 2</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Angle (deg)</source>
        <translation>Угол (deg)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Type 0: ellipsoid. Centers and radii use the source coordinates of the imported scenario; angle is in degrees. Radii must be positive.</source>
        <translation>Тип 0 — эллипсоид. Центры и радиусы заданы в исходных координатах импортированного сценария, угол — в градусах. Радиусы должны быть положительными.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Add Source</source>
        <translation>Добавить очаг</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Remove Source</source>
        <translation>Удалить очаг</translation>
    </message>
    <message>
        <location line="+64"/>
        <source>%1 - Imported value</source>
        <translation>%1 - Импортированное значение</translation>
    </message>
    <message>
        <location line="+18"/>
        <source> (legacy)</source>
        <translation> (устар.)</translation>
    </message>
    <message>
        <location line="-167"/>
        <location line="+16"/>
        <location line="+37"/>
        <location line="+43"/>
        <location line="+71"/>
        <source> m</source>
        <translation> m</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The spherical solver derives metric spacing from ASC georeferencing. These legacy values are retained for export.</source>
        <translation>При расчёте в сферических координатах шаг в метрах определяется по геопривязке ASC. Эти прежние значения сохраняются для экспорта.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cartesian grid spacing in metres.</source>
        <translation>Шаг декартовой сетки в метрах.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Depth from loaded bathymetry (positive water depth, metres).</source>
        <translation>Глубина по загруженной батиметрии (положительная, в метрах).</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>No bathymetry loaded: depth is a manual assumption.</source>
        <translation>Батиметрия не загружена. Глубина задана вручную.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Spherical spacing comes from the georeferenced bathymetry; load it.</source>
        <translation>Загрузите батиметрию с геопривязкой для определения шага сферической сетки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Variable grid spacing requires solver validation.</source>
        <translation>Переменный шаг сетки проверяется решателем.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>No finite positive water depth is available.</source>
        <translation>Нет конечных положительных значений глубины.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Positive Cartesian grid spacing is required.</source>
        <translation>Шаг декартовой сетки должен быть положительным.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Unavailable: %1</source>
        <translation>Недоступно: %1</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Unavailable: non-finite estimate.</source>
        <translation>Недоступно: оценка не является конечным числом.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>  (estimate)</source>
        <translation>  (оценка)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>  (estimate at or above 1)</source>
        <translation>  (оценка — 1 или больше)</translation>
    </message>
    <message>
        <location line="+47"/>
        <source>Enter a complete number; use a dot as the decimal separator.</source>
        <translation>Введите число целиком. Десятичный разделитель — точка.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The source parameters are invalid.</source>
        <translation>Неверные параметры очага.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Source %1, %2: %3 Previous value restored.</source>
        <translation>Очаг %1, %2: %3 Прежнее значение восстановлено.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Source_%1</source>
        <translation>Source_%1</translation>
    </message>
</context>
<context>
    <name>ParameterSet</name>
    <message>
        <location filename="../src/model/ParameterSet.cpp" line="+45"/>
        <source>Parameters file must contain valid UTF-8 text.</source>
        <translation>Файл параметров должен содержать текст в кодировке UTF-8.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Parameters file contains whitespace unsupported by the core parser.</source>
        <translation>Файл параметров содержит пробельные символы, которые не поддерживает средство чтения.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Parameters file is empty.</source>
        <translation>Файл параметров пуст.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Unsupported parameters format version: %1</source>
        <translation>Версия формата файла параметров %1 не поддерживается.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Parameters file is missing header, grid, or bathymetry records.</source>
        <translation>В файле параметров отсутствуют заголовок, параметры сетки или батиметрии.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Invalid header or grid field count.</source>
        <translation>Неверное число полей в заголовке или параметрах сетки.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Invalid %1: &apos;%2&apos;.</source>
        <translation>Недопустимое значение «%2» (%1).</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>header field %1</source>
        <translation>поле заголовка %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Subgrid count must be positive; implicit core fallback is not imported.</source>
        <translation>Число подсеток должно быть положительным. При импорте требуется явное значение.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>grid field %1</source>
        <translation>поле расчётной сетки %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>source count</source>
        <translation>число очагов</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Source count cannot be negative.</source>
        <translation>Число очагов не может быть отрицательным.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Invalid bathymetry field count.</source>
        <translation>Неверное число полей батиметрии.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>bathymetry field %1</source>
        <translation>поле батиметрии %1</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Source count does not match the number of complete source records.</source>
        <translation>Заданное число очагов не совпадает с числом полных записей о них.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Source %1 must contain exactly seven fields.</source>
        <translation>Запись об очаге %1 должна содержать ровно семь полей.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Source %1: only ellipsoidal source type 0 is supported by the core parser.</source>
        <translation>Очаг %1: поддерживается только эллипсоидальный очаг типа 0.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>source %1 field %2</source>
        <translation>поле %2 очага %1</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Cannot open &apos;%1&apos;: %2</source>
        <translation>Не удалось открыть «%1»: %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+3"/>
        <location line="+142"/>
        <source>Parameters file exceeds the 16 MiB size limit.</source>
        <translation>Размер файла параметров превышает 16 MiB.</translation>
    </message>
    <message>
        <location line="-140"/>
        <source>Cannot read &apos;%1&apos;: %2</source>
        <translation>Не удалось прочитать «%1»: %2</translation>
    </message>
    <message>
        <location line="+32"/>
        <source>Core returned an unsupported source type.</source>
        <translation>Средство чтения вернуло неподдерживаемый тип очага.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Cannot parse &apos;%1&apos;: %2</source>
        <translation>Не удалось обработать содержимое «%1»: %2</translation>
    </message>
    <message>
        <location line="+98"/>
        <source>Cannot save &apos;%1&apos;: %2</source>
        <translation>Не удалось сохранить «%1»: %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cannot write &apos;%1&apos;: %2</source>
        <translation>Не удалось записать «%1»: %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cannot replace &apos;%1&apos;: %2</source>
        <translation>Не удалось заменить «%1»: %2</translation>
    </message>
</context>
<context>
    <name>PreparedDomainInspector</name>
    <message>
        <location filename="../src/ui/PreparedDomainInspector.cpp" line="+47"/>
        <source>Level</source>
        <translation>Уровень</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Parent</source>
        <translation>Родительская сетка</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Ratio</source>
        <translation>Коэффициент</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Step [m]</source>
        <translation>Шаг [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Parent crop (row, column; rows × columns)</source>
        <translation>Обрезка в родительской сетке (строка, столбец, строк × столбцов)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Rows × columns</source>
        <translation>Строк × столбцов</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cells</source>
        <translation>Ячейки</translation>
    </message>
    <message>
        <location line="+78"/>
        <source>source units</source>
        <translation>единицы источника</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>declared m</source>
        <translation>заявленные m</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Choose a source raster.</source>
        <translation>Выберите исходный растр.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The source raster does not exist.</source>
        <translation>Исходный растр не существует.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Declare the existing Cartesian CRS and vertical datum; no reprojection is performed.</source>
        <translation>Укажите декартову систему координат и систему высот источника. Перепроецирование не выполняется.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Source snapshot: %1; %2 rows × %3 columns; spacing %4 %5; %6 invalid / NODATA cells in the whole input.</source>
        <translation>Снимок источника %1. Строк и столбцов: %2 × %3. Шаг: %4 %5. Недопустимых ячеек и ячеек NODATA во всём растре: %6.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Source vertical values: %1 → elevations positive upward [m].</source>
        <translation>Значения по вертикали: %1 → отметки [m], ось направлена вверх.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The source has no grid registration. Set lower-left coordinates and cell size.</source>
        <translation>У исходного растра нет привязки. Задайте координаты нижнего левого угла и размер ячейки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Crop lies outside the checked source dimensions.</source>
        <translation>Область обрезки выходит за проверенные границы источника.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Selected crop contains %1 invalid / NODATA cells; preparation requires every selected cell to be valid. First: row %2, column %3 (zero-based).</source>
        <translation>В обрезанной области %1 недопустимых ячеек или ячеек NODATA. Для подготовки нужны допустимые значения во всех ячейках. Первая такая ячейка: строка %2, столбец %3 (нумерация с нуля).</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Selected terrain quality: all %1 source cells valid; elevation %2 … %3 m.</source>
        <translation>Все %1 исходных ячеек в выбранной области допустимы. Отметки от %2 до %3 m.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Source dimensions, registration and selected NODATA are unchecked. Use Check source and inspect; no output files or solver are needed.</source>
        <translation>Размеры, привязка и значения NODATA в выбранной области ещё не проверены. Нажмите «Проверить источник» и изучите результат. Выходные файлы и решатель для этого не нужны.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Crop: row %1, column %2; %3 rows × %4 columns (zero-based, northern row first).</source>
        <translation>Обрезка: строка %1, столбец %2. Строк и столбцов: %3 × %4 (нумерация с нуля, первая строка северная).</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Crop: complete source raster.</source>
        <translation>Обрезка: весь исходный растр.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Root estimate: %1 rows × %2 columns = %3 cells; refinement ×%4%5.</source>
        <translation>Оценка корневой сетки: %1 × %2 (строк × столбцов), всего %3 ячеек, измельчение ×%4%5.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>; spacing %1 m</source>
        <translation>, шаг %1 m</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared root exceeds the 1,000,000-cell budget.</source>
        <translation>Подготовленная корневая сетка превышает предел в 1 000 000 ячеек.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Selected bounds: X %1 … %2; Y %3 … %4 [%5].</source>
        <translation>Выбранные границы: X %1 … %2, Y %3 … %4 [%5].</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Hierarchy / adaptation: %1</source>
        <translation>Иерархия и адаптация: %1</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Grid budget: %1 / 1,000,000 stored cells across %2 levels; elevation arrays about %3 MiB (excludes masks, parser, mesh and file buffers).</source>
        <translation>Суммарно %1 из 1 000 000 ячеек на %2 уровнях. Массивы отметок занимают около %3 MiB без учёта масок, чтения данных, треугольной сетки и файловых буферов.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Root plus child grids exceeds the shared 1,000,000-cell budget.</source>
        <translation>Корневая и вложенные сетки вместе превышают предел в 1 000 000 ячеек.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Mesh budget: %1 initial triangles / %2 maximum%3.</source>
        <translation>Треугольники: %1 в исходной сетке, предел %2%3.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>; adaptive final count is established during generation (up to %1 passes)</source>
        <translation>, итоговое число определяется при построении (до %1 проходов)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The initial mesh exceeds the triangle budget; reduce root refinement/crop or raise the adaptive limit.</source>
        <translation>В начальной сетке слишком много треугольников. Уменьшите область обрезки или степень измельчения корневой сетки либо увеличьте предел адаптации.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Initial mesh vertices: %1; generator limits: 2,000,000 vertices and 256 MiB mesh file. Final adaptive size is data-dependent.</source>
        <translation>Вершин в начальной треугольной сетке: %1. Пределы построения: 2 000 000 вершин и 256 MiB для файла сетки. Итоговый размер после адаптации зависит от данных.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Grid refinement repeats parent-cell elevations; it adds no terrain measurements.</source>
        <translation>При измельчении сетки отметка исходной ячейки копируется в новые. Дополнительных измерений рельефа нет.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source read limits: 256 MiB and 16,000,000 cells. Geometry inspection is independent of solver availability.</source>
        <translation>Пределы чтения источника: 256 MiB и 16 000 000 ячеек. Решатель для проверки геометрии не требуется.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Choose a new output folder inside an existing parent folder.</source>
        <translation>Выберите новую папку внутри существующей папки.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Verified prepared package: grid / hierarchy / mesh bytes and geometry passed the shared readers. Select a level to highlight it.</source>
        <translation>Пакет проверен. Файлы сеток и их геометрия успешно прочитаны. Выберите уровень, чтобы подсветить его.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Geometry preflight passed for the checked source snapshot. Prepare performs all checks again before publishing.</source>
        <translation>Предварительная проверка геометрии снимка источника пройдена. При подготовке все проверки выполняются повторно перед записью результата.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Authoring estimates — preparation admission is still required.</source>
        <translation>Предварительные оценки. Пакет ещё предстоит подготовить и проверить.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>ERROR: %1</source>
        <translation>ОШИБКА: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>NOTE: %1</source>
        <translation>ПРИМЕЧАНИЕ: %1</translation>
    </message>
    <message>
        <location line="+12"/>
        <location line="+3"/>
        <location line="+1"/>
        <source>unchecked</source>
        <translation>не проверено</translation>
    </message>
    <message>
        <location line="-3"/>
        <source>complete root</source>
        <translation>вся корневая сетка</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>%1, %2; %3 × %4</source>
        <translation>%1, %2; %3 × %4</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>%1 × %2</source>
        <translation>%1 × %2</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Verified prepared grid</source>
        <translation>Подготовленная сетка проверена</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Authoring estimate; not generated yet</source>
        <translation>Предварительная оценка. Сетка ещё не построена</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Verified mesh: %1 vertices; %2 triangles; %3 outer boundary edges; minimum triangle area %4 m².
Defined Gmsh tags: 1 bottom (south), 2 right (east), 3 top (north), 4 left (west); 5 domain (surface). These are geometry tags; the simulation profile selects the supported boundary condition.</source>
        <translation>Треугольная сетка проверена. Вершин: %1, треугольников: %2, рёбер внешней границы: %3. Минимальная площадь треугольника: %4 m².
Метки Gmsh: 1 — низ (юг), 2 — правая сторона (восток), 3 — верх (север), 4 — левая сторона (запад), 5 — расчётная область (поверхность). Метки задают геометрию, а граничное условие выбирается в профиле расчёта.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>
Adaptation: %1 passes; %2 marked elements; %3 split edges; requested targets satisfied: %4.</source>
        <translation>
Адаптация: проходов %1, отмеченных элементов %2, разбитых рёбер %3. Целевые параметры достигнуты: %4.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>yes</source>
        <translation>да</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>no</source>
        <translation>нет</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Verified package has no triangular mesh.</source>
        <translation>В проверенном пакете нет треугольной сетки.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Mesh quality and boundary tags are displayed after preparation and shared-reader verification. Preview retains at most 100 × 100 terrain samples and 24,000 mesh edges.</source>
        <translation>Качество сетки и метки границ отображаются после подготовки и проверки файлов. На схеме показано не более 100 × 100 отсчётов рельефа и 24 000 рёбер сетки.</translation>
    </message>
</context>
<context>
    <name>ProfileTool</name>
    <message>
        <location filename="../src/ui/ProfileTool.cpp" line="+56"/>
        <source>Mode:</source>
        <translation>Режим:</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+125"/>
        <location line="+52"/>
        <location line="+113"/>
        <source>Row</source>
        <translation>Строка</translation>
    </message>
    <message>
        <location line="-290"/>
        <location line="+125"/>
        <location line="+52"/>
        <source>Column</source>
        <translation>Столбец</translation>
    </message>
    <message>
        <location line="-172"/>
        <source>Index:</source>
        <translation>Индекс:</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Variable:</source>
        <translation>Величина:</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>D (bathymetry)</source>
        <translation>D (батиметрия)</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+64"/>
        <location line="+12"/>
        <source>Selected result</source>
        <translation>Выбранный результат</translation>
    </message>
    <message>
        <location line="-68"/>
        <source>Export</source>
        <translation>Экспорт</translation>
    </message>
    <message>
        <location line="+69"/>
        <source>Selected result [%1]</source>
        <translation>Выбранный результат [%1]</translation>
    </message>
    <message>
        <location line="+32"/>
        <source>%1 %2</source>
        <translation>%1 %2</translation>
    </message>
    <message>
        <location line="+20"/>
        <location line="+15"/>
        <source>A finite, nonempty displayed profile is required.</source>
        <translation>Для экспорта нужен непустой профиль с конечными значениями.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Choose a PNG, SVG, or PDF graph filename.</source>
        <translation>Укажите имя файла графика с расширением PNG, SVG или PDF.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Export displayed profile</source>
        <translation>Экспорт текущего профиля</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Profile export failed</source>
        <translation>Ошибка экспорта профиля</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>Inundation support masks are unavailable for the selected field.</source>
        <translation>Для выбранного поля недоступны маски затопления.</translation>
    </message>
    <message>
        <location line="+48"/>
        <source>Bathymetry</source>
        <translation>Батиметрия</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The selected row or column has no observed inundation values.</source>
        <translation>В выбранной строке или столбце нет данных о затоплении.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1 | %2 %3: %4 points, range [%5, %6] %7</source>
        <translation>%1 | %2 %3: точек — %4, диапазон [%5, %6] %7</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Selected result unavailable</source>
        <translation>Выбранный результат недоступен</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Col</source>
        <translation>Столбец</translation>
    </message>
</context>
<context>
    <name>ProfilesDialog</name>
    <message>
        <location filename="../src/assistant/AssistantDock.cpp" line="-782"/>
        <source>Assistant connections</source>
        <translation>Подключения ассистента</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>New</source>
        <translation>Новое</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Delete</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Claude Code: your Claude subscription</source>
        <translation>Claude Code: подписка Claude</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Codex: your ChatGPT subscription</source>
        <translation>Codex: подписка ChatGPT</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Model server: cloud with a key, or local</source>
        <translation>Сервер модели: облачный с ключом или локальный</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>found automatically</source>
        <translation>поиск автоматически</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Default</source>
        <translation>По умолчанию</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>low</source>
        <translation>Низкая</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>medium</source>
        <translation>Средняя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>high</source>
        <translation>Высокая</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>xhigh</source>
        <translation>Очень высокая</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>An OpenAI-compatible server: a cloud service over HTTPS, or a local server on this computer (http://127.0.0.1:&lt;port&gt;/v1).</source>
        <translation>Сервер с OpenAI-совместимым API: облачный сервис по HTTPS или локальный сервер (http://127.0.0.1:&lt;port&gt;/v1).</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Kept in the Windows Credential Manager of your account, never in files or logs. Leave empty to keep the stored key; local servers need none.</source>
        <translation>Ключ хранится в диспетчере учётных данных Windows для вашей учётной записи, без записи в файлы и журналы. Пустое поле оставляет сохранённый ключ. Для локального сервера ключ не нужен.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source> s</source>
        <translation> s</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Name</source>
        <translation>Название</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Type</source>
        <translation>Тип</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Server address</source>
        <translation>Адрес сервера</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Model</source>
        <translation>Модель</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>API key</source>
        <translation>Ключ API</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Program</source>
        <translation>Программа</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Reasoning effort</source>
        <translation>Глубина рассуждений</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time limit</source>
        <translation>Ограничение по времени</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Connection %1</source>
        <translation>Подключение %1</translation>
    </message>
    <message>
        <location line="+57"/>
        <source>entered; kept when you press OK</source>
        <translation>введён, сохранится при нажатии OK</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>stored; type to replace</source>
        <translation>сохранён, введите новый для замены</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>none</source>
        <translation>нет</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>empty: Claude Code&apos;s default, e.g. claude-sonnet-5-5</source>
        <translation>пусто — модель Claude Code по умолчанию, например claude-sonnet-5-5</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>empty: Codex&apos;s default, e.g. gpt-6.2-sol</source>
        <translation>пусто — модель Codex по умолчанию, например gpt-6.2-sol</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>claude.exe, or claude.cmd of npm; empty finds the installed Claude Code.</source>
        <translation>Файл claude.exe или claude.cmd из npm. Если поле пусто, программа найдёт установленный Claude Code.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>codex.cmd of npm, codex.js or codex.exe; empty finds the installed Codex CLI.</source>
        <translation>Файл codex.cmd из npm, codex.js или codex.exe. Если поле пусто, программа найдёт установленный Codex CLI.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>An OpenAI-compatible server: a cloud service over HTTPS with its API key, or a model server on this computer (Ollama, LM Studio, llama.cpp) without a key.</source>
        <translation>Сервер с OpenAI-совместимым API: облачный сервис по HTTPS с ключом API либо локальный сервер (Ollama, LM Studio, llama.cpp) без ключа.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Uses Claude Code on this computer and the Claude account signed in there: no API key.</source>
        <translation>Используется установленный Claude Code и учётная запись Claude, под которой выполнен вход. Ключ API не требуется.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Uses Codex CLI on this computer and the ChatGPT account signed in there: no API key.</source>
        <translation>Используется установленный Codex CLI и учётная запись ChatGPT, под которой выполнен вход. Ключ API не требуется.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Found: %1</source>
        <translation>Найдено: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Not found. Install it with &quot;npm install -g @anthropic-ai/claude-code&quot; and run &quot;claude&quot; once to sign in.</source>
        <translation>Claude Code не найден. Установите его командой «npm install -g @anthropic-ai/claude-code» и запустите «claude», чтобы войти в учётную запись.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Not found. Install it with &quot;npm install -g @openai/codex&quot; and run &quot;codex login&quot;.</source>
        <translation>Codex не найден. Установите его командой «npm install -g @openai/codex» и выполните «codex login».</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Give the connection a name.</source>
        <translation>Укажите название подключения.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The program %1 does not exist.</source>
        <translation>Программа %1 не найдена.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The server address must use https, or http on this computer (127.0.0.1).</source>
        <translation>Укажите адрес сервера по HTTPS. Для локального адреса (127.0.0.1) допустим HTTP.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Name the model, e.g. gpt-4.1-mini.</source>
        <translation>Укажите модель, например gpt-4.1-mini.</translation>
    </message>
</context>
<context>
    <name>Project</name>
    <message>
        <location filename="../src/model/Project.cpp" line="+189"/>
        <source>Parameters could not be loaded from %1: %2. Repair the parameter file before saving or running this project.</source>
        <translation>Не удалось загрузить параметры из %1: %2. Исправьте файл параметров перед сохранением проекта или запуском расчёта.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Bathymetry could not be loaded from %1: %2. Select a replacement file.</source>
        <translation>Не удалось загрузить батиметрию из %1: %2. Выберите другой файл.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Bathymetry has not finished loading: %1.</source>
        <translation>Загрузка батиметрии ещё не завершена: %1.</translation>
    </message>
    <message>
        <location line="+222"/>
        <source>Shared scenario sources require a retained compound authoring transaction.</source>
        <translation>Для изменения общих источников сценария требуется составная операция с сохранением доступа к файлам.</translation>
    </message>
    <message>
        <location line="+29"/>
        <source>Parameter publication was superseded by another project operation.</source>
        <translation>Обновление параметров прервано другой операцией проекта.</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Terrain publication was superseded or needs a shared authoring transaction.</source>
        <translation>Обновление рельефа прервано или требует совместного изменения сценария.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Terrain publication changed during source retention.</source>
        <translation>Рельеф изменился при закреплении источника.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The terrain publication counter is exhausted. Reopen the project.</source>
        <translation>Счётчик обновлений рельефа исчерпан. Откройте проект заново.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Terrain publication was superseded during its expected source transition.</source>
        <translation>Обновление рельефа прервано при смене источника.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Terrain publication was superseded by a history receiver.</source>
        <translation>Обновление рельефа прервано обработчиком истории.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Terrain publication was superseded by a layer receiver.</source>
        <translation>Обновление рельефа прервано обработчиком слоя.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Terrain publication was superseded by a dirty-state receiver.</source>
        <translation>Обновление рельефа прервано обработчиком несохранённых изменений.</translation>
    </message>
    <message>
        <location line="+233"/>
        <source>The layer or the map window does not exist.</source>
        <translation>Слой или окно карты не существует.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>The field is not loaded yet.</source>
        <translation>Поле ещё не загружено.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The layer is not in this map window.</source>
        <translation>Этого слоя нет в окне карты.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>No other map window shows this quantity.</source>
        <translation>Ни в одном другом окне карты нет этой величины.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The fields of this quantity are not loaded yet.</source>
        <translation>Поля этой величины ещё не загружены.</translation>
    </message>
    <message>
        <location line="+110"/>
        <source>Wait for the current model switch to finish.</source>
        <translation>Дождитесь завершения переключения модели.</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+54"/>
        <location line="+55"/>
        <source>The model no longer exists.</source>
        <translation>Модель больше не существует.</translation>
    </message>
    <message>
        <location line="-88"/>
        <source>Choose a folder in Models.</source>
        <translation>Выберите папку в разделе «Модели».</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>%1 (copy)</source>
        <translation>%1 (копия)</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Enter a model name of 1 to 256 characters.</source>
        <translation>Введите имя модели длиной от 1 до 256 символов.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>A model with that name already exists.</source>
        <translation>Модель с таким именем уже существует.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>The project must keep at least one model.</source>
        <translation>В проекте должна остаться хотя бы одна модель.</translation>
    </message>
    <message>
        <location line="+160"/>
        <location line="+46"/>
        <location line="+61"/>
        <source>Workspace view does not exist.</source>
        <translation>Окно карты не существует.</translation>
    </message>
    <message>
        <location line="+125"/>
        <source>Terrain authoring changed; asynchronous source admission is required.</source>
        <translation>Рельеф изменился. Требуется асинхронно проверить источник.</translation>
    </message>
    <message>
        <location line="+70"/>
        <source>Terrain history changed; asynchronous source admission is required.</source>
        <translation>История рельефа изменилась. Требуется асинхронно проверить источник.</translation>
    </message>
    <message>
        <location line="+99"/>
        <source>Choose a data type and enter a folder name.</source>
        <translation>Выберите тип данных и введите имя папки.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Enter a name for an existing folder.</source>
        <translation>Введите имя существующей папки.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>The folder no longer exists.</source>
        <translation>Папки больше нет.</translation>
    </message>
    <message>
        <location line="+42"/>
        <source>Objects can only be moved between folders of their own data type.</source>
        <translation>Объекты можно перемещать только внутри раздела их типа.</translation>
    </message>
    <message>
        <location line="+167"/>
        <source>The computational mesh description has no path.</source>
        <translation>Не указан путь к описанию расчётной сетки.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Subdomain boundaries</source>
        <translation>Границы подобластей</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Field on the unstructured mesh</source>
        <translation>Поле на неструктурированной сетке</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Unstructured mesh</source>
        <translation>Неструктурированная сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Structured grid</source>
        <translation>Структурированная сетка</translation>
    </message>
    <message>
        <location line="+123"/>
        <source>Result package loading was cancelled.</source>
        <translation>Загрузка пакета результатов отменена.</translation>
    </message>
    <message>
        <location line="+28"/>
        <location line="+195"/>
        <source>Install the Project runtime owner before asynchronous loading; closing Projects refuse new I/O.</source>
        <translation>Перед асинхронной загрузкой зарегистрируйте владельца операций проекта. При закрытии проекта новые операции ввода-вывода недоступны.</translation>
    </message>
    <message>
        <location line="-181"/>
        <source>Expected result manifest checksum is invalid.</source>
        <translation>Ожидаемая контрольная сумма манифеста результатов недействительна.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+60"/>
        <source>Result package run id does not match the requested run.</source>
        <translation>Идентификатор расчёта в пакете результатов не совпадает с запрошенным.</translation>
    </message>
    <message>
        <location line="-58"/>
        <source>Cached result package differs from the recorded solver result.</source>
        <translation>Пакет результатов в кэше отличается от сохранённого результата решателя.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>This package is already loading without the required solver-result checksum or for another manifest.</source>
        <translation>Этот пакет уже загружается без нужной контрольной суммы результата решателя или по другому манифесту.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>This package is already loading for a different run id.</source>
        <translation>Этот пакет уже загружается для другого расчёта.</translation>
    </message>
    <message>
        <location line="+60"/>
        <source>Admitted result package differs from the requested run or recorded solver manifest.</source>
        <translation>Проверенный пакет результатов не соответствует запрошенному расчёту или сохранённому манифесту решателя.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Result package loading failed.</source>
        <translation>Не удалось загрузить пакет результатов.</translation>
    </message>
    <message>
        <location line="+60"/>
        <source>Result frame loading was cancelled.</source>
        <translation>Загрузка кадра результата отменена.</translation>
    </message>
    <message>
        <location line="+34"/>
        <source>The result package must finish loading before its frames are requested.</source>
        <translation>Дождитесь загрузки пакета результатов перед запросом кадров.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The requested frame is not indexed in this result package.</source>
        <translation>Запрошенного кадра нет в индексе пакета результатов.</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>The result package changed while its frame was loading.</source>
        <translation>Пакет результатов изменился во время загрузки кадра.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Result frame loading failed.</source>
        <translation>Не удалось загрузить кадр результата.</translation>
    </message>
    <message>
        <location filename="../src/model/ProjectIoRuntimeBinding.cpp" line="+41"/>
        <source>Model repair was superseded or needs a shared authoring transaction.</source>
        <translation>Восстановление модели прервано или требует совместного изменения сценария.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Parameter restore was superseded by another project operation.</source>
        <translation>Восстановление параметров прервано другой операцией проекта.</translation>
    </message>
    <message>
        <location line="+47"/>
        <source>Install the exact registered Project/runtime owners before admitting asynchronous source work.</source>
        <translation>Перед асинхронной работой с источниками подключите зарегистрированных владельцев проекта и операций.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>A Project runtime owner cannot replace existing or unregistered pending I/O. Close the current operation first.</source>
        <translation>Владелец операций проекта не может принять уже начатый или незарегистрированный ввод-вывод. Сначала завершите текущую операцию.</translation>
    </message>
</context>
<context>
    <name>ProjectArchive</name>
    <message>
        <location filename="../src/model/ProjectArchive.cpp" line="+590"/>
        <location line="+15"/>
        <location line="+8"/>
        <location line="+13"/>
        <location line="+34"/>
        <location line="+45"/>
        <location line="+16"/>
        <location line="+13"/>
        <location line="+13"/>
        <location line="+6"/>
        <source>Project open cancelled.</source>
        <translation>Открытие проекта отменено.</translation>
    </message>
    <message>
        <location line="-157"/>
        <source>Project archive is unavailable, unsafe or oversized.</source>
        <translation>Архив проекта недоступен, небезопасен или превышает допустимый размер.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cannot open project archive %1: %2</source>
        <translation>Не удалось открыть архив проекта %1: %2</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Cannot read project archive.</source>
        <translation>Не удалось прочитать архив проекта.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Project ZIP headers are corrupt or exceed the bounded allocation budget.</source>
        <translation>Заголовки ZIP-архива проекта повреждены или превышают лимит выделяемой памяти.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Project archive file count exceeds supported limits.</source>
        <translation>Количество файлов в архиве проекта выходит за допустимые пределы.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Project archive contains unsupported file metadata.</source>
        <translation>Архив проекта содержит файлы с неподдерживаемыми метаданными.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Project archive contains an unsafe, ambiguous or inconsistent path.</source>
        <translation>Архив проекта содержит небезопасный, неоднозначный или противоречивый путь.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Project archive exceeds the declared uncompressed byte limits.</source>
        <translation>Размер файлов архива проекта после распаковки превышает допустимый предел.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Project archive is missing its manifest or workspace.</source>
        <translation>В архиве проекта отсутствует манифест или рабочая область.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Project manifest CRC or decompression verification failed.</source>
        <translation>Не удалось проверить CRC или распаковать манифест проекта.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Project manifest format, version or storage mode is unsupported.</source>
        <translation>Формат, версия или режим хранения в манифесте проекта не поддерживается.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Project manifest does not bind every archive file exactly once.</source>
        <translation>Каждый файл архива должен быть указан в манифесте проекта ровно один раз.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Project manifest contains an invalid or ambiguous file binding.</source>
        <translation>Манифест проекта содержит недопустимую или неоднозначную привязку файла.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Persistent project cache directory is unavailable or unsafe.</source>
        <translation>Каталог постоянного кеша проекта недоступен или небезопасен.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Cannot create a confined project asset directory.</source>
        <translation>Не удалось создать каталог для файлов внутри распакованного проекта.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cannot extract project asset %1: %2</source>
        <translation>Не удалось извлечь файл проекта %1: %2</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Insufficient free space to extract the project and preserve its 64 MiB reserve.</source>
        <translation>Недостаточно места для распаковки проекта с сохранением резерва в 64 МиБ.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Project asset CRC, size or SHA-256 verification failed: %1</source>
        <translation>Не удалось проверить CRC, размер или SHA-256 файла проекта: %1</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Project archive changed during loading.</source>
        <translation>Архив проекта изменился во время загрузки.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+13"/>
        <source>Cannot retain the verified project manifest.</source>
        <translation>Не удалось сохранить проверенный манифест проекта.</translation>
    </message>
    <message>
        <location line="-2"/>
        <source>Insufficient free space to retain the project manifest and preserve its 64 MiB reserve.</source>
        <translation>Недостаточно места для сохранения манифеста проекта и резерва в 64 МиБ.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Insufficient free space to publish the project mount and preserve its 64 MiB reserve.</source>
        <translation>Недостаточно места для подключения распакованного проекта с сохранением резерва в 64 МиБ.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Project open failed: %1</source>
        <translation>Не удалось открыть проект: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Project open failed while processing archive metadata or resource limits.</source>
        <translation>Не удалось открыть проект при обработке метаданных архива или проверке ограничений ресурсов.</translation>
    </message>
</context>
<context>
    <name>ProjectAssetPromotion</name>
    <message>
        <location filename="../src/model/ProjectAssetPromotion.cpp" line="+42"/>
        <source>Promotion requires an absolute path.</source>
        <translation>Для переноса файлов укажите абсолютный путь.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The promotion destination is read-only.</source>
        <translation>Путь назначения доступен только для чтения.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Promotion does not read or write secret paths.</source>
        <translation>При переносе нельзя читать или записывать файлы с секретными данными.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Promotion refuses linked paths.</source>
        <translation>Путь для переноса файлов проходит через символическую ссылку или точку соединения каталогов.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Promotion path exceeds its ancestry limit.</source>
        <translation>Путь для переноса файлов содержит слишком много вложенных папок.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+87"/>
        <source>Asset promotion cancelled.</source>
        <translation>Перенос файлов отменён.</translation>
    </message>
    <message>
        <location line="-81"/>
        <source>Insufficient free space for durable assets and the disk reserve.</source>
        <translation>На диске недостаточно места, чтобы сохранить файлы и оставить необходимый запас.</translation>
    </message>
    <message>
        <location line="+59"/>
        <source>Asset is unavailable, grew beyond its admitted size, or exceeds its existing byte budget.</source>
        <translation>Файл недоступен, стал больше зафиксированного размера или превышает допустимый объём данных.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Asset was truncated while fingerprinting.</source>
        <translation>Не удалось прочитать файл целиком при расчёте контрольной суммы.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Asset grew while fingerprinting.</source>
        <translation>Размер файла увеличился во время расчёта контрольной суммы.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Asset changed while it was fingerprinted.</source>
        <translation>Файл изменился во время расчёта контрольной суммы.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Combined durable assets exceed the 20000 entry or 16 MiB path limit.</source>
        <translation>Переносимые данные превышают предел в 20 000 файлов и папок или 16 MiB суммарно на их пути.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Combined durable assets exceed 64 GiB.</source>
        <translation>Общий размер переносимых файлов превышает 64 GiB.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Managed asset root is unavailable.</source>
        <translation>Основная папка переносимых файлов недоступна.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Asset tree contains an unsafe or duplicate path.</source>
        <translation>Среди переносимых файлов есть недопустимый или повторяющийся путь.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Asset size is unavailable.</source>
        <translation>Не удалось определить размер файла.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Asset size changed during tree collection.</source>
        <translation>Размер файла изменился во время сбора данных для переноса.</translation>
    </message>
    <message>
        <location line="+32"/>
        <source>Promotion destination parent must be an existing safe directory.</source>
        <translation>Для переноса выберите путь в существующей папке, разрешённой для записи.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>A private RunConfig cannot link to another private workspace. Save to an external location to preserve the linked assets.</source>
        <translation>RunConfig во временной рабочей папке не может ссылаться на другую временную рабочую папку. Сохраните RunConfig в другом месте, чтобы сохранить связанные файлы.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Managed RunConfig is unavailable.</source>
        <translation>Файл RunConfig из временной рабочей папки недоступен.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Managed RunConfig is unreadable or exceeds 16 MiB.</source>
        <translation>Не удалось прочитать RunConfig из временной рабочей папки или его размер превышает 16 MiB.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Managed RunConfig is not a JSON object.</source>
        <translation>Формат RunConfig во временной рабочей папке должен быть объектом JSON.</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>Cannot create owned asset directory.</source>
        <translation>Не удалось создать папку для переносимых файлов.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Cannot publish owned asset file.</source>
        <translation>Не удалось сохранить переносимый файл.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Cannot open durable asset copy.</source>
        <translation>Не удалось открыть файл для копирования.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Asset copy was truncated or failed.</source>
        <translation>Не удалось скопировать файл целиком.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Asset changed during its durable copy.</source>
        <translation>Файл изменился во время копирования.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Relocated RunConfig exceeds 16 MiB.</source>
        <translation>Размер RunConfig после переноса превышает 16 MiB.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Unique durable asset destination already exists.</source>
        <translation>Папка для переносимых файлов уже существует.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cannot create unique durable asset staging directory.</source>
        <translation>Не удалось создать отдельную временную папку для переноса файлов.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>RunConfig changed before its durable clone was published.</source>
        <translation>Файл RunConfig изменился до сохранения копии.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Managed assets changed during promotion; no referring document was published.</source>
        <translation>Файлы из временной рабочей папки изменились при переносе. Документ со ссылками на них не сохранён.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Cannot publish a complete verified durable asset generation.</source>
        <translation>Не удалось сохранить полный набор проверенных файлов.</translation>
    </message>
    <message>
        <location line="+42"/>
        <source>CLI executables must be installed outside a private project workspace.</source>
        <translation>Установите инструменты командной строки за пределами временной рабочей папки проекта.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Durable run directories must be outside a private project workspace.</source>
        <translation>Выберите для сохранения данных расчёта папки за пределами временной рабочей папки проекта.</translation>
    </message>
    <message>
        <location line="+106"/>
        <source>Registered managed references exceed the existing 20000-entry bound.</source>
        <translation>Зарегистрировано больше 20 000 ссылок на файлы во временных рабочих папках.</translation>
    </message>
    <message>
        <location line="+53"/>
        <source>Durable project asset preparation failed.</source>
        <translation>Не удалось подготовить файлы проекта для постоянного хранения.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Prepare durable inputs before staging and validating the RunConfig.</source>
        <translation>Подготовьте входные файлы для постоянного хранения перед размещением и проверкой RunConfig.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Durable run input preparation failed.</source>
        <translation>Не удалось подготовить входные файлы расчёта для постоянного хранения.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Durable scenario input preparation failed.</source>
        <translation>Не удалось подготовить входные файлы сценария для постоянного хранения.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Run input lifetime validation failed.</source>
        <translation>Не удалось проверить, что входные файлы останутся доступны для расчёта.</translation>
    </message>
</context>
<context>
    <name>ProjectMountStore</name>
    <message>
        <location filename="../src/model/ProjectMountLease.cpp" line="+188"/>
        <source>Mount metadata admission failed [reason=%1; kind=%2; state=%3; new_only=%4; metadata_bytes=%5; metadata_limit_bytes=%6%7].</source>
        <translation>Не удалось принять метаданные монтирования [reason=%1; kind=%2; state=%3; new_only=%4; metadata_bytes=%5; metadata_limit_bytes=%6%7].</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Cannot atomically write mount metadata: %1</source>
        <translation>Не удалось атомарно записать метаданные монтирования: %1</translation>
    </message>
    <message>
        <location line="+71"/>
        <source>Trusted mount-store registry is unavailable.</source>
        <translation>Доверенный реестр хранилищ монтирования недоступен.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Trusted mount registry lock is unsafe.</source>
        <translation>Файл блокировки доверенного реестра монтирования небезопасен.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+25"/>
        <source>Mount registration cancelled.</source>
        <translation>Регистрация хранилища монтирования отменена.</translation>
    </message>
    <message>
        <location line="-24"/>
        <source>Trusted mount registry is busy.</source>
        <translation>Доверенный реестр монтирования занят.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Trusted mount registry is invalid; unknown stores were preserved.</source>
        <translation>Доверенный реестр монтирования недействителен. Неизвестные хранилища сохранены.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Private mount store identity changed on disk.</source>
        <translation>Идентификатор частного хранилища монтирования на диске изменился.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>A private mount store cannot overlap another registered store.</source>
        <translation>Частное хранилище монтирования не должно пересекаться с другим зарегистрированным хранилищем.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Trusted mount registry exceeds its store limit.</source>
        <translation>В доверенном реестре превышено допустимое число хранилищ монтирования.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Trusted mount registry exceeds its byte or disk reserve limit.</source>
        <translation>Превышен допустимый размер доверенного реестра или не хватает свободного места для резерва.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cannot publish the trusted mount registry.</source>
        <translation>Не удалось опубликовать доверенный реестр монтирования.</translation>
    </message>
    <message>
        <location line="+93"/>
        <source>Mount registry lock path is unsafe.</source>
        <translation>Путь к файлу блокировки реестра монтирования небезопасен.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Mount registry is busy; retry after the other operation finishes.</source>
        <translation>Реестр монтирования занят. Повторите попытку после завершения другой операции.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+4"/>
        <location line="+187"/>
        <location line="+95"/>
        <location line="+15"/>
        <location line="+10"/>
        <location line="+125"/>
        <location line="+38"/>
        <location line="+39"/>
        <source>Mount operation cancelled.</source>
        <translation>Операция монтирования отменена.</translation>
    </message>
    <message>
        <location line="-508"/>
        <source>Mount cache base is unsafe or unavailable.</source>
        <translation>Папка кэша монтирования небезопасна или недоступна.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Private mount store is unavailable.</source>
        <translation>Частное хранилище монтирования недоступно.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Trusted mount registry is invalid; existing data was preserved.</source>
        <translation>Доверенный реестр монтирования недействителен. Существующие данные сохранены.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Unmarked mount store is preserved; choose another cache base.</source>
        <translation>Хранилище монтирования без маркера сохранено. Выберите другую папку кэша.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Mount store marker is unregistered or invalid; existing data was preserved.</source>
        <translation>Маркер хранилища монтирования не зарегистрирован или недействителен. Существующие данные сохранены.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Mount store subdirectory is unsafe or unavailable.</source>
        <translation>Вложенная папка хранилища монтирования небезопасна или недоступна.</translation>
    </message>
    <message>
        <location line="+43"/>
        <source>The operating system cannot establish this process creation identity.</source>
        <translation>Операционная система не может подтвердить идентификатор запуска этого процесса.</translation>
    </message>
    <message>
        <location line="+116"/>
        <source>Managed payload directory is unsafe or unavailable.</source>
        <translation>Папка данных управляемой рабочей области небезопасна или недоступна.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Managed workspace contains unsafe entries or exceeds its traversal limit.</source>
        <translation>Управляемая рабочая область содержит небезопасные записи или превышает ограничение обхода.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Managed workspace cleanup exceeds its path-memory limit.</source>
        <translation>Превышен лимит памяти для хранения путей при очистке управляемой рабочей области.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Managed workspace exceeds its payload byte limit.</source>
        <translation>Превышен допустимый объём данных управляемой рабочей области.</translation>
    </message>
    <message>
        <location line="+56"/>
        <source>Refusing to retire an unconfined workspace.</source>
        <translation>Удаление рабочей области за пределами хранилища запрещено.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cannot atomically retire an unused mount workspace.</source>
        <translation>Не удалось атомарно переместить неиспользуемую рабочую область монтирования для удаления.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Mount lease count exceeds its bounded registry limit.</source>
        <translation>Превышено допустимое число записей об аренде монтирования.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Mount workspace registry exceeds its bounded limit.</source>
        <translation>Превышен лимит записей реестра рабочих областей монтирования.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Mount trash registry exceeds its bounded limit.</source>
        <translation>Превышен лимит записей реестра удаляемых рабочих областей монтирования.</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Mount path is not a permitted input.</source>
        <translation>Этот путь монтирования нельзя использовать как входные данные.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Trusted mount registry is unreadable or invalid.</source>
        <translation>Не удалось прочитать доверенный реестр монтирования или реестр недействителен.</translation>
    </message>
    <message>
        <location line="+15"/>
        <location line="+55"/>
        <source>Mount path exceeds its ancestor limit.</source>
        <translation>В пути монтирования слишком много уровней вложенности.</translation>
    </message>
    <message>
        <location line="-53"/>
        <source>Trusted mount registry is missing for a marked store.</source>
        <translation>Хранилище имеет маркер, но отсутствует в доверенном реестре монтирования.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Mount administration paths are not payload inputs.</source>
        <translation>Служебные пути монтирования нельзя использовать как входные данные.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Managed workspace has an invalid identifier.</source>
        <translation>У управляемой рабочей области недопустимый идентификатор.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Managed workspace is unsafe, expired, pending or has an invalid marker.</source>
        <translation>Управляемая рабочая область небезопасна, просрочена, ожидает проверки или имеет недействительный маркер.</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>An alias into a managed workspace is not a permitted path.</source>
        <translation>Ссылку на управляемую рабочую область нельзя использовать как путь.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Mount registry exceeds its workspace limit.</source>
        <translation>В реестре монтирования превышено допустимое число рабочих областей.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Mount quota accounting overflows.</source>
        <translation>При расчёте квоты монтирования произошло переполнение.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Private mount source identity, codec or payload limit is invalid.</source>
        <translation>Недопустимый идентификатор источника, кодек или предел объёма данных частного монтирования.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Mount registry is unavailable.</source>
        <translation>Реестр монтирования недоступен.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Private mount cache quota is exhausted; close unused projects or increase its budget.</source>
        <translation>Квота кэша частного монтирования исчерпана. Закройте неиспользуемые проекты или увеличьте квоту.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Private mount requires payload space and a 64 MiB disk reserve.</source>
        <translation>Для частного монтирования нужно место для данных и 64 МиБ дискового резерва.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cannot establish a safe process creation identity for this mount.</source>
        <translation>Не удалось подтвердить идентификатор запуска процесса для этого монтирования.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cannot create an independent private mount directory.</source>
        <translation>Не удалось создать отдельную папку частного монтирования.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>Cannot create the private payload and lease directories.</source>
        <translation>Не удалось создать папки для данных и записей об аренде частного монтирования.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Private mount creation failed; existing workspaces were preserved.</source>
        <translation>Не удалось создать частное монтирование. Существующие рабочие области сохранены.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Mount publication cancelled or has no lease.</source>
        <translation>Публикация монтирования отменена или отсутствует действующая аренда.</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+34"/>
        <location line="+28"/>
        <location line="+11"/>
        <source>Mount registry marker changed or is invalid.</source>
        <translation>Маркер реестра монтирования изменился или недействителен.</translation>
    </message>
    <message>
        <location line="-67"/>
        <source>Private mount publication has an invalid owner or marker.</source>
        <translation>У публикуемого частного монтирования недействительный владелец или маркер.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Private mount payload exceeded its reserved byte count.</source>
        <translation>Данные частного монтирования превысили зарезервированный объём.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Mount publication cancelled.</source>
        <translation>Публикация монтирования отменена.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Private mount publication failed.</source>
        <translation>Не удалось опубликовать частное монтирование.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Managed path classification failed.</source>
        <translation>Не удалось определить тип управляемого пути.</translation>
    </message>
    <message>
        <location line="+7"/>
        <location line="+19"/>
        <source>Mount retain operation cancelled.</source>
        <translation>Операция удержания монтирования отменена.</translation>
    </message>
    <message>
        <location line="-15"/>
        <source>Managed mount lease storage is read-only or unsafe.</source>
        <translation>Хранилище записей об аренде монтирования доступно только для чтения или небезопасно.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Managed workspace expired before its lease could be retained.</source>
        <translation>Срок действия управляемой рабочей области истёк до удержания её аренды.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Managed workspace has too many lease records.</source>
        <translation>У управляемой рабочей области слишком много записей об аренде.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Managed workspace retain failed.</source>
        <translation>Не удалось удержать управляемую рабочую область.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Mount cleanup cancelled.</source>
        <translation>Очистка монтирования отменена.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Mount cleanup base is unsafe.</source>
        <translation>Папка очистки монтирования небезопасна.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Unmarked or invalid mount store was preserved.</source>
        <translation>Хранилище монтирования без маркера или с недействительным маркером сохранено.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Mount cleanup failed; unverified data was preserved.</source>
        <translation>Не удалось очистить хранилище монтирования. Непроверенные данные сохранены.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Mount quota is smaller than one workspace&apos;s metadata reserve.</source>
        <translation>Квота монтирования меньше резерва для метаданных одной рабочей области.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Mount quota change cancelled.</source>
        <translation>Изменение квоты монтирования отменено.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Mount quota update failed.</source>
        <translation>Не удалось изменить квоту монтирования.</translation>
    </message>
</context>
<context>
    <name>ProjectStorage</name>
    <message>
        <location filename="../src/model/ProjectStorage.cpp" line="+33"/>
        <source>Save the project outside its private workspace.</source>
        <translation>Сохраните проект за пределами его временной рабочей папки.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>Project data must not traverse a symbolic link: %1</source>
        <translation>Путь к данным проекта «%1» проходит через символическую ссылку.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Secret files cannot be included as project data.</source>
        <translation>Файлы с секретными данными нельзя включать в проект.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Project data is unavailable: %1</source>
        <translation>Данные проекта «%1» недоступны.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Project data exceeds the per-file size limit: %1</source>
        <translation>Файл данных проекта «%1» превышает допустимый размер.</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+31"/>
        <location line="+9"/>
        <location line="+216"/>
        <location line="+372"/>
        <location line="+12"/>
        <location line="+10"/>
        <location line="+29"/>
        <location line="+30"/>
        <location line="+159"/>
        <location line="+29"/>
        <location line="+11"/>
        <location line="+53"/>
        <location line="+5"/>
        <source>Project storage cancelled.</source>
        <translation>Операция с файлом проекта отменена.</translation>
    </message>
    <message>
        <location line="-965"/>
        <source>Cannot read bounded project metadata: %1</source>
        <translation>Не удалось прочитать метаданные проекта «%1» или их размер превышает допустимый предел.</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>Project dependency changed before hashing: %1</source>
        <translation>Зависимый файл проекта «%1» изменился до расчёта контрольной суммы.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Project dependency changed or could not be read: %1</source>
        <translation>Зависимый файл проекта «%1» изменился или не читается.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Project dependency changed while hashing: %1</source>
        <translation>Зависимый файл проекта «%1» изменился во время расчёта контрольной суммы.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Project package contains an unsafe dependency path: %1</source>
        <translation>Пакет проекта содержит недопустимый путь к зависимому файлу «%1».</translation>
    </message>
    <message>
        <location line="+127"/>
        <source>Typed source encoded size differs from its captured project binding.</source>
        <translation>Размер файла источника отличается от размера, зафиксированного в проекте.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Engineering dependencies exceed the existing64GiB archive total.</source>
        <translation>Общий размер инженерных данных превышает предел архива в 64 GiB.</translation>
    </message>
    <message>
        <location line="+51"/>
        <source>The project destination would overwrite a referenced data file: %1</source>
        <translation>При сохранении проекта будет перезаписан файл данных «%1», на который он ссылается.</translation>
    </message>
    <message>
        <location line="+29"/>
        <location line="+99"/>
        <source>Project dependency has an invalid SHA-256: %1</source>
        <translation>Для зависимого файла проекта «%1» указана недопустимая контрольная сумма SHA-256.</translation>
    </message>
    <message>
        <location line="-92"/>
        <location line="+21"/>
        <location line="+217"/>
        <source>Project dependencies exceed the archive resource limits.</source>
        <translation>Зависимые файлы проекта превышают допустимый размер или количество файлов в архиве.</translation>
    </message>
    <message>
        <location line="-229"/>
        <location line="+34"/>
        <location line="+56"/>
        <source>Project dependency SHA-256 mismatch: %1</source>
        <translation>Контрольная сумма SHA-256 зависимого файла проекта «%1» не совпадает с указанной.</translation>
    </message>
    <message>
        <location line="-88"/>
        <source>Project dependency changed while collecting: %1</source>
        <translation>Зависимый файл проекта «%1» изменился во время сбора данных.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Project dependency changed encoded size while collecting.</source>
        <translation>Размер зависимого файла проекта изменился во время сбора данных.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Project archive dependency paths collide: %1</source>
        <translation>Несколько зависимых файлов проекта претендуют на один путь в архиве «%1».</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Engineering dependency encoded size contradicts an already collected file.</source>
        <translation>Указанный размер файла инженерных данных не совпадает с размером уже собранного файла.</translation>
    </message>
    <message>
        <location line="-234"/>
        <source>The computational mesh has no node or triangle table: %1</source>
        <translation>В расчётной сетке «%1» отсутствует таблица узлов или треугольников.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>The computational mesh requires a portable relative table path: %1</source>
        <translation>Для таблицы расчётной сетки нужен переносимый относительный путь: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The computational mesh has conflicting table paths: %1</source>
        <translation>В расчётной сетке конфликтуют пути к таблицам: %1</translation>
    </message>
    <message>
        <location line="+243"/>
        <source>Cannot preserve the computational mesh directory layout: %1</source>
        <translation>Не удалось сохранить структуру папок расчётной сетки «%1».</translation>
    </message>
    <message>
        <location line="+10"/>
        <location line="+729"/>
        <source>The computational mesh table exceeds the size limit: %1</source>
        <translation>Таблица расчётной сетки «%1» превышает допустимый размер.</translation>
    </message>
    <message>
        <location line="-696"/>
        <source>Cannot include an unsupported prepared-domain package.</source>
        <translation>Этот формат пакета подготовленной расчётной области нельзя включить в проект.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Prepared-domain hierarchy dependency list is invalid.</source>
        <translation>В иерархии подготовленной расчётной области некорректный список зависимостей.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Prepared-domain dependency binding is invalid.</source>
        <translation>В подготовленной расчётной области некорректно указаны путь или контрольная сумма зависимого файла.</translation>
    </message>
    <message>
        <location line="+36"/>
        <source>Cannot include invalid RunConfig JSON.</source>
        <translation>Не удалось включить RunConfig в проект из-за ошибки формата JSON.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>RunConfig input must be an object.</source>
        <translation>Запись о входных данных RunConfig должна быть объектом JSON.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>RunConfig input is missing or refers to its own configuration.</source>
        <translation>Входной файл RunConfig отсутствует или ссылается на сам файл конфигурации.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>RunConfig alias does not match a registered input: %1</source>
        <translation>Ссылка RunConfig «%1» не соответствует ни одному зарегистрированному входному файлу.</translation>
    </message>
    <message>
        <location line="+64"/>
        <source>Only completed result packages can be embedded.</source>
        <translation>В проект можно включить только пакеты результатов завершённых расчётов.</translation>
    </message>
    <message>
        <location line="+4"/>
        <location line="+7"/>
        <location line="+11"/>
        <source>Result manifest changed while collecting project data.</source>
        <translation>Манифест результатов изменился во время сбора данных проекта.</translation>
    </message>
    <message>
        <location line="+48"/>
        <source>Project revision source is unavailable or unsafe.</source>
        <translation>Файл для проверки версии проекта недоступен или имеет недопустимый путь.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Project revision source is missing or exceeds 72 GiB.</source>
        <translation>Файл для проверки версии проекта отсутствует или его размер превышает 72 GiB.</translation>
    </message>
    <message>
        <location line="+10"/>
        <location line="+11"/>
        <source>Project changed while checking its revision.</source>
        <translation>Файл проекта изменился во время проверки версии.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Project changed on disk or is no longer available. Reopen it or save edits under another filename.</source>
        <translation>Файл проекта изменился на диске или стал недоступен. Откройте проект заново или сохраните изменения в файл с другим именем.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Project changed on disk. Reopen it or save edits under another filename.</source>
        <translation>Файл проекта изменился на диске. Откройте проект заново или сохраните изменения в файл с другим именем.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Project destination appeared during saving. Choose another filename or retry Save As.</source>
        <translation>Во время сохранения по выбранному пути появился файл. Выберите другое имя или повторите команду «Сохранить как».</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Cannot publish the staged project atomically.</source>
        <translation>Не удалось сохранить подготовленный файл проекта одной операцией.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Staged project exceeds 72 GiB.</source>
        <translation>Размер подготовленного файла проекта превышает 72 GiB.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Insufficient space to publish the project and preserve its disk reserve.</source>
        <translation>На диске недостаточно места, чтобы сохранить проект и оставить необходимый запас.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cannot copy the staged project.</source>
        <translation>Не удалось скопировать подготовленный файл проекта.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Staged project changed while being published.</source>
        <translation>Подготовленный файл проекта изменился во время сохранения.</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+242"/>
        <source>Insufficient space to commit the project and preserve its disk reserve.</source>
        <translation>Свободного места на диске недостаточно для завершения сохранения проекта с необходимым запасом.</translation>
    </message>
    <message>
        <location line="-187"/>
        <source>Registered project source paths exceed the existing 20000-entry ownership bound.</source>
        <translation>В проекте зарегистрировано больше 20 000 путей к исходным файлам.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Project configuration reference is unsafe.</source>
        <translation>В проекте указан недопустимый путь к файлу конфигурации.</translation>
    </message>
    <message>
        <location line="+28"/>
        <source>Registered canonical source paths exceed the existing 20000-entry ownership bound.</source>
        <translation>С учётом исходных файлов RunConfig в проекте зарегистрировано больше 20 000 путей.</translation>
    </message>
    <message>
        <location line="+7"/>
        <location line="+26"/>
        <source>Project source retention cancelled.</source>
        <translation>Операция по сохранению доступа к исходным файлам проекта отменена.</translation>
    </message>
    <message>
        <location line="-10"/>
        <source>Managed engineering references exceed the existing64GiB bound.</source>
        <translation>Общий размер указанных в проекте инженерных данных из временных рабочих папок превышает 64 GiB.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Choose a project destination and storage mode.</source>
        <translation>Выберите, куда и в каком режиме сохранить проект.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>The project destination would overwrite a referenced data file.</source>
        <translation>При сохранении проекта будет перезаписан файл данных, на который он ссылается.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Project workspace metadata is empty or oversized.</source>
        <translation>Метаданные рабочей области проекта пусты или превышают допустимый размер.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Project destination is unavailable or unsafe.</source>
        <translation>Путь для сохранения проекта недоступен или недопустим.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Project revision does not match its save destination.</source>
        <translation>Проверенная версия проекта относится к другому файлу.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Another project save is active for this destination. Retry after it finishes.</source>
        <translation>По этому пути уже сохраняется проект. Дождитесь окончания сохранения и повторите попытку.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Project input aliases its save destination.</source>
        <translation>Выбранный путь для сохранения проекта совпадает с путём к одному из его входных файлов.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Cannot create private project save staging.</source>
        <translation>Не удалось создать временную папку для сохранения проекта.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>External-link projects cannot contain embedded archive entries.</source>
        <translation>В режиме внешних ссылок нельзя включать файлы в архив проекта.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Insufficient space to write the project and preserve its disk reserve.</source>
        <translation>На диске недостаточно места, чтобы записать проект и оставить необходимый запас.</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>Project file is not a permitted regular input.</source>
        <translation>По указанному пути нет допустимого обычного файла проекта.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Project container source revision is invalid.</source>
        <translation>Не удалось подтвердить версию исходного файла проекта.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Unsupported project archive storage mode.</source>
        <translation>Режим хранения данных в архиве проекта не поддерживается.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Project changed while loading its workspace.</source>
        <translation>Файл проекта изменился во время загрузки рабочей области.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Embedded engineering references exceed the existing20000-entry bound.</source>
        <translation>В проекте больше 20 000 ссылок на встроенные инженерные данные.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Registered embedded references exceed the existing 20000-entry bound.</source>
        <translation>В проекте зарегистрировано больше 20 000 ссылок на встроенные данные.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Project contains an invalid embedded or external data reference.</source>
        <translation>Проект содержит недопустимую ссылку на встроенные или внешние данные.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>The embedded computational mesh description is outside its data directory: %1</source>
        <translation>Описание встроенной расчётной сетки «%1» находится за пределами её папки данных.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The embedded computational mesh table is outside its data directory: %1</source>
        <translation>Таблица встроенной расчётной сетки «%1» находится за пределами её папки данных.</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Project loading cancelled.</source>
        <translation>Загрузка проекта отменена.</translation>
    </message>
</context>
<context>
    <name>ProjectStorageDialog</name>
    <message>
        <location filename="../src/ui/ProjectStorageDialog.cpp" line="+12"/>
        <source>Project data storage</source>
        <translation>Хранение данных проекта</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Choose how to store data in this project:</source>
        <translation>Выберите способ хранения данных в проекте:</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>External file links</source>
        <translation>Ссылки на внешние файлы</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Include input data; link results</source>
        <translation>Входные данные внутри, ссылки на результаты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Include input data and results</source>
        <translation>Входные данные и результаты внутри</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Included files remain available if their originals are moved or removed. External links require access to the original files.</source>
        <translation>Встроенные файлы доступны после переноса или удаления оригиналов. Для внешних ссылок нужен доступ к исходным файлам.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Store workspace settings and relative links to data files. Move linked data, including computational mesh descriptions and tables, together with the project.</source>
        <translation>Сохранить настройки проекта и относительные ссылки на данные. При переносе проекта переместите вместе с ним связанные файлы, включая описания расчётных сеток и их таблицы.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Store bathymetry, saved scenarios, computational meshes and other input files inside the project. Result packages remain external links. Use this to transfer the calculation setup without large result archives.</source>
        <translation>Сохранить батиметрию, сценарии, расчётные сетки и другие входные данные внутри проекта. Пакеты результатов останутся внешними ссылками. Этот режим подходит для переноса настроек расчёта без больших архивов результатов.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Store input data, computational meshes and all connected result packages inside one project file. These datasets can be opened after their original files are removed. Saving and opening large projects may take time; both operations can be cancelled.</source>
        <translation>Сохранить входные данные, расчётные сетки и все подключённые пакеты результатов в одном файле проекта. Данные будут доступны после удаления исходных файлов. Сохранение и открытие крупных проектов может занять время. Обе операции можно отменить.</translation>
    </message>
</context>
<context>
    <name>PropertyGrid</name>
    <message>
        <location filename="../src/ui/PropertyGrid.cpp" line="+104"/>
        <source>Property</source>
        <translation>Свойство</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Value</source>
        <translation>Значение</translation>
    </message>
</context>
<context>
    <name>QObject</name>
    <message>
        <location filename="../src/assistant/AssistantDock.cpp" line="-202"/>
        <source>Anthropic, through Claude Code and your Claude subscription</source>
        <translation>Anthropic через Claude Code по вашей подписке Claude</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>OpenAI, through Codex and your ChatGPT account</source>
        <translation>OpenAI через Codex с вашей учётной записью ChatGPT</translation>
    </message>
    <message>
        <location filename="../src/assistant/CommandLineAgents.cpp" line="+102"/>
        <source>Retrying the request to Claude...</source>
        <translation>Повторный запрос к Claude…</translation>
    </message>
    <message>
        <location line="+38"/>
        <source>Claude took too many steps and stopped; ask it to continue if needed.</source>
        <translation>Claude достиг предела числа шагов. При необходимости попросите продолжить.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Claude ended with an error (%1).</source>
        <translation>Claude завершил работу с ошибкой (%1).</translation>
    </message>
    <message>
        <location line="+48"/>
        <source>Codex is thinking...</source>
        <translation>Codex обрабатывает запрос…</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Codex calls %1...</source>
        <translation>Codex вызывает %1…</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>the turn ended with an error</source>
        <translation>запрос завершился с ошибкой</translation>
    </message>
    <message>
        <location filename="../src/assistant/WorkspaceAssistantHost.cpp" line="+61"/>
        <source>automatic range</source>
        <translation>автоматический диапазон</translation>
    </message>
    <message>
        <location filename="../src/ui/AsyncScenarioSave.cpp" line="+27"/>
        <location line="+28"/>
        <source>Saving scenario…</source>
        <translation>Сохранение сценария…</translation>
    </message>
    <message>
        <location line="-26"/>
        <source>Checking scenario assets…</source>
        <translation>Проверка файлов сценария…</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Copying scenario assets…</source>
        <translation>Копирование файлов сценария…</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>
%1 / %2 MiB</source>
        <translation>
%1 / %2 MiB</translation>
    </message>
    <message>
        <location line="+22"/>
        <location filename="../src/ui/MainWindow.cpp" line="-2921"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+44"/>
        <source>Scenario save failed unexpectedly.</source>
        <translation>Непредвиденная ошибка при сохранении сценария.</translation>
    </message>
    <message>
        <location filename="../src/ui/BuildingEditor.cpp" line="-110"/>
        <source>%1 requires a finite number (decimal point &apos;.&apos;).</source>
        <translation>Для поля «%1» введите конечное число с точкой в качестве десятичного разделителя.</translation>
    </message>
    <message>
        <location filename="../src/ui/BuildingMapController.cpp" line="-398"/>
        <source>Prepared terrain preview requires a bounded regular manifest.</source>
        <translation>Для предпросмотра подготовленного рельефа нужен обычный файл манифеста допустимого размера.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Prepared terrain manifest could not be read or verification was cancelled.</source>
        <translation>Не удалось прочитать манифест подготовленного рельефа или проверка была отменена.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Prepared terrain exceeds the preview artifact budget.</source>
        <translation>В подготовленном рельефе слишком много файлов для предпросмотра.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Prepared terrain exceeds the 64 MiB preview input budget or has unsafe artifacts.</source>
        <translation>Объём данных подготовленного рельефа превышает 64 MiB или в нём есть недопустимые файлы.</translation>
    </message>
    <message>
        <location filename="../src/ui/DataSourceInspector.cpp" line="-368"/>
        <source>Yes</source>
        <translation>Да</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>No</source>
        <translation>Нет</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Unknown</source>
        <translation>Неизвестно</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>Prepared-root manifest is unavailable or exceeds the 1 MiB inspection budget.</source>
        <translation>Манифест каталога подготовленных данных недоступен или превышает предел проверки 1 MiB.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Could not read the prepared-root manifest, or inspection was cancelled.</source>
        <translation>Не удалось прочитать манифест каталога подготовленных данных или проверка была отменена.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Prepared domain exceeds the inspection artifact budget.</source>
        <translation>В подготовленной расчётной области слишком много файлов для проверки.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Prepared domain has unsafe artifacts or exceeds the 64 MiB inspection budget.</source>
        <translation>Подготовленная расчётная область содержит недопустимые файлы или превышает предел проверки 64 MiB.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Selected terrain</source>
        <translation>Выбранный рельеф</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>File availability</source>
        <translation>Доступность файла</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Format</source>
        <translation>Формат</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>File size [bytes]</source>
        <translation>Размер файла [bytes]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Current source SHA-256</source>
        <translation>SHA-256 текущего источника</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Rows</source>
        <translation>Строки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Columns</source>
        <translation>Столбцы</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cells</source>
        <translation>Ячейки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Valid cells</source>
        <translation>Ячейки с данными</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>NODATA cells</source>
        <translation>Ячейки NODATA</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Valid coverage [%]</source>
        <translation>Покрытие данными [%]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Registration</source>
        <translation>Привязка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Lower-left X (source units)</source>
        <translation>X нижнего левого угла (ед. источника)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Lower-left Y (source units)</source>
        <translation>Y нижнего левого угла (ед. источника)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Square cell size (source units)</source>
        <translation>Сторона квадратной ячейки (ед. источника)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Coverage bounds</source>
        <translation>Границы покрытия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Horizontal coordinate units</source>
        <translation>Единицы горизонтальных координат</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Valid covered area [m²]</source>
        <translation>Площадь покрытия данными [m²]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Declared CRS</source>
        <translation>Заявленная CRS</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Declared vertical datum</source>
        <translation>Заявленная система высот</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Vertical units</source>
        <translation>Единицы высот</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source vertical sign</source>
        <translation>Знак высот в источнике</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Prepared elevation sign</source>
        <translation>Знак высот после подготовки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Row orientation</source>
        <translation>Направление строк</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>NODATA declared</source>
        <translation>Задано значение NODATA</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>NODATA in elevation representation</source>
        <translation>NODATA в представлении высот</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Minimum valid elevation [m]</source>
        <translation>Минимальная высота по данным [m]</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Maximum valid elevation [m]</source>
        <translation>Максимальная высота по данным [m]</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source binding</source>
        <translation>Привязка источника</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Domain source</source>
        <translation>Источник расчётной области</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared-root manifest</source>
        <translation>Манифест каталога подготовленных данных</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Loaded preview matches source</source>
        <translation>Загруженный растр соответствует источнику</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Import settings match preview</source>
        <translation>Настройки импорта соответствуют загруженному растру</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Requested import settings</source>
        <translation>Запрошенные настройки импорта</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Loaded preview normalization</source>
        <translation>Нормализация загруженного растра</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Loaded preview rows</source>
        <translation>Строки загруженного растра</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Loaded preview columns</source>
        <translation>Столбцы загруженного растра</translation>
    </message>
    <message>
        <location line="+341"/>
        <source>Selected terrain is missing, is not a regular readable source, or uses a forbidden/linked path. Repair the source link.</source>
        <translation>Файл рельефа отсутствует, недоступен для чтения или задан запрещённым путём либо ссылкой. Исправьте путь к источнику.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source> Inspection is limited to 64 MiB of source bytes and 4,000,000 cells; the loaded preview is retained.</source>
        <translation> Проверка ограничена 64 MiB данных источника и 4 000 000 ячеек. Загруженный растр сохраняется.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>The source contains no valid terrain cells.</source>
        <translation>В источнике нет ячеек с допустимыми значениями рельефа.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>%1 NODATA cells leave gaps in terrain coverage. Select a supported crop or explicitly repair missing data before preparation.</source>
        <translation>Ячейки NODATA (%1) образуют пропуски в рельефе. Перед подготовкой обрежьте растр допустимым способом или заполните пропуски.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>X %1 … %2; Y %3 … %4 (source units)</source>
        <translation>X %1 … %2, Y %3 … %4 (ед. источника)</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Columns 0 … %1; rows 0 … %2 (cell coordinates)</source>
        <translation>Столбцы 0 … %1, строки 0 … %2 (координаты ячеек)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The raster is unregistered. Declare its lower-left corner and positive square cell size, then preview it again.</source>
        <translation>Растр не привязан. Укажите нижний левый угол и положительный размер квадратной ячейки, затем повторите предпросмотр.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Selected terrain is not the verified prepared root with matching CRS/datum. Repair its binding or preview the declared source.</source>
        <translation>Выбранный рельеф не соответствует проверенным подготовленным данным с той же CRS и системой высот. Исправьте привязку или откройте предпросмотр заявленного источника.</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+5"/>
        <source>Current source values disagree with the verified prepared root. Recheck its source interpretation.</source>
        <translation>Текущие значения источника расходятся с проверенными подготовленными данными. Проверьте настройки интерпретации источника.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The selected terrain is not bound to the declared domain source or a verified prepared root. Declare its source before assigning CRS/datum.</source>
        <translation>Выбранный рельеф не привязан к заявленному источнику расчётной области или проверенным подготовленным данным. Укажите источник перед назначением CRS и системы высот.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Horizontal CRS is unknown for this source. Declare it explicitly; no reprojection is performed.</source>
        <translation>Для источника не задана горизонтальная CRS. Укажите её явно. Перепроецирование не выполняется.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Vertical datum is unknown for this source. Declare it explicitly before combining elevations.</source>
        <translation>Для источника не задана система высот. Укажите её перед объединением данных о высотах.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>X %1 … %2 m; Y %3 … %4 m</source>
        <translation>X %1 … %2 m, Y %3 … %4 m</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Covered area exceeds the finite numeric range; inspect the declared registration and units.</source>
        <translation>Площадь покрытия выходит за пределы числового диапазона. Проверьте привязку и единицы измерения.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Source units; metres not verified</source>
        <translation>Единицы источника. Метры не подтверждены</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Horizontal coordinate units are not verified as metres for this CRS. Bounds remain in source units; no physical area is calculated.</source>
        <translation>Для этой CRS не подтверждено, что горизонтальные координаты заданы в метрах. Границы показаны в единицах источника, площадь не вычисляется.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>This source has not been loaded into the workspace. Use Preview source to load the inspected interpretation.</source>
        <translation>Источник ещё не загружен. Нажмите «Предпросмотр источника», чтобы загрузить его с проверенными настройками.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Import settings changed after the loaded preview. Preview the source again before model preparation.</source>
        <translation>Настройки импорта изменились после предпросмотра. Повторите предпросмотр источника перед подготовкой модели.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Loaded terrain values, mask or registration differ from the current source. Preview the source again; the existing raster has not been replaced.</source>
        <translation>Значения, маска или привязка загруженного рельефа отличаются от текущего источника. Повторите предпросмотр источника. Загруженный растр сохранён.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The loaded preview has no normalization record. Preview the source again to establish its interpretation.</source>
        <translation>Для загруженного растра отсутствуют сведения о нормализации. Повторите предпросмотр источника, чтобы зафиксировать настройки.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The loaded normalization record is invalid: %1</source>
        <translation>Недействительные сведения о нормализации: %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Source verified; loaded terrain, registration and import settings agree. No coordinates were transformed.</source>
        <translation>Источник проверен. Загруженный рельеф, привязка и настройки импорта совпадают. Координаты не преобразовывались.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source inspected; %1 issue(s) require attention before preparation.</source>
        <translation>Источник проверен. Перед подготовкой устраните замечания (%1).</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Source inspection failed: %1</source>
        <translation>Не удалось проверить источник: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source inspection failed without changing the project.</source>
        <translation>Не удалось проверить источник. Проект не изменился.</translation>
    </message>
    <message>
        <location filename="../src/ui/EngineeringPanel.cpp" line="-491"/>
        <source>Captured RF clauses</source>
        <translation>Учтённые пункты RF</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Declared engineering criterion</source>
        <translation>Заявленный инженерный критерий</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Artificial contract test</source>
        <translation>Проверка контракта на искусственных данных</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Applicable</source>
        <translation>Применимо</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Needs review</source>
        <translation>Требует проверки</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Excluded with justification</source>
        <translation>Исключено с обоснованием</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Recorded history</source>
        <translation>Записанная история</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Declared static action</source>
        <translation>Заданное статическое воздействие</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Choose…</source>
        <translation>Выбрать…</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>%1 requires an explicit finite number.</source>
        <translation>Для поля «%1» явно укажите конечное число.</translation>
    </message>
    <message>
        <location filename="../src/ui/EngineeringUiAdapters.cpp" line="+20"/>
        <source>The displayed load source no longer belongs to this admitted result. Select the result again.</source>
        <translation>Показанный источник нагрузок больше не относится к проверенному результату. Выберите результат заново.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Use recorded loads for engineering</source>
        <translation>Использовать записанные нагрузки в инженерном расчёте</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The recorded result view was closed. Open a result package again.</source>
        <translation>Представление записанного результата закрыто. Откройте пакет результатов заново.</translation>
    </message>
    <message>
        <location filename="../src/ui/MainWindow.cpp" line="+16"/>
        <source>
Files: %1 / %2</source>
        <translation>
Файлы: %1 / %2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>
Data: %1 / %2 MiB</source>
        <translation>
Данные: %1 / %2 MiB</translation>
    </message>
    <message>
        <location filename="../src/ui/ScenarioAuthoringCoordinator.cpp" line="+41"/>
        <source>Pending map geometry belongs to a different terrain context. Restore its terrain settings or cancel the map edit.</source>
        <translation>Несохранённая геометрия на карте относится к другому рельефу. Восстановите его настройки или отмените правку на карте.</translation>
    </message>
</context>
<context>
    <name>ResultComparison</name>
    <message>
        <location filename="../src/model/ResultComparison.cpp" line="+63"/>
        <source>Missing or ambiguous %1 support for %2.</source>
        <translation>Для «%2» маска допустимых значений %1 отсутствует или определена неоднозначно.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Comparison requires finite raster data, known time/units and explicit grid identity.</source>
        <translation>Для сравнения нужны конечные значения растра, известные время и единицы измерения, а также идентификатор сетки.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Incompatible fields: grid, shape, representation, units, CRS, datum and physical time must match exactly; no resampling is performed.</source>
        <translation>Поля несовместимы. Сетка, размеры, представление, единицы, система координат, высотная система и физическое время должны полностью совпадать.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Both fields require matching inundation support masks.</source>
        <translation>Для обоих полей требуются согласованные маски затопления.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Comparison masks must contain only zero or one.</source>
        <translation>В масках сравнения допустимы только 0 и 1.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Comparison overflowed; no derived field was published.</source>
        <translation>При сравнении возникло числовое переполнение. Производное поле не сформировано.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Comparison has no shared finite valid support or its norms overflowed.</source>
        <translation>Нет общих допустимых ячеек с конечными значениями или возникло переполнение при вычислении норм.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>Physical profile axes require verified metric root registration matching the displayed north-first raster.</source>
        <translation>Для профиля в физических координатах нужна проверенная метрическая привязка корневой сетки, совпадающая с привязкой отображаемого растра с северной строкой сверху.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Physical profile coordinates overflowed.</source>
        <translation>Возникло переполнение при расчёте физических координат профиля.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Invalid raster, explicit grid geometry, polyline or sample count (2..1000000).</source>
        <translation>Некорректный растр, геометрия сетки, ломаная или число точек (допустимо от 2 до 1000000).</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Profile requires matching inundation support masks.</source>
        <translation>Для построения профиля требуются согласованные маски затопления.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Polyline leaves raster sample-center bounds; extrapolation is disabled.</source>
        <translation>Ломаная выходит за область центров ячеек растра. Экстраполяция отключена.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Polyline must have a positive finite length.</source>
        <translation>Длина ломаной должна быть конечной и больше нуля.</translation>
    </message>
    <message>
        <location line="+28"/>
        <source>Profile crosses an area without valid field support.</source>
        <translation>Профиль пересекает область без достоверных значений поля.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Profile interpolation crosses an area without valid field support.</source>
        <translation>Для интерполяции профиля нужны значения поля в области, где их нет.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Profile interpolation overflowed.</source>
        <translation>Возникло переполнение при интерполяции профиля.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>A nonempty profile and coordinate units are required.</source>
        <translation>Укажите единицы координат и постройте профиль хотя бы с одной точкой.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>CSV export rejected a non-finite profile sample.</source>
        <translation>Экспорт CSV прерван из-за неконечного значения в точке профиля.</translation>
    </message>
</context>
<context>
    <name>RfDesignProfile</name>
    <message>
        <location filename="../src/model/RfDesignProfile.cpp" line="+33"/>
        <source>Unsupported RF object kind: %1.</source>
        <translation>Неподдерживаемый вид объекта РФ-профиля: %1.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The RF object kind code is invalid.</source>
        <translation>Недопустимый код вида объекта РФ-профиля.</translation>
    </message>
</context>
<context>
    <name>RunProfileEditor</name>
    <message>
        <location filename="../src/ui/RunProfileEditor.cpp" line="+38"/>
        <source>Browse...</source>
        <translation>Обзор...</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Input and tools</source>
        <translation>Входные данные и инструменты</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Solver library</source>
        <translation>Библиотека решателя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Command line (compatibility)</source>
        <translation>Командная строка (совместимость)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Execution:</source>
        <translation>Способ выполнения:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Solver library:</source>
        <translation>Библиотека решателя:</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Project parameters (.par import)</source>
        <translation>Параметры проекта (импорт .par)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Canonical RunConfig JSON</source>
        <translation>Канонический RunConfig JSON</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Input mode:</source>
        <translation>Входные данные:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>RunConfig JSON:</source>
        <translation>RunConfig JSON:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Config tool (empty = discover):</source>
        <translation>Настройка (пусто — автопоиск):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Runner tool (empty = discover):</source>
        <translation>Запуск (пусто — автопоиск):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Backend tool (empty = discover):</source>
        <translation>Решатель (пусто — автопоиск):</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Output and checkpoints</source>
        <translation>Результаты и контрольные точки</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Solver ID:</source>
        <translation>Идентификатор решателя:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Solver version:</source>
        <translation>Версия решателя:</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>production</source>
        <translation>Рабочий</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>developer</source>
        <translation>Для разработчика</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Execution mode:</source>
        <translation>Режим выполнения:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Maximum CFL:</source>
        <translation>Макс. CFL:</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Snapshot interval (steps; 0 = final only):</source>
        <translation>Интервал сохранения кадров (шаги, 0 — только последний):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Gauge sample interval (steps):</source>
        <translation>Интервал отсчётов мареографа (шаги):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save velocities</source>
        <translation>Сохранять скорости</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save bathymetry</source>
        <translation>Сохранять батиметрию</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Enable checkpoints</source>
        <translation>Сохранять контрольные точки</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Checkpoint interval (seconds):</source>
        <translation>Интервал между контрольными точками (секунды):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Resource limits</source>
        <translation>Ограничения ресурсов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Minimum free disk (bytes):</source>
        <translation>Минимум свободного места (байты):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum staging (bytes):</source>
        <translation>Макс. объём подготовки данных (байты):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum memory (bytes):</source>
        <translation>Макс. объём памяти (байты):</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Hard timeout (seconds):</source>
        <translation>Предельное время работы (секунды):</translation>
    </message>
    <message>
        <location line="+51"/>
        <source>Enter a valid number for %1.</source>
        <translation>Укажите допустимое число в поле «%1».</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>The application prepares grids and meshes and receives results from the selected solver library. Native code runs in an isolated application host. Cancellation allows a short grace period before forced stop; the hard time limit is 1 second to 7 days. Queue, restart and checkpoint controls belong to command-line compatibility mode.</source>
        <translation>Приложение подготавливает сетки и получает результаты от выбранной библиотеки решателя. Код решателя выполняется в отдельном изолированном процессе. После запроса отмены решателю даётся время на штатную остановку, затем процесс завершается принудительно. Предельное время работы можно задать от 1 секунды до 7 суток. Очередь, перезапуск и контрольные точки доступны в режиме совместимости с командной строкой.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source> Observation points, their cadence and requested result fields come from the selected scenario.</source>
        <translation> Точки наблюдения, интервалы отсчётов и поля результата берутся из выбранного сценария.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source> Observation points and their sampling interval come from this project.</source>
        <translation> Точки наблюдения и интервал отсчётов берутся из проекта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Canonical mode uses output, checkpoints, gauges and solver settings from the selected JSON. Every launch creates a new run ID and output directory. Validation and dry-run must pass before queuing.</source>
        <translation>В каноническом режиме параметры результатов, контрольных точек, мареографов и решателя берутся из выбранного файла JSON. Для каждого расчёта создаются новый идентификатор и каталог результатов. Перед добавлением в очередь выполняются проверка и пробный запуск.</translation>
    </message>
</context>
<context>
    <name>RunRequest</name>
    <message>
        <location filename="../src/model/RunRequest.cpp" line="+337"/>
        <source>run request model identity is invalid</source>
        <translation>Неверно указана модель в запросе на расчёт.</translation>
    </message>
</context>
<context>
    <name>ScenarioAuthoringCoordinator</name>
    <message>
        <location filename="../src/ui/ScenarioAuthoringCoordinator.cpp" line="-11"/>
        <source>Pending model exceeds its 4 MiB document budget.</source>
        <translation>Размер модели с учётом правок превышает 4 MiB.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Conflicting scenario/domain source interpretation at /sources/topobathymetry/path.</source>
        <translation>В сценарии и расчётной области указаны разные пути к файлу рельефа (/sources/topobathymetry/path).</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Conflicting scenario/domain source interpretation at /sources/topobathymetry/import_options.</source>
        <translation>В сценарии и расчётной области указаны разные настройки импорта рельефа (/sources/topobathymetry/import_options).</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Scenario/domain coordinate declarations conflict.</source>
        <translation>Параметры координат в сценарии и расчётной области расходятся.</translation>
    </message>
    <message>
        <location line="+32"/>
        <source>Malformed pending scenario envelope.</source>
        <translation>Неверная структура подготовленных изменений сценария.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Only three typed raster roles are supported.</source>
        <translation>Растровые источники могут иметь только три поддерживаемых назначения.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Scenario preparation cancelled.</source>
        <translation>Подготовка сценария отменена.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Unknown or malformed raster source role.</source>
        <translation>Неизвестное или неверное назначение растрового источника.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Remove a disabled raster&apos;s pending binding before applying.</source>
        <translation>Перед применением удалите ссылку на отключённый растр.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Raster source must be an absolute, bounded locator.</source>
        <translation>Укажите абсолютный путь к растровому источнику. Длина пути ограничена.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Auxiliary assets cannot have terrain normalization options.</source>
        <translation>Настройки нормализации рельефа неприменимы к вспомогательным данным.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Pending source cannot substitute an unrelated layer identity.</source>
        <translation>Новый источник данных не может подменить несвязанный слой.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Several layers reference this exact source; resolve the primary input before importing.</source>
        <translation>На этот источник данных ссылаются несколько слоёв. Уточните основной слой перед импортом.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Raster source is missing or empty.</source>
        <translation>Файл растрового источника отсутствует или пуст.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Terrain requires the explicit bed-elevation quantity in metres.</source>
        <translation>Для рельефа нужно явно указать, что значения — отметки дна в метрах.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>This UI terrain reader does not support the declared format.</source>
        <translation>Программа не поддерживает указанный формат рельефа.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Unsupported auxiliary scalar quantity.</source>
        <translation>Величина вспомогательного растра не поддерживается.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Auxiliary quantity/units do not match the typed input role.</source>
        <translation>Величина или единицы измерения вспомогательного растра не соответствуют его назначению.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Opaque input exceeds the existing 16 GiB input budget.</source>
        <translation>Размер входного файла превышает 16 GiB.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Opaque input changed or could not be read completely.</source>
        <translation>Входной файл изменился или не прочитан полностью.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Original source identity differs from the pending expected bytes.</source>
        <translation>Содержимое исходного файла изменилось после выбора источника.</translation>
    </message>
    <message>
        <location line="+58"/>
        <source>Scenario worker failed without publishing a candidate.</source>
        <translation>Не удалось подготовить изменения сценария.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>An explicit owner-thread retirement registry is required.</source>
        <translation>Требуется реестр завершения операций в потоке владельца.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The native worker owner belongs to another Project.</source>
        <translation>Владелец рабочего потока относится к другому проекту.</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>A model participant requires owner-thread lifetime and capture/generation/accept callbacks.</source>
        <translation>Редактор модели должен работать в потоке владельца и предоставлять обработчики чтения, проверки версии и принятия изменений.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Model participant already registered.</source>
        <translation>Этот редактор модели уже зарегистрирован.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Scenario capture requires the Project owner thread.</source>
        <translation>Сценарий нужно собирать в потоке владельца проекта.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Model edit generation is exhausted.</source>
        <translation>Достигнут предел счётчика правок модели.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>The pending view set changed during capture; retry without publishing.</source>
        <translation>Во время сбора правок изменился список представлений. Правки не применены. Повторите операцию.</translation>
    </message>
    <message>
        <location line="+52"/>
        <source>Scenario settlement is already running.</source>
        <translation>Правки к сценарию уже применяются.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Project or views changed during pending capture; no edit was published.</source>
        <translation>Во время сбора правок изменился проект или открытые представления. Правки не применены.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Project authoring is retiring; no edits or source operation can be admitted.</source>
        <translation>Редактирование проекта завершается. Новые правки и операции с источниками недоступны.</translation>
    </message>
    <message>
        <location line="+28"/>
        <source>Source preparation needs an explicit active application retirement owner; no worker was started.</source>
        <translation>Подготовка источников не началась. Требуется активный координатор завершения приложения.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Scenario operation generation is exhausted.</source>
        <translation>Достигнут предел счётчика операций со сценарием.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The authoring worker registry lost its exact Project owner.</source>
        <translation>Рабочий поток потерял связь с проектом.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>Scenario settlement cancelled; pending edits were retained.</source>
        <translation>Применение правок к сценарию отменено. Правки сохранены в редакторах.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Pending views changed while preparing sources; no draft was published.</source>
        <translation>Во время подготовки источников данных правки изменились. Черновик не обновлён.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Queued scenario preparation was cancelled before native admission.</source>
        <translation>Подготовка сценария отменена до запуска.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Preparing shared project scenario...</source>
        <translation>Подготовка общего сценария проекта…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Import requires an explicit absolute RunConfig locator.</source>
        <translation>Укажите абсолютный путь к RunConfig для импорта.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Apply or discard all pending scenario views before explicitly replacing the scenario by import.</source>
        <translation>Примените или отмените правки во всех представлениях сценария, прежде чем заменить его импортом.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Import cancelled.</source>
        <translation>Импорт отменён.</translation>
    </message>
    <message>
        <location line="+13"/>
        <location line="+6"/>
        <source>Imported raster aliases disagree.</source>
        <translation>Ссылки на один и тот же растровый источник в импортируемых данных расходятся.</translation>
    </message>
</context>
<context>
    <name>ScenarioConfigurationView</name>
    <message>
        <location filename="../src/model/ScenarioConfigurationView.cpp" line="+115"/>
        <location line="+7"/>
        <source>Invalid bounded field path.</source>
        <translation>Недопустимый путь к полю.</translation>
    </message>
    <message>
        <location line="-5"/>
        <source>Cannot set %1.</source>
        <translation>Не удалось задать %1.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Cannot remove %1.</source>
        <translation>Не удалось удалить %1.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Unknown coastal raster role.</source>
        <translation>Неизвестный тип прибрежного растра.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Enable the raster first.</source>
        <translation>Сначала включите растр.</translation>
    </message>
    <message>
        <location line="+50"/>
        <source>Enable coastal data before adding urban drag.</source>
        <translation>Включите прибрежные данные, прежде чем добавлять сопротивление от застройки.</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Enable coastal data before adding a raster.</source>
        <translation>Включите прибрежные данные, прежде чем добавлять растр.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Unknown optional scenario section.</source>
        <translation>Неизвестный дополнительный раздел сценария.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cannot change this section.</source>
        <translation>Не удалось изменить раздел.</translation>
    </message>
</context>
<context>
    <name>ScenarioDocument</name>
    <message>
        <location filename="../src/model/ScenarioDocument.cpp" line="+48"/>
        <location line="+17"/>
        <location line="+266"/>
        <location line="+57"/>
        <location line="+10"/>
        <source>RunConfig save cancelled.</source>
        <translation>Сохранение RunConfig отменено.</translation>
    </message>
    <message>
        <location line="-341"/>
        <location line="+3"/>
        <location line="+6"/>
        <source>RunConfig destination is unavailable or changed on disk.</source>
        <translation>Файл назначения RunConfig недоступен или изменился на диске.</translation>
    </message>
    <message>
        <location line="+235"/>
        <location line="+31"/>
        <source>Choose a RunConfig file path.</source>
        <translation>Укажите путь к файлу RunConfig.</translation>
    </message>
    <message>
        <location line="-25"/>
        <location line="+2"/>
        <location line="+74"/>
        <source>RunConfig is larger than 16 MiB.</source>
        <translation>Размер RunConfig превышает 16 MiB.</translation>
    </message>
    <message>
        <location line="-69"/>
        <source>Invalid RunConfig JSON: %1</source>
        <translation>Недопустимый JSON в RunConfig: %1</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>RunConfig destination directory is unavailable.</source>
        <translation>Каталог для сохранения RunConfig недоступен.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Another scenario save is active for this destination. Retry after it finishes.</source>
        <translation>В этот файл уже сохраняется сценарий. Повторите после завершения операции.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cannot lock the RunConfig destination for saving.</source>
        <translation>Не удалось заблокировать файл RunConfig для сохранения.</translation>
    </message>
    <message>
        <location line="+13"/>
        <location line="+25"/>
        <source>RunConfig changed on disk. Reopen it or save edits under another filename.</source>
        <translation>Файл RunConfig изменился на диске. Откройте его заново или сохраните правки в другом файле.</translation>
    </message>
</context>
<context>
    <name>ScenarioEditor</name>
    <message>
        <location filename="../src/ui/ScenarioEditor.cpp" line="+20"/>
        <source>New coastal scenario</source>
        <translation>Новый прибрежный сценарий</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Open RunConfig...</source>
        <translation>Открыть RunConfig…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save</source>
        <translation>Сохранить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save as...</source>
        <translation>Сохранить как…</translation>
    </message>
    <message>
        <location line="+26"/>
        <source>Canonical runner profiles use CPU devices. Coastal profiles use Cartesian float64 grids. Nested patches and porous drag require the matching backend profile. Prepared hierarchies and DG meshes are created in the domain builder. Their versioned assets remain bound to this scenario. P2 DG requires fully wet terrain; adaptive P1 DG supports wetting/drying and mesh changes during a run. GeoTIFF is interpreted by the configured backend with the declared CRS and vertical datum. Save the scenario, then use the runner&apos;s preflight validation before launch.</source>
        <translation>Канонические профили расчёта используют CPU. В прибрежных профилях применяются декартовы расчётные сетки с точностью float64. Для вложенных сеток и сопротивления пористой среды нужен соответствующий профиль решателя. Подготовленные иерархии сеток и треугольные сетки DG создаются в редакторе расчётной области. Сценарий сохраняет привязку к конкретным версиям файлов. Для P2 DG требуется полностью затопленная область. Адаптивный P1 DG поддерживает затопление, осушение и изменение сетки в ходе расчёта. Решатель читает GeoTIFF с заданными CRS и системой высот. Сохраните сценарий и выполните проверку перед запуском расчёта.</translation>
    </message>
    <message>
        <location line="+29"/>
        <source>Enable %1</source>
        <translation>Включить раздел «%1»</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Scenario section</source>
        <translation>Раздел сценария</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Choose raster...</source>
        <translation>Выбрать растр…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Calculate asset SHA-256</source>
        <translation>Вычислить SHA-256 файла</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Source provenance (all source rows are retained)</source>
        <translation>Происхождение данных (сохраняются все строки)</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>ID</source>
        <translation>Идентификатор</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Role</source>
        <translation>Назначение</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Version</source>
        <translation>Версия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>License</source>
        <translation>Лицензия</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>URI</source>
        <translation>URI</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Add source</source>
        <translation>Добавить источник данных</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Remove selected source</source>
        <translation>Удалить выбранный источник данных</translation>
    </message>
    <message>
        <location line="+13"/>
        <location line="+10"/>
        <source>Source</source>
        <translation>Источник данных</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Open canonical RunConfig</source>
        <translation>Открыть канонический RunConfig</translation>
    </message>
    <message>
        <location line="+0"/>
        <location line="+356"/>
        <source>RunConfig (*.json)</source>
        <translation>RunConfig (*.json)</translation>
    </message>
    <message>
        <location line="-353"/>
        <source>Open scenario</source>
        <translation>Открыть сценарий</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+20"/>
        <source>Wait for the current scenario save to finish.</source>
        <translation>Дождитесь завершения сохранения сценария.</translation>
    </message>
    <message>
        <location line="-9"/>
        <source>Use the separate canonical export workflow; applying a draft saves it in the project.</source>
        <translation>Для канонического формата используйте отдельную команду экспорта. При применении черновик сохраняется в проекте.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Correct the highlighted values before saving the scenario.</source>
        <translation>Исправьте выделенные значения перед сохранением сценария.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Scenario save cancelled.</source>
        <translation>Сохранение сценария отменено.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Saved captured scenario to %1. Newer edits remain in the editor.</source>
        <translation>Версия сценария сохранена в %1. Более поздние правки остались в редакторе.</translation>
    </message>
    <message>
        <location line="+51"/>
        <source>Shared project scenario</source>
        <translation>Общий сценарий проекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>No saved scenario</source>
        <translation>Нет сохранённого сценария</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Pending edits in this view. Apply, Save Project, Undo or Run settles all project views together.</source>
        <translation>В этом окне есть неприменённые правки. Команды «Применить», «Сохранить проект», «Отменить» и «Запустить» учитывают все окна проекта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Accepted project draft. Fresh source and solver admission are required for execution.</source>
        <translation>Черновик принят в проект. Перед расчётом необходимо заново проверить источники и решатель.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Unsaved scenario changes. Backend preflight is required after saving.</source>
        <translation>Есть несохранённые изменения сценария. После сохранения выполните проверку решателем.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Scenario loaded. Backend preflight determines whether this configuration can run.</source>
        <translation>Сценарий загружен. Проверка решателем покажет, можно ли запустить расчёт с этими настройками.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Open an existing canonical RunConfig or create a coastal scenario.</source>
        <translation>Откройте канонический RunConfig или создайте прибрежный сценарий.</translation>
    </message>
    <message>
        <location line="+32"/>
        <source>%1 needs a complete finite %2.</source>
        <translation>Поле «%1»: введите %2 целиком.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>non-negative integer</source>
        <translation>целое неотрицательное число</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>number</source>
        <translation>конечное число</translation>
    </message>
    <message>
        <location line="+64"/>
        <source>Choose raster</source>
        <translation>Выбор растра</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Raster inputs (*.asc *.tif *.tiff);;All files (*)</source>
        <translation>Растровые файлы (*.asc *.tif *.tiff);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Raster</source>
        <translation>Растр</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Source admission</source>
        <translation>Проверка источника</translation>
    </message>
    <message>
        <location line="+9"/>
        <location line="+9"/>
        <location line="+8"/>
        <source>SHA-256</source>
        <translation>SHA-256</translation>
    </message>
    <message>
        <location line="-16"/>
        <source>Calculating asset SHA-256...</source>
        <translation>Вычисление SHA-256 файла…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Pending project scenario</source>
        <translation>Неприменённые правки сценария проекта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Apply all project scenario edits, or discard pending edits in this view?</source>
        <translation>Применить все правки сценария проекта или отклонить правки в этом окне?</translation>
    </message>
    <message>
        <location line="+6"/>
        <location line="+64"/>
        <source>Scenario edits</source>
        <translation>Правки сценария</translation>
    </message>
    <message>
        <location line="-56"/>
        <location line="+15"/>
        <location line="+22"/>
        <source>Unsaved scenario</source>
        <translation>Несохранённый сценарий</translation>
    </message>
    <message>
        <location line="-37"/>
        <source>Save changes to this scenario?</source>
        <translation>Сохранить изменения сценария?</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Save the scenario changes before saving the project? The project must include the saved scenario and its input files.</source>
        <translation>Сохранить изменения сценария перед сохранением проекта? Проект должен содержать сохранённый сценарий и его входные файлы.</translation>
    </message>
    <message>
        <location line="+15"/>
        <location line="+15"/>
        <source>Cannot run scenario</source>
        <translation>Не удалось запустить сценарий</translation>
    </message>
    <message>
        <location line="-14"/>
        <source>Correct the highlighted scenario values before starting a calculation.
%1</source>
        <translation>Исправьте выделенные значения сценария перед запуском расчёта.
%1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Save the current scenario changes before starting the calculation?</source>
        <translation>Сохранить текущие изменения сценария перед запуском расчёта?</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Save canonical RunConfig</source>
        <translation>Сохранить канонический RunConfig</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Save scenario</source>
        <translation>Сохранить сценарий</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Apply to project</source>
        <translation>Применить в проекте</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Export canonical...</source>
        <translation>Экспорт RunConfig…</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Editor is not bound to a shared project.</source>
        <translation>Редактор не связан с общим проектом.</translation>
    </message>
    <message>
        <location line="+63"/>
        <source>A shared, typed raster role is required.</source>
        <translation>Нужно указать тип общего растра.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Auxiliary scalar/structure assets do not accept terrain sign or registration overrides.</source>
        <translation>Для вспомогательных скалярных данных и данных о сооружениях нельзя переопределять знак высот или привязку.</translation>
    </message>
    <message>
        <location filename="../src/model/ScenarioConfigurationView.cpp" line="+24"/>
        <source>Set grid rows, columns, spacing and cell-center registration to preview geometry.</source>
        <translation>Задайте число строк и столбцов, шаг сетки и привязку по центрам ячеек для предпросмотра геометрии.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Grid extent exceeds the finite numeric range or available coordinate precision.</source>
        <translation>Границы сетки выходят за пределы числового диапазона или неразличимы при доступной точности координат.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1 columns x %2 rows (%3 cells)
Spacing: %4 x %5 CRS units
X: [%6, %7]
Y: [%8, %9]</source>
        <translation>Столбцы: %1, строки: %2 (ячеек: %3)
Шаг: %4 × %5 ед. CRS
X: [%6, %7]
Y: [%8, %9]</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>
Patch interface X: %1
Offshore tangent spacing: %2
Coastal substep: %3 s</source>
        <translation>
X стыка вложенной сетки: %1
Шаг вдоль стыка со стороны моря: %2
Подшаг в прибрежной области: %3 s</translation>
    </message>
    <message>
        <location filename="../src/model/ScenarioDocument.cpp" line="-277"/>
        <source>Run</source>
        <translation>Расчёт</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Solver options</source>
        <translation>Настройки решателя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Grid</source>
        <translation>Расчётная сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Boundary</source>
        <translation>Граничные условия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coastal data</source>
        <translation>Прибрежные данные</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Nested patch</source>
        <translation>Вложенная сетка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Urban drag</source>
        <translation>Сопротивление от застройки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Output</source>
        <translation>Вывод результатов</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Solver</source>
        <translation>Решатель</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Solver version</source>
        <translation>Версия решателя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Execution mode</source>
        <translation>Режим расчёта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Product scope</source>
        <translation>Режим моделирования</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Precision</source>
        <translation>Точность</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time step (s)</source>
        <translation>Шаг по времени (s)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time steps</source>
        <translation>Число шагов по времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Horizon (s)</source>
        <translation>Длительность (s)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum CFL</source>
        <translation>Максимальный CFL</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>CPU threads</source>
        <translation>Потоки CPU</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Subgrids</source>
        <translation>Подсетки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Decomposition</source>
        <translation>Разбиение области</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Gravity (m/s2, decimal text)</source>
        <translation>Ускорение свободного падения (m/s2, десятичная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Prepared-domain still water level (m, decimal text)</source>
        <translation>Уровень покоя в подготовленной расчётной области (m, десятичная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Hierarchy time stepping</source>
        <translation>Шаг по времени в иерархии</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>DG dry depth / momentum limiter threshold (m, decimal text)</source>
        <translation>Порог осушения и ограничения импульса DG (m, десятичная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>DG mesh adaptation during run</source>
        <translation>Адаптация треугольной сетки DG при расчёте</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Adapt every N output steps (integer text)</source>
        <translation>Адаптация каждые N шагов вывода (целочисленная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum refinement depth (integer text)</source>
        <translation>Предельное число уровней сгущения (целочисленная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Maximum triangles (integer text)</source>
        <translation>Предельное число треугольников (целочисленная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Refinement indicator threshold (decimal text)</source>
        <translation>Порог индикатора сгущения (десятичная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coarsening indicator threshold (decimal text)</source>
        <translation>Порог индикатора огрубления (десятичная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Refine wet/dry front</source>
        <translation>Сгущать сетку на границе затопления</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Velocity regularization depth (m, decimal text)</source>
        <translation>Глубина регуляризации скорости (m, десятичная строка)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Spatial discretization</source>
        <translation>Дискретизация по пространству</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time integrator</source>
        <translation>Интегратор по времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Numerical flux</source>
        <translation>Численный поток</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Topographic source</source>
        <translation>Источниковый член от рельефа</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Stage-state policy</source>
        <translation>Обработка состояния на стадии</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>CFL policy</source>
        <translation>Правило CFL</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Flux admission</source>
        <translation>Критерий допустимости потока</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Wet/dry deficit ledger</source>
        <translation>Учёт дефицита при затоплении и осушении</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coordinates</source>
        <translation>Координаты</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Center latitude (rad)</source>
        <translation>Широта центра (rad)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Columns</source>
        <translation>Столбцы</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Rows</source>
        <translation>Строки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>X spacing (CRS units)</source>
        <translation>Шаг по X (ед. CRS)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Y spacing (CRS units)</source>
        <translation>Шаг по Y (ед. CRS)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>X spacing model</source>
        <translation>Модель шага по X</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Y spacing model</source>
        <translation>Модель шага по Y</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Registration</source>
        <translation>Привязка</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>First cell center X</source>
        <translation>X центра первой ячейки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>First cell center Y</source>
        <translation>Y центра первой ячейки</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Boundary policy</source>
        <translation>Граничные условия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Intermediate-stage boundary</source>
        <translation>Границы на промежуточной стадии</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Shoreline model</source>
        <translation>Модель береговой линии</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Wet/dry model</source>
        <translation>Модель затопления и осушения</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Friction model</source>
        <translation>Модель трения</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Structures model</source>
        <translation>Модель сооружений</translation>
    </message>
    <message>
        <location line="+2"/>
        <location filename="../src/ui/ScenarioEditor.cpp" line="-520"/>
        <source>Horizontal CRS</source>
        <translation>Горизонтальная CRS</translation>
    </message>
    <message>
        <location line="+1"/>
        <location filename="../src/ui/ScenarioEditor.cpp" line="+0"/>
        <source>Axis order</source>
        <translation>Порядок осей</translation>
    </message>
    <message>
        <location line="+1"/>
        <location filename="../src/ui/ScenarioEditor.cpp" line="+1"/>
        <source>Vertical datum</source>
        <translation>Система высот</translation>
    </message>
    <message>
        <location line="+1"/>
        <location filename="../src/ui/ScenarioEditor.cpp" line="+0"/>
        <source>Vertical units</source>
        <translation>Единицы высот</translation>
    </message>
    <message>
        <location line="+1"/>
        <location filename="../src/ui/ScenarioEditor.cpp" line="+0"/>
        <source>Vertical values</source>
        <translation>Знаки высот и глубин</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Still-water level (m)</source>
        <translation>Уровень воды в покое (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Water-level assumption</source>
        <translation>Допущение об уровне воды</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Subsidence (m, optional)</source>
        <translation>Оседание (m, необязательно)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Shoreline extraction rule</source>
        <translation>Правило выделения береговой линии</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Wetting threshold (m)</source>
        <translation>Порог затопления (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Minimum water depth (m)</source>
        <translation>Минимальная глубина воды (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Display island area (m2)</source>
        <translation>Порог площади островов для показа (m2)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Display channel width (m)</source>
        <translation>Порог ширины проток для показа (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Roughness representation</source>
        <translation>Представление шероховатости</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Structures representation</source>
        <translation>Представление сооружений</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>topobathymetry</source>
        <translation>Рельеф и батиметрия</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>roughness</source>
        <translation>Шероховатость</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>structures</source>
        <translation>Сооружения</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Raster file</source>
        <translation>Файл растра</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Asset SHA-256</source>
        <translation>SHA-256 файла</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Format</source>
        <translation>Формат</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source X resolution</source>
        <translation>Разрешение источника по X</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Source Y resolution</source>
        <translation>Разрешение источника по Y</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Value uncertainty</source>
        <translation>Неопределённость значения</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Physical quantity</source>
        <translation>Физическая величина</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Quantity units</source>
        <translation>Единицы величины</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>NODATA policy</source>
        <translation>Обработка NODATA</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Gap-fill rule</source>
        <translation>Правило заполнения пропусков</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Resampling pipeline</source>
        <translation>Порядок пересчёта на другую сетку</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Pipeline SHA-256</source>
        <translation>SHA-256 порядка пересчёта</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Interface source-grid column</source>
        <translation>Столбец исходной сетки на границе стыка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Tangent refinement ratio (2..64)</source>
        <translation>Кратность сгущения вдоль стыка (2..64)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coastal time substeps (2..64)</source>
        <translation>Подшаги по времени в прибрежной области (2..64)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Spatial mapping</source>
        <translation>Перенос между сетками</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Time interpolation</source>
        <translation>Интерполяция по времени</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Flux register</source>
        <translation>Регистр потоков</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Drag coefficient (0..10)</source>
        <translation>Коэффициент сопротивления (0..10)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Characteristic length (m)</source>
        <translation>Характерная длина (m)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Minimum fluid porosity (0..1)</source>
        <translation>Минимальная доля объёма для жидкости (0..1)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Load screening threshold (N, optional)</source>
        <translation>Порог проверки нагрузки (N, необязательно)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Output directory</source>
        <translation>Каталог результатов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Run id</source>
        <translation>Идентификатор расчёта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Snapshot interval (steps)</source>
        <translation>Интервал записи кадров (в шагах)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Coastal output</source>
        <translation>Формат прибрежных результатов</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Save checkpoints</source>
        <translation>Сохранять контрольные точки</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Checkpoint interval (s)</source>
        <translation>Интервал контрольных точек (s)</translation>
    </message>
</context>
<context>
    <name>SimulationRunnerWidget</name>
    <message>
        <location filename="../src/ui/SimulationRunnerWidget.cpp" line="+125"/>
        <source>queued</source>
        <translation>в очереди</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>preparing</source>
        <translation>подготовка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>active</source>
        <translation>выполняется</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>cancelling</source>
        <translation>отменяется</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>completed</source>
        <translation>завершён</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>failed</source>
        <translation>ошибка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>cancelled</source>
        <translation>отменён</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>interrupted</source>
        <translation>прерван</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>unsupported_version</source>
        <translation>версия не поддерживается</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+2"/>
        <source>corrupt</source>
        <translation>запись повреждена</translation>
    </message>
    <message>
        <location line="+70"/>
        <source>Preflight tool could not start: %1</source>
        <translation>Не удалось запустить средство предварительной проверки: %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Configuration preflight exceeded its 120 second limit.</source>
        <translation>Предварительная проверка конфигурации заняла более 120 секунд.</translation>
    </message>
    <message>
        <location line="+38"/>
        <source>Wait for the active calculation before changing its solver.</source>
        <translation>Дождитесь окончания расчёта, чтобы сменить решатель.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Select an existing regular solver library file.</source>
        <translation>Выберите существующий файл библиотеки решателя.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Wait for the active calculation or check to finish.</source>
        <translation>Дождитесь окончания расчёта или проверки.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Solver inspection cancelled.</source>
        <translation>Проверка решателя отменена.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Solver selection changed; the obsolete inspection was discarded.</source>
        <translation>Решатель изменился, результат прежней проверки отброшен.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Solver %1 %2, ABI %3 checked in an isolated process.</source>
        <translation>Решатель %1 %2, ABI %3 проверен в изолированном процессе.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Checking solver identity and capabilities in an isolated process…</source>
        <translation>Проверяем идентификатор и возможности решателя в изолированном процессе…</translation>
    </message>
    <message>
        <location line="+60"/>
        <source>Close active simulation</source>
        <translation>Закрытие окна с активным расчётом</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>This window owns an active calculation or data operation. Cancel it and close after it stops? Queued requests will remain available.</source>
        <translation>В этом окне выполняется расчёт или обработка данных. Отменить операцию и закрыть окно после её остановки? Запросы в очереди сохранятся.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Cancel Run and Close</source>
        <translation>Отменить расчёт и закрыть</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Keep Window Open</source>
        <translation>Оставить окно открытым</translation>
    </message>
    <message>
        <location line="+52"/>
        <location line="+771"/>
        <location line="+1458"/>
        <source>Status: %1</source>
        <translation>Состояние: %1</translation>
    </message>
    <message>
        <location line="-2213"/>
        <location line="+2155"/>
        <source>Solver library:</source>
        <translation>Библиотека решателя:</translation>
    </message>
    <message>
        <location line="-2151"/>
        <location line="+2153"/>
        <source>Select a compatible solver library; preparation and viewing work without it...</source>
        <translation>Выберите совместимый решатель (для подготовки и просмотра не требуется)…</translation>
    </message>
    <message>
        <location line="-2141"/>
        <location line="+34"/>
        <source>Browse...</source>
        <translation>Обзор...</translation>
    </message>
    <message>
        <location line="-30"/>
        <source>Select Solver Library</source>
        <translation>Выберите библиотеку решателя</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Select Simulator</source>
        <translation>Выберите программу расчёта</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Solver Libraries (*.dll *.so *.dylib);;All Files (*)</source>
        <translation>Библиотеки решателей (*.dll *.so *.dylib);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Executables (*.exe);;All Files (*)</source>
        <translation>Исполняемые файлы (*.exe);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+5"/>
        <location line="+9"/>
        <source>Solver Unavailable</source>
        <translation>Решатель недоступен</translation>
    </message>
    <message>
        <location line="-5"/>
        <source>Check Solver</source>
        <translation>Проверить решатель</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Bathymetry:</source>
        <translation>Батиметрия:</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Bathymetry prepared by the application (ASC, Z or HDF5)...</source>
        <translation>Подготовленная батиметрия (ASC, Z или HDF5)…</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Select Bathymetry</source>
        <translation>Выберите батиметрию</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Grid Files (*.asc *.z *.h5 *.hdf5);;ASC Files (*.asc);;Z Files (*.z);;HDF5 Files (*.h5 *.hdf5);;All Files (*)</source>
        <translation>Файлы сеток (*.asc *.z *.h5 *.hdf5);;Файлы ASC (*.asc);;Файлы Z (*.z);;Файлы HDF5 (*.h5 *.hdf5);;Все файлы (*)</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Run Profile — Input, Output, Checkpoints and Limits</source>
        <translation>Профиль расчёта — данные, результаты, контрольные точки и ограничения</translation>
    </message>
    <message>
        <location line="+27"/>
        <location line="+7"/>
        <location line="+1740"/>
        <source>New run (no restart parent)</source>
        <translation>Новый расчёт (без продолжения)</translation>
    </message>
    <message>
        <location line="-1744"/>
        <source>Clear Restart Parent</source>
        <translation>Сбросить исходный расчёт</translation>
    </message>
    <message>
        <location line="+10"/>
        <location line="+2058"/>
        <source>Queue Simulation</source>
        <translation>Поставить расчёт в очередь</translation>
    </message>
    <message>
        <location line="-2053"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cancel Selected Queued</source>
        <translation>Отменить запрос в очереди</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Cancel Preflight</source>
        <translation>Отменить проверку</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Add to DLL queue</source>
        <translation>Добавить в очередь DLL</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Start DLL queue</source>
        <translation>Запустить очередь DLL</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Pause after current</source>
        <translation>Пауза после текущего</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Cancel queue preparation</source>
        <translation>Отменить подготовку очереди</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Status: Idle</source>
        <translation>Состояние: ожидание</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Run queue and history:</source>
        <translation>Очередь и история расчётов:</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>History is loading…</source>
        <translation>Загрузка истории…</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Open Result</source>
        <translation>Открыть результат</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Inputs Folder</source>
        <translation>Каталог входных данных</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Diagnostics Folder</source>
        <translation>Каталог диагностики</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Repeat with Changes</source>
        <translation>Повторить с изменениями</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Restart from Checkpoint</source>
        <translation>Продолжить с контрольной точки</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Inspect Run</source>
        <translation>Сведения о расчёте</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Recover Interrupted Run</source>
        <translation>Восстановить прерванный расчёт</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Cancel History Operation</source>
        <translation>Отменить операцию с историей</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Refresh History</source>
        <translation>Обновить историю</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Configuration validation, effective config and diagnostics:</source>
        <translation>Проверка конфигурации, итоговые настройки и диагностика:</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Check Model and Solver</source>
        <translation>Проверить модель и решатель</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Check</source>
        <translation>Проверка</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>State</source>
        <translation>Состояние</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Details</source>
        <translation>Подробности</translation>
    </message>
    <message>
        <location line="+175"/>
        <location line="+5"/>
        <location line="+4"/>
        <location line="+5"/>
        <location line="+21"/>
        <location line="+7"/>
        <location line="+9"/>
        <source>Error</source>
        <translation>Ошибка</translation>
    </message>
    <message>
        <location line="-51"/>
        <source>No parameter set is selected.</source>
        <translation>Набор параметров не выбран.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Please select a bathymetry file.</source>
        <translation>Выберите файл батиметрии.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Bathymetry file not found: %1</source>
        <translation>Файл батиметрии не найден: %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Unsupported bathymetry extension for %1. Use .asc or .z.</source>
        <translation>Неподдерживаемое расширение файла батиметрии %1. Используйте .asc или .z.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Status: Cannot use durable run storage. %1</source>
        <translation>Состояние: хранилище расчётов недоступно. %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cannot create request directory: %1</source>
        <translation>Не удалось создать каталог запроса: %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Cannot create the private preflight marker: %1</source>
        <translation>Не удалось создать служебный файл предварительной проверки: %1</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Cannot write immutable run parameter snapshot: %1
%2</source>
        <translation>Не удалось зафиксировать набор параметров расчёта: %1
%2</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Run request rejected</source>
        <translation>Запрос на расчёт отклонён</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Status: Cannot retain run inputs. %1</source>
        <translation>Состояние: не удалось сохранить входные данные расчёта. %1</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Preparing durable run inputs and checking restart data...</source>
        <translation>Сохраняем входные данные и проверяем данные для продолжения…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Preparing run inputs %1</source>
        <translation>Состояние: подготовка входных данных расчёта %1</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Preflight cancelled.</source>
        <translation>Предварительная проверка отменена.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>RunConfig exceeds 4 MiB or cannot be read.</source>
        <translation>Размер RunConfig превышает 4 MiB или файл не читается.</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Status: Durable application storage is unavailable; the calculation cannot be journaled.</source>
        <translation>Состояние: хранилище приложения недоступно. Расчёт нельзя записать в журнал.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Preparing calculation data in the application for solver %1.
</source>
        <translation>Подготовка данных расчёта для решателя %1.
</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Status: Cancellation requested; waiting for the solver to stop.</source>
        <translation>Состояние: запрошена отмена, ждём остановки решателя.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Calculating %1/%2, t = %3 s</source>
        <translation>Состояние: расчёт %1/%2, t = %3 s</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Status: Preparing data for %1</source>
        <translation>Состояние: подготовка данных для %1</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Queue finalization failed unexpectedly.</source>
        <translation>Не удалось сохранить итог работы с очередью.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Status: The solver stopped; saving its queue outcome…</source>
        <translation>Состояние: решатель остановлен, сохраняем итог в очереди…</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Queue receipt requires attention: %1
</source>
        <translation>Проверьте запись о состоянии очереди: %1
</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>Status: Calculation finished; results are ready.</source>
        <translation>Состояние: расчёт завершён, результаты готовы.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Calculation cancelled.</source>
        <translation>Состояние: расчёт отменён.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Status: Solver failed — %1</source>
        <translation>Состояние: сбой решателя — %1</translation>
    </message>
    <message>
        <location line="+24"/>
        <location line="+12"/>
        <source>Queue preparation failed unexpectedly.</source>
        <translation>Не удалось подготовить очередь.</translation>
    </message>
    <message>
        <location line="-10"/>
        <source>Queued %1 with owned sources and numerical input. Start the DLL queue explicitly.</source>
        <translation>Расчёт %1 добавлен в очередь вместе с источниками данных и численными параметрами. Чтобы начать расчёт, запустите очередь DLL.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Queue preparation stopped: %1</source>
        <translation>Подготовка очереди остановлена: %1</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Preparing an immutable queued model; no calculation is running for this new entry.</source>
        <translation>Фиксируем модель для постановки в очередь. Этот расчёт ещё не запущен.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Pinned-provider DLL queues currently require Windows. Immediate solver runs remain available.</source>
        <translation>Очередь DLL с закреплённым решателем пока доступна только в Windows. Можно запускать решатель напрямую.</translation>
    </message>
    <message>
        <location line="+33"/>
        <location line="+29"/>
        <source>DLL dispatch failed unexpectedly.</source>
        <translation>Не удалось передать расчёт решателю DLL.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Status: Verifying the next queued numerical snapshot and provider…</source>
        <translation>Состояние: проверяем численные данные и решатель следующего расчёта в очереди…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Status: Acquiring the DLL calculation dispatcher…</source>
        <translation>Состояние: получаем доступ к диспетчеру расчётов DLL…</translation>
    </message>
    <message>
        <location line="+11"/>
        <location line="+8"/>
        <source>Queue cancellation finalization failed unexpectedly.</source>
        <translation>Не удалось завершить отмену расчёта в очереди.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>
%1 %2</source>
        <translation>
%1 %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Validating new request %1 (stage %2/3)</source>
        <translation>Состояние: проверка запроса %1 (этап %2/3)</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Configuration tool output exceeded the 4 MiB diagnostic limit.</source>
        <translation>Вывод средства настройки превысил предел диагностики 4 MiB.</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>Configuration preflight failed (exit %1). The request was not queued.</source>
        <translation>Ошибка предварительной проверки конфигурации (код выхода %1). Запрос не добавлен в очередь.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>The backend dry-run did not return a canonical effective config.</source>
        <translation>При пробном запуске решатель не вернул итоговую конфигурацию в каноническом формате.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Could not persist the configuration preflight diagnostics.</source>
        <translation>Не удалось сохранить диагностику предварительной проверки.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Validation and dry-run passed. Queued %1.</source>
        <translation>Проверка и пробный запуск выполнены. Запрос %1 добавлен в очередь.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Status: Queued %1</source>
        <translation>Состояние: %1 в очереди</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Status: Waiting for run input preparation to stop.</source>
        <translation>Состояние: ждём остановки подготовки входных данных.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Status: Preflight stopped — %1</source>
        <translation>Состояние: предварительная проверка прервана — %1</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Preflight cancelled. No request was queued.</source>
        <translation>Предварительная проверка отменена. Запрос не добавлен в очередь.</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Status: Cancellation requested; the isolated solver will be stopped after its grace period.</source>
        <translation>Состояние: запрошена отмена. Изолированный процесс решателя остановится по истечении времени на штатное завершение.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Stopping the isolated solver inspection…</source>
        <translation>Прерываем проверку решателя в изолированном процессе…</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Status: Cancellation requested...</source>
        <translation>Состояние: запрошена отмена…</translation>
    </message>
    <message>
        <location line="+107"/>
        <source>Run preparation cancelled before solver launch.</source>
        <translation>Подготовка расчёта отменена до запуска решателя.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>RunConfig adapter failed (process exit %1).</source>
        <translation>Ошибка адаптера RunConfig (код выхода %1).</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Status: Running in isolated job...</source>
        <translation>Состояние: выполняется в изолированном задании…</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Status: Error - %1</source>
        <translation>Состояние: ошибка — %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Required run tool could not be started: %1</source>
        <translation>Не удалось запустить инструмент расчёта: %1</translation>
    </message>
    <message>
        <location line="+107"/>
        <source>Status: Cancelled before solver launch</source>
        <translation>Состояние: отменено до запуска решателя</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Request failed - %1</source>
        <translation>Состояние: запрос завершился с ошибкой — %1</translation>
    </message>
    <message>
        <location line="+41"/>
        <source>Status: Untrusted result package - %1</source>
        <translation>Состояние: не удалось подтвердить пакет результатов — %1</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Status: %1 (%2, exit %3)</source>
        <translation>Состояние: %1 (%2, код выхода %3)</translation>
    </message>
    <message>
        <location line="+58"/>
        <source>Refreshing run history…</source>
        <translation>Обновляем историю расчётов…</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>History refresh failed unexpectedly.</source>
        <translation>Не удалось обновить историю.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Run history is current.</source>
        <translation>История расчётов актуальна.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Run history is incomplete: %1</source>
        <translation>История расчётов неполна: %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>History refresh was superseded or cancelled.</source>
        <translation>Обновление истории заменено новым запросом или отменено.</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>telemetry rejected: %1</source>
        <translation>телеметрия отклонена: %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Library</source>
        <translation>Библиотека</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>CLI</source>
        <translation>CLI</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Cancelling %1</source>
        <translation>Отмена %1</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Reattached %1</source>
        <translation>Восстановлено подключение к %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Running %1</source>
        <translation>Выполняется %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Status: Telemetry for %1 was rejected: %2</source>
        <translation>Состояние: телеметрия расчёта %1 отклонена: %2</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Reattached runner ended without a terminal manifest.</source>
        <translation>Подключённый процесс расчёта завершился без итогового манифеста.</translation>
    </message>
    <message>
        <location line="+23"/>
        <source>Monitoring %1 (owned by another UI)</source>
        <translation>Наблюдаем за %1 (управляется из другого экземпляра приложения)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Status: Run %1 is owned by another live UI; monitoring only</source>
        <translation>Состояние: расчёт %1 управляется из другого экземпляра приложения, доступно наблюдение</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Status: Reattached; cancellation pending</source>
        <translation>Состояние: подключение восстановлено, ожидается отмена</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Reattached to runner via durable run contract</source>
        <translation>Состояние: подключение к процессу восстановлено по сохранённой записи расчёта</translation>
    </message>
    <message>
        <location line="+40"/>
        <source>Queued cancellation failed unexpectedly.</source>
        <translation>Не удалось отменить расчёт в очереди.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Queued DLL calculation cancelled before dispatch.</source>
        <translation>Расчёт DLL отменён до передачи решателю.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Queued cancellation was withdrawn before publication.</source>
        <translation>Запрос отмены отозван до записи решения.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Queued intent changed before cancellation.</source>
        <translation>Запрос в очереди изменился до отмены.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Status: %1 is no longer queued; catalog refreshed</source>
        <translation>Состояние: %1 уже вне очереди, журнал обновлён</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Status: Unable to cancel queued run %1: %2</source>
        <translation>Состояние: не удалось отменить расчёт %1 в очереди: %2</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Status: Queued run %1 cancelled before dispatch</source>
        <translation>Состояние: расчёт %1 отменён до передачи решателю</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>Solver-library checkpoint restart is not supported. Repeat with Changes creates a new calculation.</source>
        <translation>Библиотека решателя не поддерживает продолжение с контрольной точки. Команда «Повторить с изменениями» создаёт новый расчёт.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Run ownership is inconsistent; preserve its files and inspect the history diagnostic: %1</source>
        <translation>Записи о владельце расчёта противоречат друг другу. Сохраните файлы и проверьте диагностику в истории: %1</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Recovery is unavailable while the run ownership records disagree: %1</source>
        <translation>Восстановление недоступно, пока записи о владельце расчёта противоречат друг другу: %1</translation>
    </message>
    <message>
        <location line="+37"/>
        <source>Status: Verifying and restoring the run&apos;s owned inputs…</source>
        <translation>Состояние: проверяем и восстанавливаем сохранённые входные данные расчёта…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Reconciling the abandoned run…</source>
        <translation>Состояние: сверяем записи о прерванном расчёте…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Verifying the result against the completed run record…</source>
        <translation>Состояние: сверяем результат с записью о завершении расчёта…</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Verifying run diagnostics…</source>
        <translation>Состояние: проверяем диагностику расчёта…</translation>
    </message>
    <message>
        <location line="+17"/>
        <source>The selected solver result or its completed record changed during verification.</source>
        <translation>Выбранный результат или запись о завершении изменились во время проверки.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Status: History operation cancelled.</source>
        <translation>Состояние: операция с историей отменена.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: History operation failed: %1</source>
        <translation>Состояние: ошибка операции с историей: %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Run inputs opened in a new unsaved project.</source>
        <translation>Состояние: входные данные расчёта открыты в новом несохранённом проекте.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Run recovery completed; the durable history has been refreshed.</source>
        <translation>Состояние: расчёт восстановлен, история обновлена.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Verified solver result sent to the result viewer.</source>
        <translation>Состояние: проверенный результат передан в окно просмотра результатов.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Status: Verified run diagnostics are available below.</source>
        <translation>Состояние: проверенная диагностика расчёта доступна ниже.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Run-start ownership record disappeared.</source>
        <translation>Запись о запуске расчёта исчезла.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Queued origin is no longer admitted.</source>
        <translation>Исходный запрос из очереди больше недоступен.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Run journal is invalid or unsupported.</source>
        <translation>Журнал расчёта повреждён или имеет неподдерживаемый формат.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>History operation failed unexpectedly.</source>
        <translation>Не удалось выполнить операцию с историей.</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Status: Cancelling the history operation…</source>
        <translation>Состояние: отменяем операцию с историей…</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Status: Selected run has no completed result package: %1</source>
        <translation>Состояние: у выбранного расчёта нет готового пакета результатов: %1</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Status: Could not open %1</source>
        <translation>Состояние: не удалось открыть %1</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Status: Solver-library checkpoint restart is not supported. Use Repeat with Changes.</source>
        <translation>Состояние: библиотека решателя не поддерживает продолжение с контрольной точки. Используйте «Повторить с изменениями».</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Restart parent: %1. Its manifest/checkpoint will be verified before queuing; the runner checks compatibility.</source>
        <translation>Исходный расчёт для продолжения: %1. Манифест и контрольная точка будут проверены перед постановкой в очередь. Совместимость проверит программа запуска.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>elapsed %1</source>
        <translation>прошло %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>RAM %1 (peak %2)</source>
        <translation>ОЗУ %1 (пик %2)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>staging %1</source>
        <translation>файлы подготовки %1</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>health %1</source>
        <translation>состояние %1</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>%1%</source>
        <translation>%1%</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>ETA %1</source>
        <translation>осталось %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>checkpoint %1</source>
        <translation>контрольная точка %1</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>max CFL %1</source>
        <translation>макс. CFL %1</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Status: %1 - %2</source>
        <translation>Состояние: %1 — %2</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>Status: Queued request %1 is not dispatchable: %2</source>
        <translation>Состояние: запрос %1 из очереди нельзя запустить: %2</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>Status: Resuming queued dispatch from validated RunConfig...</source>
        <translation>Состояние: возобновляем очередь по проверенному RunConfig…</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Status: Preparing queued RunConfig...</source>
        <translation>Состояние: готовим RunConfig из очереди…</translation>
    </message>
    <message>
        <location line="+62"/>
        <source>Model changed</source>
        <translation>Модель изменилась</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Recheck</source>
        <translation>Проверить снова</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Run checks its final owned input again.</source>
        <translation>При запуске расчёта окончательные входные данные проверяются повторно.</translation>
    </message>
    <message>
        <location line="+54"/>
        <source>Model changed; the obsolete check was discarded.</source>
        <translation>Модель изменилась, результат прежней проверки отброшен.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Model check cancelled.</source>
        <translation>Проверка модели отменена.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Model and provider capabilities checked. Run prepares and validates its final owned snapshot.</source>
        <translation>Модель и возможности решателя проверены. При запуске расчёта входные данные будут зафиксированы и проверены.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Checking input data, effective output, resources and provider capabilities…</source>
        <translation>Проверяем входные данные, параметры вывода, ресурсы и возможности решателя…</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Cancelling the model check…</source>
        <translation>Отменяем проверку модели…</translation>
    </message>
    <message>
        <location line="+35"/>
        <source>These source import settings require a prepared canonical scenario for the CLI engine. Prepare the domain and save its scenario first.</source>
        <translation>Для этих настроек импорта источника данных решателю в режиме командной строки нужен подготовленный канонический сценарий. Сначала подготовьте расчётную область и сохраните её сценарий.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>The isolated solver timeout must be between 1 second and 7 days. Update the run profile before starting.</source>
        <translation>Предельное время работы изолированного решателя должно составлять от 1 секунды до 7 суток. Перед запуском измените профиль расчёта.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Building geometry requires a solver library supporting the building API. The CLI engine cannot accept this catalog; choose a compatible solver library before running.</source>
        <translation>Для геометрии зданий нужна библиотека решателя с поддержкой API зданий. Решатель в режиме командной строки не принимает этот каталог. Перед расчётом выберите совместимую библиотеку.</translation>
    </message>
    <message>
        <location line="+20"/>
        <source>Building method: sealed rigid obstacles on one Cartesian grid. Published object forces and moments contain the hydrostatic pressure component only, about each recorded reference point. Solver support and geometry are checked before calculation. Structural strength and RF compliance are not calculated.</source>
        <translation>Модель зданий: непроницаемые жёсткие препятствия на одной декартовой сетке. Результаты содержат только гидростатическую составляющую сил и моментов относительно заданной для каждого объекта опорной точки. Поддержка решателем и геометрия проверяются перед расчётом. Прочность конструкций не рассчитывается, соответствие требованиям RF не проверяется.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Solver backend:</source>
        <translation>Программа решателя:</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Path to simulator executable (optional — viewing works without it)...</source>
        <translation>Путь к программе расчёта (необязательно для просмотра)…</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Run Simulation</source>
        <translation>Запустить расчёт</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>DLL queue: %1; %2 pending. Opening the application leaves it paused. Each entry keeps its own model and solver identity. Checkpoint continuation is unavailable. Pinned-provider queue support currently requires Windows.</source>
        <translation>Очередь DLL: %1, в ожидании %2. При открытии приложения очередь приостановлена. Каждый запрос хранит свою модель и идентификатор решателя. Продолжение с контрольной точки недоступно. Очередь с закреплённым решателем пока поддерживается только в Windows.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>started by this window</source>
        <translation>запущена из этого окна</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>paused</source>
        <translation>приостановлена</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Solver libraries run in a separate application process. Cancel requests a cooperative stop, then ends an unresponsive host after a grace period. The run profile sets the hard time limit.</source>
        <translation>Библиотека решателя работает в отдельном процессе. При отмене сначала запрашивается штатная остановка. Если процесс не отвечает за отведённое время, он завершается принудительно. Предельное время работы задаётся в профиле расчёта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Closing this window requests cancellation of its active run and stops the runner after a grace period. Queued requests stay in history and resume when a UI dispatcher is available.</source>
        <translation>При закрытии окна запрашивается отмена его активного расчёта. Программа запуска останавливается после паузы на штатное завершение. Запросы в очереди сохраняются в истории и продолжают выполняться, когда доступен диспетчер приложения.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Pinned-provider DLL queues currently require Windows.</source>
        <translation>Очередь DLL с закреплённым решателем пока доступна только в Windows.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>The application prepares the data and checks solver compatibility before calculation.</source>
        <translation>Приложение подготовит данные и проверит совместимость решателя перед расчётом.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>No compatible solver is configured. Preparation and result viewing are available.</source>
        <translation>Совместимый решатель не настроен. Подготовка данных и просмотр результатов доступны.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Status: Correct the run profile values before starting.</source>
        <translation>Состояние: перед запуском исправьте параметры профиля расчёта.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: No compatible solver installed — select a solver library. Preparation and viewing are available.</source>
        <translation>Состояние: совместимый решатель не установлен. Выберите библиотеку решателя. Подготовка данных и просмотр доступны.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Select valid calculation inputs before starting.</source>
        <translation>Состояние: перед запуском выберите подходящие входные данные расчёта.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Ready to prepare data; solver compatibility will be checked at start.</source>
        <translation>Состояние: можно начать подготовку данных. Совместимость решателя будет проверена при запуске.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Repair the project inputs before queuing a new simulation.</source>
        <translation>Исправьте входные данные проекта перед постановкой расчёта в очередь.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Status: Correct the run profile values before queuing.</source>
        <translation>Состояние: перед постановкой в очередь исправьте параметры профиля расчёта.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Select an existing canonical RunConfig JSON.</source>
        <translation>Состояние: выберите существующий канонический RunConfig JSON.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle - repair the project inputs before queuing a simulation</source>
        <translation>Состояние: ожидание — исправьте входные данные перед постановкой расчёта в очередь</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle (stable runner toolchain and inputs ready)</source>
        <translation>Состояние: ожидание (инструменты запуска и входные данные готовы)</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Status: Idle - tsunami-config/tsunami-run toolchain not found</source>
        <translation>Состояние: ожидание — инструменты tsunami-config/tsunami-run не найдены</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle - bathymetry not selected</source>
        <translation>Состояние: ожидание — батиметрия не выбрана</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle - bathymetry not found at the given path</source>
        <translation>Состояние: ожидание — батиметрия не найдена по указанному пути</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle - parameters not selected</source>
        <translation>Состояние: ожидание — параметры не выбраны</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle — solver backend not configured (results viewing available)</source>
        <translation>Состояние: ожидание — решатель не настроен (просмотр результатов доступен)</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Status: Idle — solver backend not found at the given path</source>
        <translation>Состояние: ожидание — решатель не найден по указанному пути</translation>
    </message>
</context>
<context>
    <name>SolverDispatcher</name>
    <message>
        <location filename="../src/solver/SolverDispatcher.cpp" line="+49"/>
        <source>Solver host received an invalid application storage context.</source>
        <translation>Процесс решателя получил недопустимые параметры хранилища приложения.</translation>
    </message>
</context>
<context>
    <name>SolverHostProtocol</name>
    <message>
        <location filename="../src/solver/SolverHostProtocol.cpp" line="+112"/>
        <source>Host request model identity is invalid.</source>
        <translation>Неверно указана модель в запросе к процессу решателя.</translation>
    </message>
</context>
<context>
    <name>WorkspaceAssistantHost</name>
    <message>
        <location filename="../src/assistant/WorkspaceAssistantHost.cpp" line="+35"/>
        <source>You are the assistant of TsunamiSimUI, an application for tsunami modelling: terrain (bathymetry), calculation parameters and result packages of calculations shown as layers of a map. Use the tools to look at the open project before answering; never invent values, layer ids or files. Tools that change the project need the user&apos;s approval: before calling one, say in one sentence what you will change. Depths and heights are in metres and times in seconds unless a tool says otherwise. Answer briefly, in the language of the user.</source>
        <translation>You are the assistant of TsunamiSimUI, an application for tsunami modelling: terrain (bathymetry), calculation parameters and result packages of calculations shown as layers of a map. Use the tools to look at the open project before answering; never invent values, layer ids or files. Tools that change the project need the user&apos;s approval: before calling one, say in one sentence what you will change. Depths and heights are in metres and times in seconds unless a tool says otherwise. Answer briefly, in the language of the user.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>
Open project: %1.</source>
        <translation>
Open project: %1.</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>untitled</source>
        <translation>untitled</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>
Folders the user attached (use their reference):</source>
        <translation>
Folders the user attached (use their reference):</translation>
    </message>
    <message>
        <location line="+49"/>
        <source>%1 Map: %2.</source>
        <translation>%1 Карта: %2.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The map this change was approved for is closed.</source>
        <translation>Карта, для которой было одобрено изменение, закрыта.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Summary of the open project: terrain, parameters, layers and the selected result.</source>
        <translation>Сведения об открытом проекте: рельеф, параметры, слои и выбранный результат.</translation>
    </message>
    <message>
        <location line="+2"/>
        <location line="+27"/>
        <location line="+17"/>
        <location line="+42"/>
        <source>The window has no project.</source>
        <translation>В окне нет открытого проекта.</translation>
    </message>
    <message>
        <location line="-61"/>
        <source>The layers of the map with visibility, palette and range.</source>
        <translation>Слои карты с видимостью, палитрой и диапазоном значений.</translation>
    </message>
    <message>
        <location line="+11"/>
        <source>Values of a layer at grid cells (row 0 is the northern row, column 0 the western column). Terrain values are in metres as loaded (positive values are water depth). A result layer must be the selected result.</source>
        <translation>Значения слоя в ячейках сетки (строка 0 — северная, столбец 0 — западный). Рельеф в метрах, как в исходных данных (положительные значения — глубина воды). Слой результата должен быть выбран.</translation>
    </message>
    <message>
        <location line="+3"/>
        <location line="+123"/>
        <source>Layer id from list_layers</source>
        <translation>Идентификатор слоя из list_layers</translation>
    </message>
    <message>
        <location line="-122"/>
        <source>Up to 32 cells as objects {&quot;row&quot;: int, &quot;col&quot;: int}</source>
        <translation>До 32 ячеек в виде объектов {&quot;row&quot;: int, &quot;col&quot;: int}</translation>
    </message>
    <message>
        <location line="+7"/>
        <location line="+74"/>
        <source>There is no layer &apos;%1&apos;; call list_layers.</source>
        <translation>Слой «%1» отсутствует. Вызовите list_layers.</translation>
    </message>
    <message>
        <location line="-72"/>
        <source>Give at least one cell.</source>
        <translation>Укажите хотя бы одну ячейку.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Layer &apos;%1&apos; is not the selected result; call select_layer first.</source>
        <translation>Слой «%1» не выбран как результат. Сначала вызовите select_layer.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Layer &apos;%1&apos; has no cell values.</source>
        <translation>У слоя «%1» нет значений в ячейках.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The terrain is not loaded.</source>
        <translation>Рельеф не загружен.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Each cell needs integer &apos;row&apos; and &apos;col&apos;.</source>
        <translation>Для каждой ячейки укажите целые значения «row» и «col».</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>outside the %1 x %2 grid</source>
        <translation>за пределами сетки %1 x %2</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>The calculation parameters of the project (time step, steps, grid, sources).</source>
        <translation>Параметры расчёта в проекте (шаг по времени, число шагов, расчётная сетка, очаги).</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The project&apos;s parameter file is missing; repair the inputs first.</source>
        <translation>Файл параметров проекта отсутствует. Сначала восстановите исходные данные.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Names of the colour palettes that can be applied to a layer.</source>
        <translation>Названия палитр, доступных для слоя.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>Make a result layer the selected result: the legend, cursor probe and analysis follow it.</source>
        <translation>Выбрать слой результата для легенды, просмотра значений под курсором и анализа.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Result layer id from list_layers</source>
        <translation>Идентификатор слоя результата из list_layers</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The layer cannot be selected.</source>
        <translation>Не удалось выбрать слой.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The frame loads in the background; read values after it is shown.</source>
        <translation>Кадр загружается в фоновом режиме. Считайте значения после его появления.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>There is no layer &apos;%1&apos;.</source>
        <translation>Слой «%1» отсутствует.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>&apos;%1&apos; is not a result layer.</source>
        <translation>Слой «%1» не содержит результатов расчёта.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Select the result «%1» for the legend, probe and analysis.</source>
        <translation>Выбрать результат «%1» для легенды, просмотра значений под курсором и анализа.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>&apos;%1&apos; has no colour scale.</source>
        <translation>У слоя «%1» нет цветовой шкалы.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The layer is not in this view.</source>
        <translation>Слой отсутствует в этом окне карты.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>There is no palette &apos;%1&apos;; call list_palettes.</source>
        <translation>Палитра «%1» отсутствует. Вызовите list_palettes.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Give either automatic or minimum and maximum.</source>
        <translation>Укажите либо automatic, либо минимум и максимум.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Give both minimum and maximum.</source>
        <translation>Укажите минимум и максимум.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The minimum must be below the maximum.</source>
        <translation>Минимум должен быть меньше максимума.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Nothing would change.</source>
        <translation>Значения уже заданы.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>own scheme</source>
        <translation>собственная схема</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>palette %1 → %2</source>
        <translation>палитра %1 → %2</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>range %1 → %2</source>
        <translation>диапазон %1 → %2</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Layer «%1»: %2.</source>
        <translation>Слой «%1»: %2.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Change the palette and/or the colour range of a layer (one Undo step).</source>
        <translation>Изменить палитру, диапазон цветовой шкалы слоя или оба параметра. Действие отменяется одним шагом.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Palette name from list_palettes</source>
        <translation>Название палитры из list_palettes</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>true: range follows the data</source>
        <translation>true: диапазон определяется по данным</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Lower end of the range</source>
        <translation>Нижняя граница диапазона</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Upper end of the range</source>
        <translation>Верхняя граница диапазона</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>Edit &gt; Undo reverts it.</source>
        <translation>Действие можно отменить через «Правка → Отменить».</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Open a calculation result package from a folder the user attached; its fields become layers.</source>
        <translation>Открыть пакет результатов расчёта из прикреплённой пользователем папки и добавить его поля как слои.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Reference of an attached folder</source>
        <translation>Ссылка на прикреплённую папку</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Unknown folder reference.</source>
        <translation>Неизвестная ссылка на папку.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Loading runs in the background; call list_layers after it finishes.</source>
        <translation>Пакет загружается в фоновом режиме. После загрузки вызовите list_layers.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Unknown folder reference; ask the user to attach the folder.</source>
        <translation>Неизвестная ссылка на папку. Попросите пользователя прикрепить папку.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Open the result package «%1» and add its fields as layers.</source>
        <translation>Открыть пакет результатов «%1» и добавить его поля как слои.</translation>
    </message>
</context>
<context>
    <name>WorkspaceDocument</name>
    <message>
        <location filename="../src/model/WorkspaceDocument.cpp" line="+540"/>
        <source>Register a separate source for this model. Another model uses the existing source.</source>
        <translation>Зарегистрируйте для этой модели отдельный источник. Текущий источник используется другой моделью.</translation>
    </message>
    <message>
        <location line="+885"/>
        <source>workspace current model and execution terrain locators disagree</source>
        <translation>Пути к рельефу текущей модели и к рельефу расчёта не совпадают.</translation>
    </message>
    <message>
        <location line="-54"/>
        <source>workspace.current_model_id does not identify a model</source>
        <translation>В проекте отсутствует модель с указанным текущим идентификатором.</translation>
    </message>
    <message>
        <location line="-19"/>
        <source>workspace.models or current_model_id is invalid</source>
        <translation>Некорректный список моделей или идентификатор текущей модели.</translation>
    </message>
    <message>
        <location line="-363"/>
        <source>Workspace model name, identity, terrain or folder is invalid.</source>
        <translation>Недопустимое имя, идентификатор, путь к рельефу или папка модели.</translation>
    </message>
    <message>
        <location line="-12"/>
        <source>Workspace model count or current model is invalid.</source>
        <translation>Недопустимое количество моделей или неверно указана текущая модель.</translation>
    </message>
    <message>
        <location line="-499"/>
        <source>A project must contain 1 to %1 models.</source>
        <translation>В проекте должно быть от 1 до %1 моделей.</translation>
    </message>
</context>
<context>
    <name>WorkspaceMapTools</name>
    <message>
        <location filename="../src/ui/WorkspaceMapTools.cpp" line="+93"/>
        <source>Analysis tools</source>
        <translation>Инструменты анализа</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>Profile</source>
        <translation>Профиль</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Draw a profile line: click its vertices, Enter or double-click finishes, Esc cancels</source>
        <translation>Щёлкните в каждой вершине профиля. Enter или двойной щелчок завершает ввод, Esc отменяет.</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Clear profile</source>
        <translation>Очистить профиль</translation>
    </message>
    <message>
        <location line="+16"/>
        <source>Gauge</source>
        <translation>Мареограф</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Place a gauge: click a cell of the registered grid</source>
        <translation>Чтобы поставить мареограф, щёлкните в ячейке привязанной сетки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Label</source>
        <translation>Метка</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Add a text label: click a cell. Double-click a label to edit it; right-click it to remove it.</source>
        <translation>Чтобы поставить метку, щёлкните в ячейке. Двойной щелчок по метке открывает правку, щелчок правой кнопкой удаляет её.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Edit label</source>
        <translation>Изменить метку</translation>
    </message>
    <message>
        <location line="+1"/>
        <location line="+466"/>
        <source>Remove label</source>
        <translation>Удалить метку</translation>
    </message>
    <message>
        <location line="-463"/>
        <source>Finish</source>
        <translation>Завершить</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Cancel</source>
        <translation>Отмена</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Sources</source>
        <translation>Очаги</translation>
    </message>
    <message>
        <location line="+129"/>
        <source>A label needs 1–4096 characters and a point inside the displayed grid.</source>
        <translation>Текст метки должен содержать от 1 до 4096 символов, а точка должна находиться внутри показанной сетки.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The annotation limit has been reached.</source>
        <translation>Достигнут предел числа меток.</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>A label needs valid text and grid sample coordinates.</source>
        <translation>Укажите допустимые текст метки и координаты узла сетки.</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>The selected annotation no longer exists.</source>
        <translation>Выбранная метка больше не существует.</translation>
    </message>
    <message>
        <location line="+85"/>
        <source>Click a registered grid cell; Esc cancels.</source>
        <translation>Щёлкните в ячейке привязанной сетки. Esc отменяет ввод.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Click a grid cell to add a label; Esc cancels.</source>
        <translation>Щёлкните в ячейке сетки, чтобы поставить метку. Esc отменяет ввод.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Click profile vertices, then Finish or Enter; Esc cancels.</source>
        <translation>Щёлкните в вершинах профиля, затем нажмите «Завершить» или Enter. Esc отменяет ввод.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>A profile needs at least two distinct points.</source>
        <translation>Для профиля нужны как минимум две разные точки.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>Gauge placement requires a registered ASC grid.</source>
        <translation>Для размещения мареографа нужна привязанная сетка ASC.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>Choose a point inside the registered grid.</source>
        <translation>Выберите точку внутри привязанной сетки.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>An observation point cannot be placed on NoData.</source>
        <translation>Нельзя разместить точку наблюдения в ячейке NoData.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Gauge coordinates exceed the numeric range.</source>
        <translation>Координаты мареографа выходят за пределы числового диапазона.</translation>
    </message>
    <message>
        <location line="+87"/>
        <source>Choose a point inside the displayed grid.</source>
        <translation>Выберите точку внутри показанной сетки.</translation>
    </message>
    <message>
        <location line="+18"/>
        <source>Annotation %1</source>
        <translation>Метка %1</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>Label added. Double-click it to change its text or position.</source>
        <translation>Метка добавлена. Двойной щелчок позволяет изменить текст или положение метки.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>A profile supports at most %1 vertices.</source>
        <translation>В профиле может быть не более %1 вершин.</translation>
    </message>
    <message>
        <location line="+44"/>
        <source>Edit label...</source>
        <translation>Изменить метку…</translation>
    </message>
    <message>
        <location line="+58"/>
        <source>Edit...</source>
        <translation>Изменить…</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Remove</source>
        <translation>Удалить</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>Select an annotation to edit.</source>
        <translation>Выберите метку для изменения.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>Edit map annotation</source>
        <translation>Изменение метки на карте</translation>
    </message>
    <message>
        <location line="+10"/>
        <source>Text</source>
        <translation>Текст</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Column (sample coordinate)</source>
        <translation>Столбец (координата отсчёта)</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>Row (sample coordinate)</source>
        <translation>Строка (координата отсчёта)</translation>
    </message>
</context>
<context>
    <name>assistant::AssistantSession</name>
    <message>
        <location filename="../src/assistant/AssistantSession.cpp" line="+142"/>
        <location line="+13"/>
        <source>The assistant backend is unavailable.</source>
        <translation>Служба ассистента недоступна.</translation>
    </message>
    <message>
        <location line="+65"/>
        <source>The assistant returned a missing or repeated tool call ID.</source>
        <translation>Получен вызов инструмента без идентификатора или с повторяющимся идентификатором.</translation>
    </message>
    <message>
        <location line="+89"/>
        <location line="+101"/>
        <source>Tool call stopped.</source>
        <translation>Вызов инструмента прерван.</translation>
    </message>
    <message>
        <location line="-92"/>
        <location line="+101"/>
        <source>The tool failed during execution.</source>
        <translation>Ошибка при выполнении инструмента.</translation>
    </message>
</context>
<context>
    <name>assistant::ClaudeCliBackend</name>
    <message>
        <location filename="../src/assistant/CommandLineAgents.cpp" line="+290"/>
        <source>Claude is thinking...</source>
        <translation>Claude готовит ответ…</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Claude Code is not installed. Install it (npm install -g @anthropic-ai/claude-code), run claude once to sign in with your Claude account, or give the path to claude.exe in the connection.</source>
        <translation>Claude Code не установлен. Установите его командой «npm install -g @anthropic-ai/claude-code» и запустите «claude» для входа в учётную запись Claude либо укажите путь к claude.exe в настройках подключения.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Claude Code was not found at %1.</source>
        <translation>Claude Code не найден по пути %1.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>The assistant cannot write %1: %2</source>
        <translation>Не удалось записать %1: %2</translation>
    </message>
    <message>
        <location line="+44"/>
        <source>Claude stopped reading messages.</source>
        <translation>Claude перестал принимать сообщения.</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Starting Claude...</source>
        <translation>Запуск Claude…</translation>
    </message>
    <message>
        <location line="+48"/>
        <source>Claude printed a line too long to read.</source>
        <translation>Длина строки в выводе Claude превышает допустимую.</translation>
    </message>
    <message>
        <location line="+9"/>
        <source>The application&apos;s tools did not connect: %1</source>
        <translation>Не удалось подключить инструменты приложения: %1</translation>
    </message>
    <message>
        <location line="+14"/>
        <source>Claude: %1</source>
        <translation>Claude: %1</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>Claude Code could not start: %1</source>
        <translation>Не удалось запустить Claude Code: %1</translation>
    </message>
    <message>
        <location line="+27"/>
        <source>Claude ended without an answer (exit code %1)%2</source>
        <translation>Claude завершился без ответа (код выхода %1)%2</translation>
    </message>
</context>
<context>
    <name>assistant::CodexCliBackend</name>
    <message>
        <location line="+109"/>
        <source>Codex CLI is not installed. Install it (npm install -g @openai/codex), sign in with &quot;codex login&quot;, or give its path in the connection.</source>
        <translation>Codex CLI не установлен. Установите его командой «npm install -g @openai/codex» и выполните «codex login» для входа либо укажите путь к программе в настройках подключения.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>Codex CLI was not found at %1.</source>
        <translation>Codex CLI не найден по пути %1.</translation>
    </message>
    <message>
        <location line="+21"/>
        <source>Starting Codex...</source>
        <translation>Запуск Codex…</translation>
    </message>
    <message>
        <location line="+0"/>
        <source>Codex continues the conversation...</source>
        <translation>Codex продолжает диалог…</translation>
    </message>
    <message>
        <location line="+33"/>
        <source>Codex did not read the message.</source>
        <translation>Codex не принял сообщение.</translation>
    </message>
    <message>
        <location line="+58"/>
        <source>Codex printed a line too long to read.</source>
        <translation>Длина строки в выводе Codex превышает допустимую.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>Codex could not start: %1</source>
        <translation>Не удалось запустить Codex: %1</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Codex: %1</source>
        <translation>Codex: %1</translation>
    </message>
    <message>
        <location line="+7"/>
        <source>Codex ended without an answer (exit code %1)%2</source>
        <translation>Codex завершился без ответа (код выхода %1)%2</translation>
    </message>
</context>
<context>
    <name>assistant::CommandLineAgentBackend</name>
    <message>
        <location line="-740"/>
        <source>No answer is in progress.</source>
        <translation>Сейчас нет активного запроса.</translation>
    </message>
    <message>
        <location line="+90"/>
        <source>The assistant&apos;s working folder cannot be created: %1</source>
        <translation>Не удалось создать рабочую папку ассистента: %1</translation>
    </message>
</context>
<context>
    <name>assistant::FakeAssistantBackend</name>
    <message>
        <location filename="../src/assistant/OpenAiChatBackend.cpp" line="+602"/>
        <source>No scripted assistant reply is available.</source>
        <translation>Нет заранее заданного ответа ассистента.</translation>
    </message>
</context>
<context>
    <name>assistant::McpToolServer</name>
    <message>
        <location filename="../src/assistant/McpToolServer.cpp" line="+106"/>
        <source>The tool server for the assistant could not start: %1</source>
        <translation>Не удалось запустить сервер инструментов ассистента: %1</translation>
    </message>
</context>
<context>
    <name>assistant::OpenAiChatBackend</name>
    <message>
        <location filename="../src/assistant/OpenAiChatBackend.cpp" line="-427"/>
        <source>The assistant provider timed out.</source>
        <translation>Истекло время ожидания ответа от сервера модели.</translation>
    </message>
    <message>
        <location line="+61"/>
        <source>Enter an HTTPS provider URL or an HTTP URL on localhost, 127.0.0.1 or ::1.</source>
        <translation>Укажите адрес сервера по HTTPS. Для localhost, 127.0.0.1 и ::1 допустим HTTP.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>Enter a model name for the assistant provider.</source>
        <translation>Укажите название модели.</translation>
    </message>
    <message>
        <location line="+24"/>
        <source>The assistant provider key could not be read.</source>
        <translation>Не удалось прочитать ключ API сервера модели.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The assistant provider key contains invalid characters.</source>
        <translation>Ключ API сервера модели содержит недопустимые символы.</translation>
    </message>
    <message>
        <location line="+22"/>
        <source>The assistant provider failed TLS verification.</source>
        <translation>Не удалось проверить TLS-соединение с сервером модели.</translation>
    </message>
    <message>
        <location line="+15"/>
        <location line="+144"/>
        <source>The assistant provider response is too large.</source>
        <translation>Размер ответа сервера модели превышает допустимый.</translation>
    </message>
    <message>
        <location line="-133"/>
        <source>The assistant provider sent an oversized event.</source>
        <translation>Размер события от сервера модели превышает допустимый.</translation>
    </message>
    <message>
        <location line="+25"/>
        <source>The assistant provider connection failed. %1</source>
        <translation>Не удалось подключиться к серверу модели. %1</translation>
    </message>
    <message>
        <location line="+12"/>
        <source>The assistant provider redirected to an unapproved address.</source>
        <translation>Сервер модели перенаправил запрос на недопустимый адрес.</translation>
    </message>
    <message>
        <location line="+4"/>
        <source>The assistant provider sent too many redirects.</source>
        <translation>Сервер модели выполнил слишком много перенаправлений.</translation>
    </message>
    <message>
        <location line="+15"/>
        <source>The assistant provider rejected the API key (401).</source>
        <translation>Сервер модели отклонил ключ API (401).</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The assistant provider denied access to the model (403).</source>
        <translation>Сервер отказал в доступе к модели (403).</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The assistant provider could not find the endpoint or model (404).</source>
        <translation>Сервер не нашёл указанный метод API или модель (404).</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The assistant provider rate limit or quota was reached (429).</source>
        <translation>Достигнут лимит частоты запросов или исчерпана квота сервера модели (429).</translation>
    </message>
    <message>
        <location line="+1"/>
        <source>The assistant provider returned HTTP %1.</source>
        <translation>Сервер модели вернул код HTTP %1.</translation>
    </message>
    <message>
        <location line="+13"/>
        <source>The assistant provider stream ended before the response was complete.</source>
        <translation>Поток данных прервался до получения полного ответа от сервера модели.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The assistant provider did not send a complete response.</source>
        <translation>Получен неполный ответ от сервера модели.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The assistant provider sent an invalid tool call.</source>
        <translation>Сервер модели передал недопустимый вызов инструмента.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The assistant provider sent too many tool calls.</source>
        <translation>Сервер модели передал слишком много вызовов инструментов.</translation>
    </message>
    <message>
        <location line="+30"/>
        <source>The assistant provider sent oversized tool arguments.</source>
        <translation>Размер аргументов инструмента от сервера модели превышает допустимый.</translation>
    </message>
    <message>
        <location line="+19"/>
        <source>The assistant provider did not send a response choice.</source>
        <translation>В ответе сервера модели отсутствует вариант ответа.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The assistant provider stream did not complete its tool calls.</source>
        <translation>Поток данных завершился до получения всех частей вызовов инструментов.</translation>
    </message>
    <message>
        <location line="+6"/>
        <source>The assistant provider sent invalid JSON.</source>
        <translation>Сервер модели передал некорректный JSON.</translation>
    </message>
    <message>
        <location line="+5"/>
        <source>The assistant provider reported an error.</source>
        <translation>Сервер модели сообщил об ошибке.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The assistant provider sent an invalid response choice.</source>
        <translation>Сервер модели передал недопустимый вариант ответа.</translation>
    </message>
    <message>
        <location line="+39"/>
        <source>The assistant provider reached its response length limit.</source>
        <translation>Достигнут предел длины ответа сервера модели.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The assistant provider blocked the response with its content filter.</source>
        <translation>Фильтр содержимого сервера модели заблокировал ответ.</translation>
    </message>
    <message>
        <location line="+2"/>
        <source>The assistant provider reported an unsupported finish reason.</source>
        <translation>Сервер модели указал неподдерживаемую причину завершения ответа.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The assistant provider returned an incomplete tool call response.</source>
        <translation>Сервер модели вернул неполный ответ на вызов инструмента.</translation>
    </message>
    <message>
        <location line="+8"/>
        <source>The assistant provider sent an incomplete or duplicate tool call.</source>
        <translation>Сервер модели передал неполный или повторный вызов инструмента.</translation>
    </message>
    <message>
        <location line="+3"/>
        <source>The assistant provider sent invalid JSON tool arguments.</source>
        <translation>Сервер модели передал некорректный JSON в аргументах инструмента.</translation>
    </message>
</context>
</TS>
