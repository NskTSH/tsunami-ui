#pragma once

#include "assistant/AssistantTypes.h"

#include <QHash>
#include <QStringList>

#include <functional>

namespace assistant {

// What an approval card shows before a change is applied.
struct ToolPreview
{
    bool ok = true;
    QString summary;   // one line, e.g. "Palette of "Bathymetry": ocean -> terrain, 0..1500 m"
    QString error;     // when the arguments cannot be applied (ok == false)
};

struct AssistantTool
{
    ToolSpec spec;
    // Change tools only: what would happen, computed from validated arguments.
    std::function<ToolPreview(const QJsonObject& arguments)> preview;
    // Runs on the GUI thread with validated arguments.
    std::function<ToolResult(const QJsonObject& arguments)> execute;
};

// The white list of operations offered to the model.
class AssistantToolRegistry
{
public:
    bool add(AssistantTool tool, QString* error = nullptr);
    const AssistantTool* find(const QString& name) const;
    QVector<ToolSpec> specs() const;
    QStringList names() const { return order_; }

    // Checks `arguments` against the tool's JSON Schema subset: object with
    // "properties" of type string/number/integer/boolean/array/object, "required",
    // "enum", "minimum"/"maximum", "maxItems", "maxLength"; unknown properties
    // are rejected. The returned text says exactly what is wrong.
    static bool validate(const QJsonObject& schema, const QJsonObject& arguments, QString* error);

private:
    QHash<QString, AssistantTool> tools_;
    QStringList order_;
};

} // namespace assistant
