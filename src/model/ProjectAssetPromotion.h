#pragma once

#include "LoadControl.h"

#include <QCoreApplication>
#include <QString>
#include <QJsonObject>
#include <memory>

class WorkspaceDocument;
struct RunRequest;
enum class ProjectStorageMode;

// Host-owned transaction for data leaving an editable managed workspace.
// Source trees are retained and copied, never moved or modified. Referencing
// documents are published only after a complete unique sidecar is available.
class ProjectAssetPromotion final
{
    Q_DECLARE_TR_FUNCTIONS(ProjectAssetPromotion)

public:
    static constexpr quint64 MaximumBytes = 64ULL * 1024 * 1024 * 1024;
    static constexpr quint64 MaximumEntries = 20000;

    // Checks absolute path syntax and ancestry before a caller opens a file
    // or creates a directory. A missing ordinary path is permitted.
    static bool validatePath(const QString& path, bool writing, QString* error = nullptr);

    static bool prepareWorkspace(const WorkspaceDocument& source,
        const QString& sourceProjectPath, const QString& destinationProjectPath,
        ProjectStorageMode mode, WorkspaceDocument& rewritten,
        std::shared_ptr<ProjectAssetPromotion>& transaction, QString* error = nullptr,
        const LoadControl& control = {});
    static bool prepareRequest(RunRequest& request,
        std::shared_ptr<ProjectAssetPromotion>& transaction, QString* error = nullptr,
        const LoadControl& control = {}, const QString& canonicalSourceDirectory = {});
    static bool prepareScenario(const QJsonObject& configuration,
        const QString& sourceConfigPath, const QString& destinationConfigPath,
        QJsonObject& rewritten, std::shared_ptr<ProjectAssetPromotion>& transaction,
        QString* error = nullptr, const LoadControl& control = {});
    // Includes registered dependencies inside canonical JSON, not provenance
    // strings. Invalid managed paths fail instead of falling back to unmanaged.
    static bool requestContainsManagedReferences(const RunRequest& request,
        bool& managed, QString* error = nullptr, const LoadControl& control = {});

    ~ProjectAssetPromotion();
    ProjectAssetPromotion(const ProjectAssetPromotion&) = delete;
    ProjectAssetPromotion& operator=(const ProjectAssetPromotion&) = delete;
    QString directory() const;
    // Call immediately before the referencing document's atomic commit. After
    // an ambiguous commit attempt, conservatively retain the owned generation.
    void beginPublication() noexcept;
    void commit() noexcept;

private:
    ProjectAssetPromotion();
    struct State;
    std::unique_ptr<State> state_;
};
