# Инструкции для Claude Code — tsunami-ui

## Build & Test
- Кит задаётся переменной окружения: `$env:QT_ROOT_DIR = '<path-to-Qt6>'` (core берётся из соседнего
  `../tsunami-core`; если core не сосед — `-DTSUNAMI_CORE_DIR=<path-to-tsunami-core>`).
- Configure: `cmake --preset windows-msvc-x64`. Build: `cmake --build --preset windows-msvc-x64-release`.
- Tests: `ctest --preset windows-msvc-x64-release`.
- Дерево сборки — `out/build/windows-msvc-x64/Release` (или `build_and_run.bat` для MinGW-кита).
- UI не запускать без аргументов; для проверки — `--release-smoke` / `--workspace-smoke`.

## Зависимость от core
- UI подключает header-only таргет `NskTSH::tsunami-io` из `tsunami-core` (**соседний репозиторий** по конвенции, НЕ submodule, НЕ DLL).
- НЕ копировать сюда исходники солвера/парсеров — только подключать таргет.

## Симулятор — опционален
- UI работает как standalone-просмотрщик: запуск НЕ требует симулятора, просмотр результатов всегда доступен.
- Симулятор (`tsunami-simulator` .exe) ищется лениво (saved → app-local `simulator/` → `$TSUNAMI_SIMULATOR_HOME` → соседний build → PATH);
  нет — кнопка Launch disabled.

## Конвенция путей (ОБЯЗАТЕЛЬНО)
- UI не разрешает `$NSKTSH_DATA` / `$NSKTSH_RESULTS` сам — батиметрию и результаты выбирают явно.
- Без абсолютных путей `F:\` и без путей конкретной машины в файлах репозитория.

## Не трогать
- Каталоги сборки (`build*/`, `.vs/`, `x64/`), бинарники Qt.
- Минимальный набор изменений > крупный рефактор.

## Workflow
- Не коммитить/пушить без явной просьбы.
- Перед завершением: build → smoke-run → diff summary → риски.
- Общение по-русски, код и комментарии на английском.
