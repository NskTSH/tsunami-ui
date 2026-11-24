#pragma once

#include <QJsonObject>
#include <QWidget>

class QLabel;
class QTreeWidget;
class PreparedDomain;

// Read-only presentation of authoring estimates and already admitted geometry.
// No terrain generation, solver admission or mesh topology is duplicated here.
class PreparedDomainInspector final : public QWidget
{
    Q_OBJECT
public:
    explicit PreparedDomainInspector(QWidget* parent = nullptr);
    void setDraftState(const QJsonObject&, const QString& pendingError = {});
    // Compact output from a bounded RasterSource read, never a retained raster.
    void setSourceInspection(const QJsonObject&);
    void setPreparedDomain(const PreparedDomain*);
    QJsonObject report() const { return report_; }
    QString reportText() const;
    QString selectedLevelId() const;
    bool selectLevel(const QString& id);

signals:
    void selectedLevelChanged(const QString& id);
    void reportChanged();

private:
    void refresh();
    QJsonObject draft_, source_, prepared_, report_;
    QString pendingError_;
    QLabel* summary_ = nullptr;
    QLabel* mesh_ = nullptr;
    QTreeWidget* levels_ = nullptr;
};
