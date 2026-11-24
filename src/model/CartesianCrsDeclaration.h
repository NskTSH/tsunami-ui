#pragma once

#include <QRegularExpression>
#include <QString>

// Negative-only consistency check, not a CRS registry or a metre allowlist.
// Unknown/custom Cartesian declarations remain the operator's responsibility.
// Draft storage deliberately does not call this; numerical metre boundaries do.
class CartesianCrsDeclaration final
{
public:
    static bool isKnownGeographic(const QString& declaration)
    {
        // Only the named WGS84 geographic identifiers and their standard OGC
        // namespace forms are recognized. No coordinate transform is implied.
        static const QRegularExpression known(QStringLiteral(
            "\\A(?:epsg\\s*:\\s*0*4326|ogc\\s*:\\s*crs84|"
            "urn:(?:x-)?ogc:def:crs:(?:epsg:[^:]*:0*4326|ogc:[^:]*:crs84)|"
            "https?://www\\.opengis\\.net/(?:def/crs/(?:epsg/[^/]+/0*4326|ogc/[^/]+/crs84)/?|"
            "gml/srs/epsg\\.xml#0*4326))\\z"), QRegularExpression::CaseInsensitiveOption);
        return known.match(declaration.trimmed()).hasMatch();
    }

    static bool validate(const QString& declaration, QString* error = nullptr)
    {
        if (error) error->clear();
        if (!isKnownGeographic(declaration)) return true;
        if (error) *error = QStringLiteral("Geographic CRS '%1' cannot be declared Cartesian metres. Reproject externally and declare the existing metric CRS; preparation does not reproject coordinates.")
            .arg(declaration.trimmed());
        return false;
    }
};
