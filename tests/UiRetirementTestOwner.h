#pragma once
#include "ProjectRetirementTestOwner.h"
#include "ui/MainWindow.h"
#include <QApplication>
#include <QCloseEvent>
#include <QPointer>
#include <memory>

// GUI policy only. The common owner itself needs QCoreApplication and QtCore;
// guiless asynchronous Project tests include that header directly.
class UiRetirementTestOwner final : public ProjectRetirementTestOwner
{
public:
    UiRetirementTestOwner() : ProjectRetirementTestOwner(guiHooks()) {}
private:
    static ApplicationHooks guiHooks()
    {
        const auto previous = std::make_shared<bool>(false);
        return {
            [previous] {
                if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
                    *previous = app->quitOnLastWindowClosed();
                    app->setQuitOnLastWindowClosed(false);
                }
            },
            [previous] {
                if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance()))
                    app->setQuitOnLastWindowClosed(*previous);
            }
        };
    }
};

// Observation only: the production handler makes every decision. A hidden
// fixture must prove an actually accepted QCloseEvent, not just !isVisible().
class UiRetirementObservedWindow final : public MainWindow
{
public:
    using MainWindow::MainWindow;
    int acceptedCloseCount() const { return acceptedCloseCount_; }
    int refusedCloseCount() const { return refusedCloseCount_; }
    // Public only for explicit test dispatch; base friendship does not grant
    // access to a protected override declared by this observational subclass.
    void closeEvent(QCloseEvent* event) override
    {
        MainWindow::closeEvent(event);
        if (event->isAccepted()) ++acceptedCloseCount_;
        else ++refusedCloseCount_;
    }
private:
    int acceptedCloseCount_ = 0, refusedCloseCount_ = 0;
};
