#include "ProjectStorageDialog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QVBoxLayout>

ProjectStorageDialog::ProjectStorageDialog(const ProjectStorageMode current, QWidget* parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("projectStorageDialog"));
    setWindowTitle(tr("Project data storage"));
    setMinimumWidth(460);
    auto* layout = new QVBoxLayout(this);
    auto* prompt = new QLabel(tr("Choose how to store data in this project:"));
    prompt->setWordWrap(true);
    layout->addWidget(prompt);
    mode_ = new QComboBox;
    mode_->setObjectName(QStringLiteral("projectStorageMode"));
    mode_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    mode_->addItem(tr("External file links"), static_cast<int>(ProjectStorageMode::ExternalLinks));
    mode_->addItem(tr("Include input data; link results"), static_cast<int>(ProjectStorageMode::Hdf5EmbeddedInputs));
    mode_->addItem(tr("Include input data and results"), static_cast<int>(ProjectStorageMode::Hdf5EmbeddedAll));
    const auto choice = current == ProjectStorageMode::EmbeddedInputs ? ProjectStorageMode::Hdf5EmbeddedInputs
        : current == ProjectStorageMode::EmbeddedAll ? ProjectStorageMode::Hdf5EmbeddedAll : current;
    mode_->setCurrentIndex(mode_->findData(static_cast<int>(choice)));
    layout->addWidget(mode_);
    description_ = new QLabel;
    description_->setObjectName(QStringLiteral("projectStorageDescription"));
    description_->setWordWrap(true);
    description_->setMinimumHeight(95);
    layout->addWidget(description_);
    auto* note = new QLabel(tr("Included files remain available if their originals are moved or removed. "
        "External links require access to the original files."));
    note->setWordWrap(true);
    layout->addWidget(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(mode_, &QComboBox::currentIndexChanged, this, [this] { updateDescription(); });
    updateDescription();
}

ProjectStorageMode ProjectStorageDialog::selectedMode() const
{
    return static_cast<ProjectStorageMode>(mode_->currentData().toInt());
}

void ProjectStorageDialog::updateDescription()
{
    switch (selectedMode()) {
    case ProjectStorageMode::ExternalLinks:
        description_->setText(tr("Store workspace settings and relative links to data files. "
            "Move linked data, including computational mesh descriptions and tables, together with the project."));
        break;
    case ProjectStorageMode::EmbeddedInputs:
    case ProjectStorageMode::Hdf5EmbeddedInputs:
        description_->setText(tr("Store bathymetry, saved scenarios, computational meshes and other input files "
            "inside the project. Result packages remain external links. "
            "Use this to transfer the calculation setup without large result archives."));
        break;
    case ProjectStorageMode::EmbeddedAll:
    case ProjectStorageMode::Hdf5EmbeddedAll:
        description_->setText(tr("Store input data, computational meshes and all connected result packages inside one project file. "
            "These datasets can be opened after their original files are removed. "
            "Saving and opening large projects may take time; both operations can be cancelled."));
        break;
    }
}
