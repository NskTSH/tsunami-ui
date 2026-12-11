#include "ParameterSet.h"
#include "ParameterSnapshot.h"

#include "DefaultParametersParser.h"
#include "EllipsoidalSource.h"

#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSaveFile>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>

namespace {

constexpr qint64 MaximumParameterFileBytes = 16 * 1024 * 1024;

bool Fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QJsonObject SourceSnapshot(const SourceParams& source)
{
    return {{"name", source.name}, {"type", source.type},
            {"center_x", source.centerX}, {"center_y", source.centerY},
            {"radius1", source.radius1}, {"radius2", source.radius2},
            {"angle", source.angle}};
}

// Core owns format interpretation. Its current source reader does not check
// extraction success, and numeric header conversions accept trailing garbage.
// Validate complete lexical records first, so malformed input never reaches
// those unchecked operations. Names are retained here because ISource has no
// public name accessor.
bool Preflight(const QByteArray& bytes, QStringList* sourceNames,
               QByteArray* parserBytes, QString* error)
{
    const QByteArray utf8 = bytes.startsWith("\xEF\xBB\xBF") ? bytes.mid(3) : bytes;
    const QString text = QString::fromUtf8(utf8);
    if (text.toUtf8() != utf8) return Fail(error, ParameterSet::tr("Parameters file must contain valid UTF-8 text."));
    for (const QChar character : text) {
        if (character.isSpace() && !QStringLiteral(" \t\r\n\v\f").contains(character))
            return Fail(error, ParameterSet::tr("Parameters file contains whitespace unsupported by the core parser."));
    }
    QList<QStringList> lines;
    for (const auto& line : text.split('\n')) {
        const auto trimmed = line.trimmed();
        if (!trimmed.isEmpty() && !trimmed.startsWith('#'))
            lines.push_back(trimmed.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts));
    }
    if (lines.isEmpty()) return Fail(error, ParameterSet::tr("Parameters file is empty."));
    const bool versioned = lines.first().size() == 1;
    QString version = versioned ? lines.first().first() : QStringLiteral("1.0.0");
    // Normalize the documented numeric aliases before delegating to core,
    // whose older parser compares version strings lexicographically.
    if (version == "100") version = "1.0.0";
    else if (version == "110") version = "1.1.0";
    else if (version == "120") version = "1.2.0";
    if (versioned && version != "1.0.0" && version != "1.1.0" && version != "1.2.0")
        return Fail(error, ParameterSet::tr("Unsupported parameters format version: %1").arg(version));
    if (versioned) lines.first().first() = version;
    const int header = versioned ? 1 : 0;
    if (lines.size() < header + (versioned ? 3 : 2))
        return Fail(error, ParameterSet::tr("Parameters file is missing header, grid, or bathymetry records."));
    const auto& headerFields = lines.at(header);
    const auto& grid = lines.at(header + 1);
    if ((headerFields.size() != 5 && headerFields.size() != 6) || grid.size() != 6)
        return Fail(error, ParameterSet::tr("Invalid header or grid field count."));
    auto number = [error](const QString& token, bool integer, const QString& field) {
        bool ok = false;
        const double value = integer ? token.toInt(&ok) : token.toDouble(&ok);
        if (!ok || !std::isfinite(value))
            return Fail(error, ParameterSet::tr("Invalid %1: '%2'.").arg(field, token));
        return true;
    };
    for (qsizetype i = 0; i < headerFields.size(); ++i) {
        if (!number(headerFields.at(i), i != 0, ParameterSet::tr("header field %1").arg(i + 1))) return false;
    }
    if (headerFields.size() == 6 && headerFields.at(3).toInt() <= 0)
        return Fail(error, ParameterSet::tr("Subgrid count must be positive; implicit core fallback is not imported."));
    for (int i = 0; i < 4; ++i) {
        if (!number(grid.at(i), i % 2 == 0, ParameterSet::tr("grid field %1").arg(i + 1))) return false;
    }
    const int sourceCountField = version == "1.0.0" ? 4 : 5;
    if (!number(grid.at(sourceCountField), true, ParameterSet::tr("source count"))) return false;
    const int sourceCount = grid.at(sourceCountField).toInt();
    if (sourceCount < 0) return Fail(error, ParameterSet::tr("Source count cannot be negative."));
    int sourceStart = header + 2;
    if (versioned) {
        const auto& bathymetry = lines.at(sourceStart++);
        if (bathymetry.size() != 3) return Fail(error, ParameterSet::tr("Invalid bathymetry field count."));
        for (int i = 0; i < 3; ++i) {
            const QString field = ParameterSet::tr("bathymetry field %1").arg(i + 1);
            if (!number(bathymetry.at(i), i < 2, field)) return false;
        }
    }
    if (versioned && version >= QStringLiteral("1.2.0") && lines.size() > sourceStart &&
        lines.at(sourceStart).size() == 1) ++sourceStart;
    if (lines.size() - sourceStart != sourceCount)
        return Fail(error, ParameterSet::tr("Source count does not match the number of complete source records."));
    for (int i = 0; i < sourceCount; ++i) {
        const auto& source = lines.at(sourceStart + i);
        if (source.size() != 7)
            return Fail(error, ParameterSet::tr("Source %1 must contain exactly seven fields.").arg(i + 1));
        if (source.at(1) != "0")
            return Fail(error, ParameterSet::tr("Source %1: only ellipsoidal source type 0 is supported by the core parser.").arg(i + 1));
        for (int j = 2; j < 7; ++j) {
            if (!number(source.at(j), false, ParameterSet::tr("source %1 field %2").arg(i + 1).arg(j + 1))) return false;
        }
        sourceNames->push_back(source.first());
    }
    // Feed the checked tokenization to core. In particular, a comment preceded
    // by vertical whitespace must not become an unchecked extra source record.
    for (const auto& line : lines) {
        parserBytes->append(line.join(' ').toUtf8());
        parserBytes->append('\n');
    }
    return true;
}

} // namespace

