# Инструкции для агентов — tsunami-ui

## Назначение
Qt6-десктоп для просмотра/запуска тсунами-симуляций (front-end к tsunami-core).

## Как верифицировать
- Каноническая сборка Windows: задать process-local `QT_ROOT_DIR`, затем
  `cmake --preset windows-msvc-x64` и
  `cmake --build --preset windows-msvc-x64-release`.
- Авторитетное дерево — `out/build/windows-msvc-x64`; legacy `build/Release`
  нельзя использовать или запускать как release/runtime evidence.
- Post-build обязан пройти `Verify-AppLocalRuntime.ps1`; проверка PE/DLL
  статическая и не запускает `TsunamiSimUI.exe`.
- Runtime-smoke допустим только из self-contained release package через
  `Verify-PortableRelease.ps1`, с пустым `PATH` и изолированным профилем.
  `--release-smoke` не создаёт `MainWindow`; `--workspace-smoke` создаёт два
  скрытых окна для ограниченной проверки общего документа и закрывает их.
  Обычный интерактивный UI не запускать автоматически.
- CI Qt6 — headless configure/build/static audit; packaged runtime smoke —
  отдельный явный gate.

## Границы
- Только UI-слой; логику солвера не дублировать — подключать core.
- Большие данные/результаты — через конвенцию путей, не в git.

## Чек-лист перед PR
- [ ] Configure+build зелёные  - [ ] Нет build-артефактов в индексе
- [ ] `TSUNAMI_CORE_DIR` не захардкожен  - [ ] README обновлён при смене сборки
