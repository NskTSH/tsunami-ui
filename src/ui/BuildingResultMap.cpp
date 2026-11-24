#include "BuildingResultMap.h"

#include <QJsonArray>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {
QString ComponentName(BuildingLoadComponent component)
{
    const QString names[]{QStringLiteral("Fx"), QStringLiteral("Fy"), QStringLiteral("Fz"),
        QStringLiteral("Mx"), QStringLiteral("My"), QStringLiteral("Mz")};
    const int index = static_cast<int>(component);
    return index >= 0 && index < 6 ? names[index] : QString();
}
}

BuildingResultMap::BuildingResultMap(QWidget* parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("buildingResultMap"));
    setAccessibleName(tr("Recorded building result map"));
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(180, 210);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    setSeries({});
}

bool BuildingResultMap::setSeries(std::shared_ptr<const BuildingLoadSeries> series)
{
    const bool hadSelection = !selectedId_.isEmpty();
    series_.reset(); objects_.clear(); bounds_ = {}; selectedId_.clear();
    vertexCount_ = 0; sampleIndex_ = -1; maximumAbsoluteValue_ = 0;
    status_ = tr("No recorded building geometry.");
    setToolTip({}); setAccessibleDescription({});
    const auto finish = [this, hadSelection](bool success) {
        if (hadSelection) emit objectSelectionChanged({});
        update(); return success;
    };
    if (!series || !series->isLoaded()) return finish(true);
    const auto ids = series->objectIds();
    if (ids.isEmpty() || ids.size() > MaximumObjects) {
        status_ = tr("Recorded map exceeds its object display budget."); return finish(false);
    }
    QVector<Object> candidate; candidate.reserve(ids.size());
    qsizetype vertices = 0;
    double left = std::numeric_limits<double>::infinity(), right = -left;
    double bottom = left, top = right;
    for (const auto& id : ids) {
        const auto points = series->objectMetadata(id).value(QStringLiteral("footprint_xy")).toArray();
        if (points.size() < 6 || points.size() % 2 || points.size() / 2 > MaximumVertices - vertices) {
            status_ = tr("Recorded map exceeds its vertex display budget or has invalid geometry."); return finish(false);
        }
        Object object; object.id = id; object.footprint.reserve(points.size() / 2);
        for (qsizetype i = 0; i < points.size(); i += 2) {
            const double x = points.at(i).toDouble(std::numeric_limits<double>::quiet_NaN());
            const double y = points.at(i + 1).toDouble(std::numeric_limits<double>::quiet_NaN());
            if (!std::isfinite(x) || !std::isfinite(y)) {
                status_ = tr("Recorded map contains a nonfinite coordinate."); return finish(false);
            }
            object.footprint.append(QPointF(x, y));
            left = std::min(left, x); right = std::max(right, x);
            bottom = std::min(bottom, y); top = std::max(top, y);
        }
        vertices += object.footprint.size(); candidate.append(std::move(object));
    }
    if (!std::isfinite(right - left) || !std::isfinite(top - bottom) || right <= left || top <= bottom) {
        status_ = tr("Recorded map extent cannot be displayed safely."); return finish(false);
    }
    series_ = std::move(series); objects_ = std::move(candidate);
    bounds_ = QRectF(left, bottom, right - left, top - bottom); vertexCount_ = vertices;
    sampleIndex_ = series_->timeSeconds().isEmpty() ? -1 : 0;
    status_ = tr("Recorded Cartesian X/Y [m]; CRS %1; datum %2. Geometry from run %3; manifest SHA-256 %4.")
        .arg(series_->horizontalCrs(), series_->verticalDatum(), series_->runId(), series_->manifestSha256());
    setToolTip(status_); setAccessibleDescription(status_);
    updateValues(); return finish(true);
}

bool BuildingResultMap::selectObject(const QString& id)
{
    if (!id.isEmpty() && std::none_of(objects_.cbegin(), objects_.cend(), [&id](const auto& object) { return object.id == id; })) return false;
    if (selectedId_ == id) return true;
    selectedId_ = id; update(); emit objectSelectionChanged(id); return true;
}

bool BuildingResultMap::setSampleIndex(qsizetype index)
{
    if (!series_ || index < 0 || index >= series_->timeSeconds().size()) return false;
    if (sampleIndex_ != index) { sampleIndex_ = index; updateValues(); }
    return true;
}

void BuildingResultMap::setComponent(BuildingLoadComponent component)
{
    const int index = static_cast<int>(component);
    if (index < 0 || index >= 6 || component_ == component) return;
    component_ = component; updateValues();
}

QString BuildingResultMap::componentUnits() const
{ return static_cast<int>(component_) < 3 ? QStringLiteral("N") : QStringLiteral("N*m"); }

double BuildingResultMap::displayedValue(const QString& id) const
{
    for (const auto& object : objects_) if (object.id == id) return object.value;
    return std::numeric_limits<double>::quiet_NaN();
}

void BuildingResultMap::updateValues()
{
    maximumAbsoluteValue_ = 0;
    for (auto& object : objects_) {
        const auto values = series_ ? series_->values(object.id, component_) : QList<double>();
        object.value = sampleIndex_ >= 0 && sampleIndex_ < values.size() ? values.at(sampleIndex_) : 0;
        maximumAbsoluteValue_ = std::max(maximumAbsoluteValue_, std::abs(object.value));
    }
    update();
}