ParameterSet::ParameterSet(QObject* parent)
    : QObject(parent)
{
}

bool ParameterSet::loadFromFile(const QString& path, QString* error)
{
    if (error) error->clear();
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return Fail(error, tr("Cannot open '%1': %2").arg(path, input.errorString()));
    if (input.size() > MaximumParameterFileBytes)
        return Fail(error, tr("Parameters file exceeds the 16 MiB size limit."));
    const QByteArray bytes = input.read(MaximumParameterFileBytes + 1);
    if (bytes.size() > MaximumParameterFileBytes)
        return Fail(error, tr("Parameters file exceeds the 16 MiB size limit."));
    if (input.error() != QFileDevice::NoError)
        return Fail(error, tr("Cannot read '%1': %2").arg(path, input.errorString()));
    QStringList sourceNames;
    QByteArray parserBytes;
    if (!Preflight(bytes, &sourceNames, &parserBytes, error)) return false;

    try {
        // Keep the exact preflighted tokens in memory. Core owns interpretation;
        // no narrow filename or temporary-directory encoding is involved.
        std::istringstream parserInput(parserBytes.toStdString());
        parserInput.imbue(std::locale::classic());
        DefaultParametersParser parser;
        parser.Read(parserInput);
        ParameterSet candidate;
        candidate.deltaT_ = parser.GetDeltaT();
        candidate.timesteps_ = parser.GetTimesteps();
        candidate.numThreads_ = parser.GetNumThreads();
        candidate.numSubgrids_ = parser.GetNumSubgrids();
        candidate.boundaryExchangeType_ = parser.GetBoundaryExchangeType();
        candidate.hatBoundaryExchangeType_ = parser.GetHatBoundaryExchangeType();
        candidate.deltaXType_ = std::stoi(parser.GetDeltaXType());
        candidate.deltaXStep_ = parser.GetDeltaXStep();
        candidate.deltaYType_ = std::stoi(parser.GetDeltaYType());
        candidate.deltaYStep_ = parser.GetDeltaYStep();
        candidate.generationType_ = QString::fromStdString(parser.GetGenerationType());
        candidate.inputBathGenType_ = static_cast<int>(parser.GetInputBathymetryGenerationType());
        candidate.inputBathType_ = static_cast<int>(parser.GetInputBathymetryType());
        candidate.minDepth_ = parser.GetMinDepthToCalc();
        candidate.coordSystem_ = parser.GetCoordSystem();
        qsizetype sourceIndex = 0;
        for (const auto& src : parser.GetSources()) {
            const auto* ell = dynamic_cast<const EllipsoidalSource*>(src.get());
            if (!ell || src->GetSourceType() != ELLIPSOIDAL)
                return Fail(error, tr("Core returned an unsupported source type."));
            SourceParams sp;
            sp.name = sourceNames.at(sourceIndex++);
            sp.centerX = ell->GetCenterX();
            sp.centerY = ell->GetCenterY();
            sp.radius1 = ell->GetRadius1();
            sp.radius2 = ell->GetRadius2();
            sp.angle = ell->GetAngle();
            candidate.sources_.push_back(sp);
        }
        return applySnapshot(candidate.toSnapshot(), error);
    }
    catch (const std::exception& exception) {
        return Fail(error, tr("Cannot parse '%1': %2").arg(path, QString::fromUtf8(exception.what())));
    }
}

