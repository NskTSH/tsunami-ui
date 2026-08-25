#include "Application.h"

Application::Application(int& argc, char** argv)
    : QApplication(argc, argv)
{
}

QString Application::lastProjectPath() const
{
    return state_.lastProjectPath();
}

void Application::setLastProjectPath(const QString& path)
{
    state_.setLastProjectPath(path);
}

QString Application::simulatorPath() const
{
    return state_.simulatorPath();
}

void Application::setSimulatorPath(const QString& path)
{
    state_.setSimulatorPath(path);
}
