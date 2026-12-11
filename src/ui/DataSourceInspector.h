#pragma once

#include "model/RasterSource.h"

#include <QJsonObject>
#include <QPointer>
#include <QSharedPointer>
#include <QStringList>
#include <QWidget>
#include <atomic>
#include <memory>

class Project;
class GridDataset;
class QLabel;
class QListWidget;
class QPushButton;
class PropertyGrid;
class QFileSystemWatcher;
class QTimer;
class QtThreadRetirementGroup;

// Read-only inspection of the selected terrain and its loaded preview.
// Repairs are explicit requests to the owner; inspection never mutates Project.
class DataSourceInspector final : public QWidget
{
    Q_OBJECT
public:
    enum class State { Unresolved, Loading, Ready, Problems, Error, Cancelled };
    Q_ENUM(State)
    static constexpr quint64 MaximumFileBytes = 64ULL * 1024 * 1024;
    static constexpr quint64 MaximumCells = 4000000;

    explicit DataSourceInspector(QWidget* parent = nullptr);
    ~DataSourceInspector() override;
    void setProject(Project* project);
    Project* project() const;
    void refresh();
    void cancelInspection();
    void cancelBackgroundWork() { cancelInspection(); }
    State state() const { return state_; }
    bool isBusy() const;
    QString statusText() const;
    QString metadataValue(const QString& key) const;
    QJsonObject report() const { return report_; }
    QStringList problems() const { return problems_; }
    bool verifiedDisplayedSource() const { return verifiedDisplayedSource_; }
    QByteArray contextKey() const { return contextKey_; }

signals:
    void repairRequested(const QString& currentPath);
    void previewRequested(const QString& path, const RasterImportOptions& options);
    // success means source inspection completed; Problems may still require
    // registration, declarations, a new preview or missing-cell repair.
    void inspectionFinished(bool success, const QString& diagnostic);
    void stateChanged(DataSourceInspector::State state);
    void sourceContextChanged(bool verified, const QByteArray& contextKey);

private:
    struct Request;
    struct Outcome;
    class InspectionTask;
    static Outcome inspect(const Request&, const std::shared_ptr<std::atomic_bool>&);
    std::shared_ptr<Request> capture() const;
    void refreshFromProject(bool force);
    void startQueued();
    void setState(State, const QString&);
    void render();
    void invalidate();
    void updateWatches();

    QPointer<Project> project_;
    QPointer<GridDataset> grid_;
    QPointer<InspectionTask> inspection_;
    QSharedPointer<QtThreadRetirementGroup> inspectionGroup_;
    std::shared_ptr<std::atomic_bool> cancellation_;
    std::shared_ptr<Request> queued_;
    QByteArray lastKey_;
    quint64 generation_ = 0;
    bool externalLoading_ = false;
    bool destroying_ = false;
    bool verifiedDisplayedSource_ = false;
    QByteArray contextKey_;
    State state_ = State::Unresolved;
    QJsonObject report_;
    QStringList problems_;
    QString selectedPath_;
    RasterImportOptions selectedImport_;
    QLabel* status_ = nullptr;
    PropertyGrid* metadata_ = nullptr;
    QListWidget* issues_ = nullptr;
    QPushButton* refresh_ = nullptr;
    QPushButton* cancel_ = nullptr;
    QPushButton* preview_ = nullptr;
    QPushButton* repair_ = nullptr;
    QFileSystemWatcher* sourceWatcher_ = nullptr;
    QTimer* sourceChangeTimer_ = nullptr;
};
