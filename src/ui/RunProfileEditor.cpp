#include "RunProfileEditor.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QTabWidget>
#include <QVBoxLayout>

#include <cmath>

RunProfileEditor::RunProfileEditor(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* tabs = new QTabWidget(this);
    layout->addWidget(tabs);
    auto addPage = [tabs](const QString& title) {
        auto* page = new QWidget(tabs);
        tabs->addTab(page, title);
        return new QFormLayout(page);
    };
    auto addText = [this](QFormLayout* form, const QString& key,
                          const QString& label, const bool browse = false) {
        auto* input = new QLineEdit(this);
        input->setObjectName(QStringLiteral("runProfile_") + key);
        text_.insert(key, input);
        connect(input, &QLineEdit::textChanged, this, [this] { edited(); });
        if (browse) {
            auto* row = new QHBoxLayout;
            row->addWidget(input, 1);
            auto* button = new QPushButton(tr("Browse..."), this);
            connect(button, &QPushButton::clicked, this, [this, input, label] {
                const QString path = QFileDialog::getOpenFileName(this, label, input->text());
                if (!path.isEmpty()) input->setText(path);
            });
            row->addWidget(button);
            form->addRow(label, row);
        } else form->addRow(label, input);
    };
    auto* inputForm = addPage(tr("Input and tools"));
    engine_ = new QComboBox(this);
    engine_->setObjectName(QStringLiteral("runProfile_execution_engine"));
    engine_->addItem(tr("Solver library"), QStringLiteral("solver_library"));
    engine_->addItem(tr("Command line (compatibility)"), QStringLiteral("command_line"));
    inputForm->addRow(tr("Execution:"), engine_);
    connect(engine_, &QComboBox::currentIndexChanged, this, [this] { edited(); });
    addText(inputForm, QStringLiteral("solver_library"), tr("Solver library:"));
    mode_ = new QComboBox(this);
    mode_->setObjectName(QStringLiteral("runProfile_input_mode"));
    mode_->addItem(tr("Project parameters (.par import)"), QStringLiteral("legacy_parameters"));
    mode_->addItem(tr("Canonical RunConfig JSON"), QStringLiteral("canonical_config"));
    inputForm->addRow(tr("Input mode:"), mode_);
    connect(mode_, &QComboBox::currentIndexChanged, this, [this] { edited(); });
    addText(inputForm, QStringLiteral("canonical_config"), tr("RunConfig JSON:"), true);
    addText(inputForm, QStringLiteral("config_executable"), tr("Config tool (empty = discover):"), true);
    addText(inputForm, QStringLiteral("runner_executable"), tr("Runner tool (empty = discover):"), true);
    addText(inputForm, QStringLiteral("backend_executable"), tr("Backend tool (empty = discover):"), true);

    auto* output = addPage(tr("Output and checkpoints"));
    legacyOptions_ = output->parentWidget();
    addText(output, QStringLiteral("solver_id"), tr("Solver ID:"));
    addText(output, QStringLiteral("solver_version"), tr("Solver version:"));
    execution_ = new QComboBox(this);
    execution_->setObjectName(QStringLiteral("runProfile_execution_mode"));
    execution_->addItem(tr("production"), QStringLiteral("production"));
    execution_->addItem(tr("developer"), QStringLiteral("developer"));
    output->addRow(tr("Execution mode:"), execution_);
    connect(execution_, &QComboBox::currentIndexChanged, this, [this] { edited(); });
    addText(output, QStringLiteral("max_cfl"), tr("Maximum CFL:"));
    addText(output, QStringLiteral("snapshot_interval_steps"), tr("Snapshot interval (steps; 0 = final only):"));
    addText(output, QStringLiteral("gauge_sample_interval_steps"), tr("Gauge sample interval (steps):"));
    for (const auto& item : {qMakePair(QStringLiteral("save_velocities"), tr("Save velocities")),
                              qMakePair(QStringLiteral("save_bathymetry"), tr("Save bathymetry")),
                              qMakePair(QStringLiteral("checkpoints_enabled"), tr("Enable checkpoints"))}) {
        auto* check = new QCheckBox(item.second, this);
        check->setObjectName(QStringLiteral("runProfile_") + item.first);
        flags_.insert(item.first, check);
        output->addRow(check);
        connect(check, &QCheckBox::toggled, this, [this] { edited(); });
    }
    addText(output, QStringLiteral("checkpoint_interval_seconds"), tr("Checkpoint interval (seconds):"));
    auto* resources = addPage(tr("Resource limits"));
    addText(resources, QStringLiteral("minimum_free_bytes"), tr("Minimum free disk (bytes):"));
    addText(resources, QStringLiteral("maximum_staging_bytes"), tr("Maximum staging (bytes):"));
    addText(resources, QStringLiteral("maximum_memory_bytes"), tr("Maximum memory (bytes):"));
    addText(resources, QStringLiteral("hard_timeout_seconds"), tr("Hard timeout (seconds):"));
    note_ = new QLabel(this);
    note_->setWordWrap(true);
    layout->addWidget(note_);
    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("runProfileError"));
    error_->setWordWrap(true);
    layout->addWidget(error_);
    setProfile(profile_);
}

