#include "ParameterSnapshot.h"

#include <QJsonArray>
#include <QStringList>
#include <cmath>
#include <limits>

namespace {

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool ExactKeys(const QJsonObject& object, const QStringList& keys,
               const QString& context, QString* error)
{
    for (const auto& key : keys) {
        if (!object.contains(key))
            return Fail(error, context + ": missing '" + key + "'.");
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (!keys.contains(it.key()))
            return Fail(error, context + ": unknown field '" + it.key() + "'.");
    }
    return true;
}

bool FiniteNumber(const QJsonObject& object, const QString& key,
                  const QString& context, QString* error)
{
    if (!object.value(key).isDouble() || !std::isfinite(object.value(key).toDouble()))
        return Fail(error, context + ": '" + key + "' must be a finite number.");
    return true;
}

bool Integer(const QJsonObject& object, const QString& key, int minimum,
             int maximum, const QString& context, QString* error)
{
    if (!FiniteNumber(object, key, context, error)) return false;
    const double value = object.value(key).toDouble();
    if (value < minimum || value > maximum || std::floor(value) != value)
        return Fail(error, context + ": '" + key + "' must be an integer in [" +
                    QString::number(minimum) + ", " + QString::number(maximum) + "].");
    return true;
}

bool Token(const QJsonObject& object, const QString& key,
           const QString& context, QString* error)
{
    const auto value = object.value(key);
    const QString text = value.toString();
    if (!value.isString() || text.isEmpty() || text.startsWith('#'))
        return Fail(error, context + ": '" + key + "' must be a nonempty .par token.");
    for (const QChar character : text) {
        if (character.isSpace() || character.isNull() || character.category() == QChar::Other_Control)
            return Fail(error, context + ": '" + key + "' cannot contain whitespace or control characters.");
    }
    return true;
}

} // namespace

QJsonObject DefaultParameterSnapshot()
{
    return {
        {"schema_version", 1}, {"delta_t", 0.5}, {"timesteps", 1000},
        {"num_threads", 8}, {"num_subgrids", 8},
        {"boundary_exchange_type", 0}, {"hat_boundary_exchange_type", 0},
        {"delta_x_type", 0}, {"delta_x_step", 1000.0},
        {"delta_y_type", 0}, {"delta_y_step", 1000.0},
        {"generation_type", "1"}, {"input_bathymetry_generation_type", 1},
        {"input_bathymetry_type", 1}, {"minimum_depth_to_calculate", 7.0},
        {"coord_system", "Cartesian"}, {"sources", QJsonArray{}},
    };
}

bool ValidateParameterSnapshot(const QJsonObject& snapshot, QString* error)
{
    if (error) error->clear();
    const QString context = QStringLiteral("Parameter snapshot");
    if (!ExactKeys(snapshot, DefaultParameterSnapshot().keys(), context, error)) return false;
    if (!Integer(snapshot, "schema_version", 1, 1, context, error)) return false;
    for (const auto& key : {"delta_t", "delta_x_step", "delta_y_step", "minimum_depth_to_calculate"}) {
        if (!FiniteNumber(snapshot, key, context, error)) return false;
        const double value = snapshot.value(key).toDouble();
        const QString field = QString::fromLatin1(key);
        // A spherical grid takes its spacing from the raster, and a variable axis
        // (type 1, as in the Japan Sea files) carries no constant step: the
        // simulator's legacy importer accepts 0 there and refuses only negatives.
        const bool variableAxis =
            (field == "delta_x_step" && snapshot.value("delta_x_type").toInt() != 0) ||
            (field == "delta_y_step" && snapshot.value("delta_y_type").toInt() != 0);
        const bool allowZero = field == "minimum_depth_to_calculate" ||
            ((field == "delta_x_step" || field == "delta_y_step") &&
             (snapshot.value("coord_system").toString() == "Spherical" || variableAxis));
        if (value < 0.0 || (!allowZero && value == 0.0))
            return Fail(error, context + ": '" + key + (allowZero ? "' must be nonnegative." : "' must be positive."));
    }
    for (const auto& key : {"timesteps", "num_threads", "num_subgrids"}) {
        if (!Integer(snapshot, key, 1, std::numeric_limits<int>::max(), context, error)) return false;
    }
    // Preserve format-level integer values. Backend admission owns the choice
    // of numerical scheme and boundary indices (including legacy variants).
    for (const auto& key : {"boundary_exchange_type", "hat_boundary_exchange_type",
                            "delta_x_type", "delta_y_type"}) {
        if (!Integer(snapshot, key, std::numeric_limits<int>::min(),
                     std::numeric_limits<int>::max(), context, error)) return false;
    }
    for (const auto& key : {"input_bathymetry_generation_type", "input_bathymetry_type"}) {
        if (!Integer(snapshot, key, 0, 1, context, error)) return false;
    }
    if (!Token(snapshot, "generation_type", context, error)) return false;
    const auto coordinate = snapshot.value("coord_system");
    if (!coordinate.isString() || (coordinate.toString() != "Cartesian" && coordinate.toString() != "Spherical"))
        return Fail(error, context + ": 'coord_system' must be Cartesian or Spherical.");
    if (!snapshot.value("sources").isArray())
        return Fail(error, context + ": 'sources' must be an array.");
    const auto sources = snapshot.value("sources").toArray();
    for (qsizetype i = 0; i < sources.size(); ++i) {
        const QString sourceContext = QStringLiteral("Source %1").arg(i + 1);
        if (!sources.at(i).isObject()) return Fail(error, sourceContext + " must be an object.");
        const auto source = sources.at(i).toObject();
        if (!ExactKeys(source, {"name", "type", "center_x", "center_y", "radius1", "radius2", "angle"},
                       sourceContext, error) || !Token(source, "name", sourceContext, error)) return false;
        if (!Integer(source, "type", 0, 0, sourceContext, error)) {
            return Fail(error, sourceContext + ": only ellipsoidal source type 0 is supported by the core parser.");
        }
        for (const auto& key : {"center_x", "center_y", "radius1", "radius2", "angle"}) {
            if (!FiniteNumber(source, key, sourceContext, error)) return false;
        }
        if (source.value("radius1").toDouble() <= 0.0 || source.value("radius2").toDouble() <= 0.0)
            return Fail(error, sourceContext + ": both radii must be positive.");
    }
    return true;
}
