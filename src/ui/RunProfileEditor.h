#pragma once

#include "model/RunProfile.h"

#include <QHash>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;

// Edits operator preferences. Solver semantics are validated by tsunami-config.
class RunProfileEditor : public QWidget
{
    Q_OBJECT
public:
    explicit RunProfileEditor(QWidget* parent = nullptr);
    void setProfile(const RunProfile& profile);
    RunProfile profile() const { return profile_; }
    bool isValid() const { return valid_; }

signals:
    void profileChanged(const RunProfile& profile);
    void validityChanged(bool valid);

private:
    void edited();
    RunProfile profile_;
    QHash<QString, QLineEdit*> text_;
    QHash<QString, QCheckBox*> flags_;
    QComboBox* engine_ = nullptr;
    QComboBox* mode_ = nullptr;
    QComboBox* execution_ = nullptr;
    QWidget* legacyOptions_ = nullptr;
    QLabel* error_ = nullptr;
    QLabel* note_ = nullptr;
    bool updating_ = false;
    bool valid_ = true;
};
