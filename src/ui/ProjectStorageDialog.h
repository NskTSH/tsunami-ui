#pragma once

#include "model/ProjectStorage.h"
#include <QDialog>

class QComboBox;
class QLabel;

class ProjectStorageDialog : public QDialog
{
    Q_OBJECT
public:
    explicit ProjectStorageDialog(ProjectStorageMode current, QWidget* parent = nullptr);
    ProjectStorageMode selectedMode() const;

private:
    void updateDescription();
    QComboBox* mode_ = nullptr;
    QLabel* description_ = nullptr;
};