QRectF BuildingResultMap::plotRect() const
{
    const QRectF available(38, 30, std::max(1, width() - 52), std::max(1, height() - 80));
    if (bounds_.isEmpty()) return available;
    const double dimension = std::max(bounds_.width(), bounds_.height());
    const double w = bounds_.width() / dimension, h = bounds_.height() / dimension;
    const double scale = std::min(w > 0 ? available.width() / w : available.width(),
        h > 0 ? available.height() / h : available.height()) * .9;
    const QSizeF size(w * scale, h * scale);
    return QRectF(available.center() - QPointF(size.width() / 2, size.height() / 2), size);
}

QPointF BuildingResultMap::widgetPosition(const QPointF& point) const
{
    if (bounds_.isEmpty()) return {};
    const auto plot = plotRect();
    return {plot.left() + (point.x() - bounds_.left()) / bounds_.width() * plot.width(),
        plot.bottom() - (point.y() - bounds_.top()) / bounds_.height() * plot.height()};
}

QPolygonF BuildingResultMap::displayPolygon(const Object& object) const
{
    QPolygonF polygon; polygon.reserve(object.footprint.size());
    for (const auto& point : object.footprint) polygon.append(widgetPosition(point));
    return polygon;
}

QString BuildingResultMap::objectAtPosition(const QPointF& point) const
{
    // Same geometry and reverse paint order as the visible polygons.
    for (auto it = objects_.crbegin(); it != objects_.crend(); ++it)
        if (displayPolygon(*it).containsPoint(point, Qt::OddEvenFill)) return it->id;
    return {};
}

void BuildingResultMap::paintEvent(QPaintEvent*)
{
    QPainter painter(this); painter.setRenderHint(QPainter::Antialiasing);
    painter.fillRect(rect(), palette().base());
    painter.setPen(palette().text().color());
    if (!series_ || objects_.isEmpty()) {
        painter.drawText(rect().adjusted(10, 10, -10, -10), Qt::AlignCenter | Qt::TextWordWrap, status_); return;
    }
    const QString time = sampleIndex_ >= 0 ? QString::number(series_->timeSeconds().at(sampleIndex_), 'g', 9) : QStringLiteral("?");
    painter.drawText(QRect(8, 3, width() - 16, 24), Qt::AlignLeft | Qt::AlignVCenter,
        tr("%1 [%2] at recorded t=%3 s").arg(ComponentName(component_), componentUnits(), time));
    const auto plot = plotRect();
    painter.setPen(QPen(palette().mid().color(), 1)); painter.drawRect(plot);
    for (const auto& object : objects_) {
        const float ratio = static_cast<float>(maximumAbsoluteValue_ > 0 ? std::abs(object.value) / maximumAbsoluteValue_ : 0);
        const QColor base = object.value < 0 ? QColor(205, 88, 35) : QColor(35, 105, 190);
        QColor fill(245, 245, 245);
        fill.setRedF(fill.redF() + (base.redF() - fill.redF()) * ratio);
        fill.setGreenF(fill.greenF() + (base.greenF() - fill.greenF()) * ratio);
        fill.setBlueF(fill.blueF() + (base.blueF() - fill.blueF()) * ratio);
        const bool selected = object.id == selectedId_;
        painter.setPen(QPen(selected ? QColor(185, 30, 135) : palette().text().color(), selected ? 3 : 1));
        painter.setBrush(fill); painter.drawPolygon(displayPolygon(object));
    }
    painter.setPen(palette().text().color());
    const QString extent = tr("X %1…%2 m; Y %3…%4 m ↑")
        .arg(bounds_.left(), 0, 'g', 7).arg(bounds_.right(), 0, 'g', 7)
        .arg(bounds_.top(), 0, 'g', 7).arg(bounds_.bottom(), 0, 'g', 7);
    painter.drawText(QRect(8, height() - 45, width() - 16, 20), Qt::AlignLeft | Qt::AlignVCenter,
        painter.fontMetrics().elidedText(extent, Qt::ElideRight, width() - 16));
    const QString legend = tr("Orange: negative; blue: positive; colour range ±%1 %2. %3")
        .arg(maximumAbsoluteValue_, 0, 'g', 6).arg(componentUnits(), selectedId_.isEmpty() ? tr("Choose an object") : selectedId_);
    painter.drawText(QRect(8, height() - 24, width() - 16, 21), Qt::AlignLeft | Qt::AlignVCenter,
        painter.fontMetrics().elidedText(legend, Qt::ElideRight, width() - 16));
    if (hasFocus()) { painter.setBrush(Qt::NoBrush); painter.setPen(QPen(palette().highlight().color(), 1, Qt::DashLine)); painter.drawRect(rect().adjusted(1, 1, -2, -2)); }
}

void BuildingResultMap::mousePressEvent(QMouseEvent* event)
{
    if (event->button() == Qt::LeftButton) {
        setFocus(Qt::MouseFocusReason);
        const auto id = objectAtPosition(event->position());
        if (!id.isEmpty()) selectObject(id);
        event->accept(); return;
    }
    QWidget::mousePressEvent(event);
}

void BuildingResultMap::keyPressEvent(QKeyEvent* event)
{
    const int direction = event->key() == Qt::Key_Right || event->key() == Qt::Key_Down ? 1
        : event->key() == Qt::Key_Left || event->key() == Qt::Key_Up ? -1 : 0;
    if (direction && !objects_.isEmpty()) {
        qsizetype index = 0;
        for (qsizetype i = 0; i < objects_.size(); ++i) if (objects_.at(i).id == selectedId_) { index = i; break; }
        index = std::clamp<qsizetype>(index + direction, 0, objects_.size() - 1);
        selectObject(objects_.at(index).id); event->accept(); return;
    }
    QWidget::keyPressEvent(event);
}
