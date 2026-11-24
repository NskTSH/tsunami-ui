#pragma once

#include "model/ScenarioDocument.h"

#include <atomic>
#include <memory>
#include <optional>

class QWidget;

struct AsyncScenarioSaveResult
{
    std::optional<ScenarioDocument> saved;
    QString error;
    bool cancelled = false;
};

// Runs storage work on a value snapshot while the owner's event loop handles
// progress and cancellation. The caller decides whether to adopt the result.
AsyncScenarioSaveResult RunScenarioSave(QWidget* owner, ScenarioDocument snapshot, QString path,
    std::shared_ptr<std::atomic_bool> cancellation = {});
