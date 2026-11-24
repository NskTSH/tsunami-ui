#include "EngineeringUiAdapters.h"
#include "EngineeringPanel.h"
#include "ui/BuildingEditor.h"
#include "ui/BuildingLoadPanel.h"
#include "model/ResultDataset.h"
#include "model/BuildingLoadSeries.h"
#include <QPointer>
#include <QPushButton>

void EngineeringUiAdapters::connectBuildingSelection(BuildingEditor& buildings, EngineeringPanel& engineering)
{
    QObject::connect(&buildings, &BuildingEditor::buildingSelectionChanged, &engineering,
        [&engineering](const QString& id) { QString error; if (!id.isEmpty() && !engineering.selectBuilding(id, &error)) emit engineering.validationFailed(error); });
}
bool EngineeringUiAdapters::useDisplayedResult(BuildingLoadPanel& loads, ResultDataset& result,
    EngineeringPanel& engineering, QString* error)
{
    const auto series = result.buildingLoads();
    if (!engineering.controller() || !series || loads.series() != series) {
        if (error) *error = QObject::tr("The displayed load source no longer belongs to this admitted result. Select the result again."); return false;
    }
    // Owner-thread metadata/lease copies only. The controller reopens and binds
    // the exact admitted manifest/artifacts on its registered pure IO worker.
    return engineering.controller()->openRecorded(result.directory(), series->runId(),
        series->manifestSha256(), result.sourceLifetime(), error);
}
QPushButton* EngineeringUiAdapters::createUseDisplayedResultButton(BuildingLoadPanel& loads,
    ResultDataset& result, EngineeringPanel& engineering, QWidget* parent)
{
    auto* button = new QPushButton(QObject::tr("Use recorded loads for engineering"), parent);
    button->setObjectName("engineeringUseDisplayedLoads");
    const QPointer<BuildingLoadPanel> loadView(&loads); const QPointer<ResultDataset> dataset(&result); const QPointer<EngineeringPanel> panel(&engineering);
    QObject::connect(button, &QPushButton::clicked, button, [loadView, dataset, panel] {
        if (!panel) return;
        QString error;
        if (!loadView || !dataset) error = QObject::tr("The recorded result view was closed. Open a result package again.");
        else if (useDisplayedResult(*loadView, *dataset, *panel, &error)) return;
        emit panel->validationFailed(error);
    });
    return button;
}
