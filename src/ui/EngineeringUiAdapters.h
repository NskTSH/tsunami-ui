#pragma once
#include <QObject>
class BuildingEditor;
class BuildingLoadPanel;
class EngineeringPanel;
class ResultDataset;
class QPushButton;
class QWidget;

namespace EngineeringUiAdapters {
// Additive host seams. No ownership transfer of Project/ResultDataset and no
// synchronous file reading. App/window ownership remains the common owner.
void connectBuildingSelection(BuildingEditor&, EngineeringPanel&);
bool useDisplayedResult(BuildingLoadPanel&, ResultDataset&, EngineeringPanel&, QString* error = nullptr);
QPushButton* createUseDisplayedResultButton(BuildingLoadPanel&, ResultDataset&,
    EngineeringPanel&, QWidget* parent = nullptr);
}
