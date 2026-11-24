#pragma once

#include "model/ScenarioDocument.h"
#include "model/WorkspaceDocument.h"
#include "model/ScenarioConfigurationView.h"
#include <QPointer>

#include <QHash>
#include <QSet>
#include <QWidget>

class ScenarioAuthoringCoordinator;
class Project;
class QCheckBox;
class QLabel;
class QPushButton;
class QTableWidget;

class ScenarioEditor : public QWidget
{
    Q_OBJECT
public:
    explicit ScenarioEditor(QWidget* parent = nullptr);
    ~ScenarioEditor() override;
    bool openConfig(const QString& path, QString* error = nullptr);
    bool saveConfig(const QString& path, QString* error = nullptr);
    struct DocumentView {
        QJsonObject configurationValue; QString path; bool dirty = false;
        QJsonObject sourceProjection;
        QJsonValue value(const QString& p) const {
            if (p.startsWith("coastal_data.") && (p.endsWith(".asset.path") || p.endsWith(".asset.sha256"))) {
                const auto slot=sourceProjection.value(p.section('.',1,1)).toObject();
                if (!slot.isEmpty()) return slot.value(p.endsWith(".path") ? "path" : "expected_sha256");
            }
            return ScenarioConfigurationView::value(configurationValue,p);
        }
        QJsonObject configuration() const { return configurationValue; }
        QString filePath() const { return path; }
        bool isDirty() const { return dirty; }
        bool isLoaded() const { return !configurationValue.isEmpty(); }
        ScenarioGeometry geometry() const { return ScenarioConfigurationView::geometry(configurationValue); }
    };
    QString configPath() const { return shared_.isNull() ? document_.filePath() : QString{}; }
    DocumentView document() const;
    bool isDirty() const;
    void bindSharedProject(ScenarioAuthoringCoordinator*);
    bool isShared() const { return !shared_.isNull(); }
    quint64 editGeneration() const { return generation_; }
    bool capturePending(QJsonObject& base, QJsonObject& proposed, QString* error);
    void adoptSharedAccepted(const WorkspaceDocument&, bool force = false);
    void discardSharedPending();
    bool stageSource(const QString& role, const QString& path,
                     const RasterImportOptions& options = {}, QString* error = nullptr);
    bool hasValidEdits() const { return fieldErrors_.isEmpty(); }
    void commitPendingEdits();
    bool prepareForClose() { return confirmDiscard(); }
    bool prepareForProjectSave();
    bool prepareForRun();

signals:
    // An empty path denotes a new unsaved scenario.
    void configChanged(const QString& path);
    void dirtyChanged(bool dirty);
    void pendingEdited();
    void exportRequested();

private:
    bool editValue(const QString&, const QJsonValue&, QString* error = nullptr);
    bool removeValue(const QString&, QString* error = nullptr);
    bool editSection(const QString&, bool, QString* error = nullptr);
    bool editRaster(const QString&, const QString&, const QString&, QString* error = nullptr);
    void changedShared();
    void refresh();
    void refreshStatus();
    void fieldEdited(const QString& path);
    void sourceTableEdited(const QString& raster);
    void browseRaster(const QString& raster);
    void fingerprintRaster(const QString& raster);
    bool confirmDiscard();
    bool saveFromDialog(bool saveAs);
    bool saveConfigWithProgress(const QString& path, QString* error, bool& cancelled);

    ScenarioDocument document_;
    QPointer<ScenarioAuthoringCoordinator> shared_;
    QJsonObject baseEnvelope_, proposedEnvelope_;
    quint64 generation_ = 1;
    bool rawDirty_ = false;
    QSet<QString> rawTextEdits_;
    QPushButton* saveButton_ = nullptr;
    QPushButton* saveAsButton_ = nullptr;
    QHash<QString, QWidget*> editors_;
    QHash<QString, QCheckBox*> sections_;
    QHash<QString, QTableWidget*> sourceTables_;
    QHash<QString, QString> fieldErrors_;
    QLabel* path_ = nullptr;
    QLabel* status_ = nullptr;
    QLabel* geometry_ = nullptr;
    QWidget* preview_ = nullptr;
    bool updating_ = false;
    bool saveInProgress_ = false;
};