QJsonObject ParameterSet::toSnapshot() const
{
    QJsonArray sources;
    for (const auto& source : sources_) sources.push_back(SourceSnapshot(source));
    return {
        {"schema_version", 1}, {"delta_t", deltaT_}, {"timesteps", timesteps_},
        {"num_threads", numThreads_}, {"num_subgrids", numSubgrids_},
        {"boundary_exchange_type", boundaryExchangeType_},
        {"hat_boundary_exchange_type", hatBoundaryExchangeType_},
        {"delta_x_type", deltaXType_}, {"delta_x_step", deltaXStep_},
        {"delta_y_type", deltaYType_}, {"delta_y_step", deltaYStep_},
        {"generation_type", generationType_},
        {"input_bathymetry_generation_type", inputBathGenType_},
        {"input_bathymetry_type", inputBathType_}, {"minimum_depth_to_calculate", minDepth_},
        {"coord_system", QString::fromStdString(CoordSystemToString(coordSystem_))}, {"sources", sources},
    };
}

bool ParameterSet::applySnapshot(const QJsonObject& snapshot, QString* error)
{
    if (!ValidateParameterSnapshot(snapshot, error)) return false;
    std::vector<SourceParams> sources;
    for (const auto value : snapshot.value("sources").toArray()) {
        const auto object = value.toObject();
        sources.push_back({object.value("name").toString(), object.value("type").toInt(),
                           object.value("center_x").toDouble(), object.value("center_y").toDouble(),
                           object.value("radius1").toDouble(), object.value("radius2").toDouble(),
                           object.value("angle").toDouble()});
    }
    deltaT_ = snapshot.value("delta_t").toDouble();
    timesteps_ = snapshot.value("timesteps").toInt();
    numThreads_ = snapshot.value("num_threads").toInt();
    numSubgrids_ = snapshot.value("num_subgrids").toInt();
    boundaryExchangeType_ = snapshot.value("boundary_exchange_type").toInt();
    hatBoundaryExchangeType_ = snapshot.value("hat_boundary_exchange_type").toInt();
    deltaXType_ = snapshot.value("delta_x_type").toInt();
    deltaXStep_ = snapshot.value("delta_x_step").toDouble();
    deltaYType_ = snapshot.value("delta_y_type").toInt();
    deltaYStep_ = snapshot.value("delta_y_step").toDouble();
    generationType_ = snapshot.value("generation_type").toString();
    inputBathGenType_ = snapshot.value("input_bathymetry_generation_type").toInt();
    inputBathType_ = snapshot.value("input_bathymetry_type").toInt();
    minDepth_ = snapshot.value("minimum_depth_to_calculate").toDouble();
    coordSystem_ = snapshot.value("coord_system").toString() == "Spherical"
        ? CoordSystem::Spherical : CoordSystem::Cartesian;
    sources_ = std::move(sources);
    emit parameterChanged();
    return true;
}

bool ParameterSet::validateSource(const SourceParams& source, QString* error)
{
    auto snapshot = DefaultParameterSnapshot();
    snapshot.insert("sources", QJsonArray{SourceSnapshot(source)});
    return ValidateParameterSnapshot(snapshot, error);
}

bool ParameterSet::saveToFile(const QString& path, QString* error) const
{
    return writeFile(path, inputBathGenType_, inputBathType_, error);
}

bool ParameterSet::saveRunFile(const QString& path, const int bathymetryType, QString* error) const
{
    return writeFile(path, 1, bathymetryType, error);
}

