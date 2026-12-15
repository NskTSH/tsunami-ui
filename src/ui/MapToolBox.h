#pragma once

#include <QScrollArea>

class QAction;
class QKeySequence;
class QToolBar;
class QVBoxLayout;

class MapToolBox final : public QScrollArea
{
    Q_OBJECT
public:
    explicit MapToolBox(QWidget* map);
    void addSection(QToolBar* section, bool separated = true);
    void setModelSections(bool domainVisible, bool buildingsVisible);
    void setModelToolbars(QToolBar* domain, QToolBar* buildings);
    void configureAction(QAction* action, const QString& icon, const QKeySequence& shortcut);
    void setActionHint(QAction* action, const QString& detail);
    static QIcon icon(const QString& name);

protected:
    bool event(QEvent* event) override;

private:
    // As wide as the buttons, plus the scroll bar only while the tools overflow.
    void fitWidth();
    QWidget* map_;
    QVBoxLayout* sections_;
    QWidget* modelSeparator_ = nullptr;
    QToolBar* domain_ = nullptr;
    QToolBar* buildings_ = nullptr;
};