void RunProfileEditor::setProfile(const RunProfile& profile)
{
    updating_ = true;
    profile_ = profile;
    const QJsonObject object = profile.toJson();
    const QJsonObject tools = object.value(QStringLiteral("toolchain")).toObject();
    for (auto it = text_.cbegin(); it != text_.cend(); ++it) {
        const auto value = tools.contains(it.key()) ? tools.value(it.key()) : object.value(it.key());
        it.value()->setText(value.isString() ? value.toString() :
            QString::number(value.toDouble(), 'g', 17));
    }
    for (auto it = flags_.cbegin(); it != flags_.cend(); ++it)
        it.value()->setChecked(object.value(it.key()).toBool());
    mode_->setCurrentIndex(mode_->findData(object.value(QStringLiteral("input_mode")).toString()));
    engine_->setCurrentIndex(engine_->findData(object.value(QStringLiteral("execution_engine")).toString()));
    const int executionIndex = execution_->findData(profile.executionMode);
    if (executionIndex >= 0)
        execution_->setCurrentIndex(executionIndex);
    updating_ = false;
    edited();
}

void RunProfileEditor::edited()
{
    if (updating_) return;
    QJsonObject object = profile_.toJson();
    QJsonObject tools = object.value(QStringLiteral("toolchain")).toObject();
    QString error;
    static const QRegularExpression unsignedInteger(QStringLiteral("^[0-9]+$"));
    for (auto it = text_.cbegin(); it != text_.cend(); ++it) {
        const QString text = it.value()->text().trimmed();
        if (tools.contains(it.key())) tools.insert(it.key(), text);
        else if (object.value(it.key()).isString()) object.insert(it.key(), text);
        else {
            bool ok = false;
            double number = text.toDouble(&ok);
            const bool real = it.key() == QStringLiteral("max_cfl") ||
                it.key() == QStringLiteral("checkpoint_interval_seconds");
            if (!ok || !std::isfinite(number) || (!real &&
                (!unsignedInteger.match(text).hasMatch() || number > 9007199254740991.0))) {
                error = tr("Enter a valid number for %1.").arg(it.key());
                break;
            }
            object.insert(it.key(), number);
        }
    }
    for (auto it = flags_.cbegin(); it != flags_.cend(); ++it)
        object.insert(it.key(), it.value()->isChecked());
    object.insert(QStringLiteral("toolchain"), tools);
    object.insert(QStringLiteral("execution_engine"), engine_->currentData().toString());
    object.insert(QStringLiteral("input_mode"), mode_->currentData().toString());
    object.insert(QStringLiteral("execution_mode"), execution_->currentData().toString());
    RunProfile candidate;
    if (error.isEmpty()) RunProfile::fromJson(object, &candidate, &error);
    const bool valid = error.isEmpty();
    if (valid) {
        const bool changed = candidate.toJson() != profile_.toJson();
        profile_ = candidate;
        if (changed) emit profileChanged(profile_);
    }
    const bool canonical = mode_->currentData().toString() == QStringLiteral("canonical_config");
    const bool library = engine_->currentData().toString() == QStringLiteral("solver_library");
    text_.value(QStringLiteral("canonical_config"))->setEnabled(canonical);
    text_.value(QStringLiteral("solver_library"))->setEnabled(library);
    for (const auto* key : {"config_executable", "runner_executable", "backend_executable"})
        text_.value(QLatin1String(key))->setEnabled(!library);
    legacyOptions_->setEnabled(!canonical);
    for (const auto* key : {"max_cfl", "checkpoint_interval_seconds"})
        text_.value(QLatin1String(key))->setEnabled(!library && !canonical);
    text_.value(QStringLiteral("gauge_sample_interval_steps"))->setEnabled(!canonical);
    for (auto* flag : flags_) flag->setEnabled(!library && !canonical);
    execution_->setEnabled(!library && !canonical);
    text_.value(QStringLiteral("hard_timeout_seconds"))->setEnabled(true);
    text_.value(QStringLiteral("minimum_free_bytes"))->setEnabled(!library);
    note_->setText(library
        ? tr("The application prepares grids and meshes and receives results from the selected solver library. "
             "Native code runs in an isolated application host. Cancellation allows a short grace period before forced stop; the hard time limit is 1 second to 7 days. Queue, restart and checkpoint controls belong to command-line compatibility mode.") +
            (canonical ? tr(" Observation points, their cadence and requested result fields come from the selected scenario.")
                       : tr(" Observation points and their sampling interval come from this project."))
        : tr("Canonical mode uses output, checkpoints, gauges and solver settings from the selected JSON. "
             "Every launch creates a new run ID and output directory. Validation and dry-run must pass before queuing."));
    error_->setText(error);
    if (valid_ != valid) {
        valid_ = valid;
        emit validityChanged(valid_);
    }
}