bool ParameterSet::writeFile(const QString& path, const int bathymetryGenerationType,
                             const int bathymetryType, QString* error) const
{
    auto snapshot = toSnapshot();
    snapshot.insert("input_bathymetry_generation_type", bathymetryGenerationType);
    snapshot.insert("input_bathymetry_type", bathymetryType);
    if (!ValidateParameterSnapshot(snapshot, error)) return false;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << "1.2.0\n";
    out << deltaT_ << ' ' << timesteps_ << ' ' << numThreads_ << ' ' << numSubgrids_
        << ' ' << boundaryExchangeType_ << ' ' << hatBoundaryExchangeType_ << '\n';
    out << deltaXType_ << ' ' << deltaXStep_ << ' ' << deltaYType_ << ' '
        << deltaYStep_ << ' ' << generationType_.toStdString() << ' ' << sources_.size() << '\n';
    out << bathymetryGenerationType << ' ' << bathymetryType << ' ' << minDepth_ << '\n';
    out << CoordSystemToString(coordSystem_) << '\n';
    for (const auto& source : sources_) {
        out << source.name.toStdString() << ' ' << source.type << ' ' << source.centerX
            << ' ' << source.centerY << ' ' << source.radius1 << ' ' << source.radius2
            << ' ' << source.angle << '\n';
    }
    const auto serialized = out.str();
    if (serialized.size() > static_cast<size_t>(MaximumParameterFileBytes))
        return Fail(error, tr("Parameters file exceeds the 16 MiB size limit."));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return Fail(error, tr("Cannot save '%1': %2").arg(path, file.errorString()));
    if (file.write(serialized.data(), static_cast<qint64>(serialized.size())) != static_cast<qint64>(serialized.size()))
        return Fail(error, tr("Cannot write '%1': %2").arg(path, file.errorString()));
    if (!file.commit())
        return Fail(error, tr("Cannot replace '%1': %2").arg(path, file.errorString()));
    return true;
}

double ParameterSet::computeCFL(double maxDepth) const
{
    constexpr double g = 9.81;
    double c = std::sqrt(g * maxDepth);
    double dx = (deltaXStep_ > 0) ? deltaXStep_ : 1.0;
    double dy = (deltaYStep_ > 0) ? deltaYStep_ : 1.0;
    return deltaT_ * c * (1.0 / dx + 1.0 / dy);
}

bool ParameterSet::isCFLValid(double maxDepth) const
{
    return computeCFL(maxDepth) < 1.0;
}

// Setters with signal emission
void ParameterSet::setDeltaT(double v) { deltaT_ = v; emit parameterChanged(); }
void ParameterSet::setTimesteps(int v) { timesteps_ = v; emit parameterChanged(); }
void ParameterSet::setNumThreads(int v) { numThreads_ = v; emit parameterChanged(); }
void ParameterSet::setNumSubgrids(int v) { numSubgrids_ = v; emit parameterChanged(); }
void ParameterSet::setBoundaryExchangeType(int v) { boundaryExchangeType_ = v; emit parameterChanged(); }
void ParameterSet::setHatBoundaryExchangeType(int v) { hatBoundaryExchangeType_ = v; emit parameterChanged(); }
void ParameterSet::setDeltaXType(int v) { deltaXType_ = v; emit parameterChanged(); }
void ParameterSet::setDeltaXStep(double v) { deltaXStep_ = v; emit parameterChanged(); }
void ParameterSet::setDeltaYType(int v) { deltaYType_ = v; emit parameterChanged(); }
void ParameterSet::setDeltaYStep(double v) { deltaYStep_ = v; emit parameterChanged(); }
void ParameterSet::setInputBathymetryGenerationType(int v) { inputBathGenType_ = v; emit parameterChanged(); }
void ParameterSet::setInputBathymetryType(int v) { inputBathType_ = v; emit parameterChanged(); }
void ParameterSet::setMinimumDepthToCalculate(double v) { minDepth_ = v; emit parameterChanged(); }
void ParameterSet::setCoordSystem(CoordSystem v) { coordSystem_ = v; emit parameterChanged(); }
void ParameterSet::setGenerationType(const QString& v) { generationType_ = v; emit parameterChanged(); }

void ParameterSet::setSources(const std::vector<SourceParams>& sources)
{
    sources_ = sources;
    emit parameterChanged();
}

void ParameterSet::addSource(const SourceParams& s)
{
    sources_.push_back(s);
    emit parameterChanged();
}

void ParameterSet::removeSource(int index)
{
    if (index >= 0 && index < static_cast<int>(sources_.size())) {
        sources_.erase(sources_.begin() + index);
        emit parameterChanged();
    }
}
