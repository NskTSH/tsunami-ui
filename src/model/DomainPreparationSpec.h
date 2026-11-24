#pragma once

#include <QJsonObject>
#include <QString>

// UI admission for the native prepare-domain definition. It describes geometry
// only; all numerical evolution remains in the native solver.
class DomainPreparationSpec
{
public:
    // Zero root dimensions defer root containment checks until the input grid is
    // available. Known child bounds, IDs, sibling overlap and depth still apply.
    static bool validateDefinition(const QJsonObject& definition,
        int rootRows = 0, int rootColumns = 0, QString* error = nullptr);
};
