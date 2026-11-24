#include "StrictEngineeringJson.h"
#include <QJsonDocument>
#include <QJsonParseError>
#include <QSet>

namespace {
class Scan final {
    const QByteArray& bytes;
    qsizetype at = 0, nodes = 0;
    quint64 decodedUtf16 = 0;
    QString* error;
    bool fail(const QString& message)
    { if (error) *error = message + QStringLiteral(" at byte %1").arg(at); return false; }
    uchar peek() const { return at < bytes.size() ? static_cast<uchar>(bytes[at]) : 0; }
    void space() { while (peek() == ' ' || peek() == '\n' || peek() == '\r' || peek() == '\t') ++at; }
    bool take(char c) { if (peek() != static_cast<uchar>(c)) return false; ++at; return true; }
    bool textBudget(quint64 units)
    { if (units > 8ULL * 1024 * 1024 - decodedUtf16) return fail(QStringLiteral("JSON decoded text budget exceeded")); decodedUtf16 += units; return true; }
    bool hex(ushort& result)
    {
        if (bytes.size() - at < 4) return fail(QStringLiteral("Truncated Unicode escape"));
        result = 0;
        for (int i = 0; i < 4; ++i) {
            const auto c = peek(); ++at; int value = -1;
            if (c >= '0' && c <= '9') value = c - '0';
            else if (c >= 'a' && c <= 'f') value = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') value = c - 'A' + 10;
            if (value < 0) return fail(QStringLiteral("Invalid Unicode escape"));
            result = static_cast<ushort>((result << 4) | value);
        }
        return true;
    }
    bool string(QString* decoded)
    {
        if (!take('"')) return fail(QStringLiteral("JSON string required"));
        while (at < bytes.size()) {
            auto c = peek(); ++at;
            if (c == '"') return true;
            if (c < 0x20) return fail(QStringLiteral("Unescaped JSON control character"));
            if (c == '\\') {
                if (at >= bytes.size()) return fail(QStringLiteral("Truncated JSON escape"));
                c = peek(); ++at; ushort unit = 0;
                switch (c) {
                case '"': unit = '"'; break; case '\\': unit = '\\'; break; case '/': unit = '/'; break;
                case 'b': unit = 8; break; case 'f': unit = 12; break; case 'n': unit = 10; break;
                case 'r': unit = 13; break; case 't': unit = 9; break;
                case 'u': {
                    if (!hex(unit)) return false;
                    if (unit >= 0xdc00 && unit <= 0xdfff) return fail(QStringLiteral("Lone low surrogate"));
                    if (unit >= 0xd800 && unit <= 0xdbff) {
                        ushort low = 0;
                        if (!take('\\') || !take('u') || !hex(low) || low < 0xdc00 || low > 0xdfff)
                            return fail(QStringLiteral("Lone high surrogate"));
                        if (!textBudget(2)) return false;
                        if (decoded) { decoded->append(QChar(unit)); decoded->append(QChar(low)); }
                        continue;
                    }
                    break;
                }
                default: return fail(QStringLiteral("Invalid JSON escape"));
                }
                if (!textBudget(1)) return false;
                if (decoded) decoded->append(QChar(unit));
                continue;
            }
            uint codepoint = c; int following = 0;
            if (c >= 0x80) {
                if (c >= 0xc2 && c <= 0xdf) { following = 1; codepoint = c & 0x1f; }
                else if (c >= 0xe0 && c <= 0xef) { following = 2; codepoint = c & 0x0f; }
                else if (c >= 0xf0 && c <= 0xf4) { following = 3; codepoint = c & 0x07; }
                else return fail(QStringLiteral("Invalid UTF8 lead byte"));
                for (int i = 0; i < following; ++i) {
                    const auto tail = peek();
                    if (at >= bytes.size() || tail < 0x80 || tail > 0xbf) return fail(QStringLiteral("Invalid UTF8 continuation"));
                    ++at; codepoint = (codepoint << 6) | (tail & 0x3f);
                }
                if ((following == 1 && codepoint < 0x80) || (following == 2 && codepoint < 0x800) ||
                    (following == 3 && codepoint < 0x10000) || codepoint > 0x10ffff ||
                    (codepoint >= 0xd800 && codepoint <= 0xdfff)) return fail(QStringLiteral("Non-scalar or overlong UTF8"));
            }
            if (!textBudget(codepoint > 0xffff ? 2 : 1)) return false;
            if (decoded) {
                if (codepoint <= 0xffff) decoded->append(QChar(static_cast<ushort>(codepoint)));
                else { const auto scalar = codepoint - 0x10000; decoded->append(QChar(static_cast<ushort>(0xd800 + (scalar >> 10)))); decoded->append(QChar(static_cast<ushort>(0xdc00 + (scalar & 0x3ff)))); }
            }
        }
        return fail(QStringLiteral("Unterminated JSON string"));
    }
    bool number()
    {
        take('-');
        if (!take('0')) { if (peek() < '1' || peek() > '9') return fail(QStringLiteral("Invalid JSON number")); while (peek() >= '0' && peek() <= '9') ++at; }
        if (take('.')) { if (peek() < '0' || peek() > '9') return fail(QStringLiteral("Missing fractional digits")); while (peek() >= '0' && peek() <= '9') ++at; }
        if (peek() == 'e' || peek() == 'E') { ++at; if (peek() == '+' || peek() == '-') ++at; if (peek() < '0' || peek() > '9') return fail(QStringLiteral("Missing exponent digits")); while (peek() >= '0' && peek() <= '9') ++at; }
        return true;
    }
    bool literal(const char* text)
    { for (const char* p = text; *p; ++p) if (!take(*p)) return fail(QStringLiteral("Invalid JSON literal")); return true; }
    bool value(int depth)
    {
        if (depth > 64 || ++nodes > 262144) return fail(QStringLiteral("JSON depth/node budget exceeded"));
        space(); const auto c = peek();
        if (c == '"') return string(nullptr);
        if (c == '{') {
            ++at; space(); if (take('}')) return true; QSet<QString> keys;
            while (true) {
                QString key; if (!string(&key)) return false;
                if (keys.contains(key)) return fail(QStringLiteral("Duplicate decoded JSON key"));
                keys.insert(key); space(); if (!take(':')) return fail(QStringLiteral("Missing object colon"));
                if (!value(depth + 1)) return false;
                space(); if (take('}')) return true; if (!take(',')) return fail(QStringLiteral("Missing object delimiter")); space();
            }
        }
        if (c == '[') {
            ++at; space(); if (take(']')) return true;
            while (true) { if (!value(depth + 1)) return false; space(); if (take(']')) return true; if (!take(',')) return fail(QStringLiteral("Missing array delimiter")); }
        }
        if (c == 't') return literal("true"); if (c == 'f') return literal("false"); if (c == 'n') return literal("null");
        if (c == '-' || (c >= '0' && c <= '9')) return number();
        return fail(QStringLiteral("Invalid JSON value"));
    }
public:
    Scan(const QByteArray& input, QString* why) : bytes(input), error(why) {}
    bool run() { space(); if (peek() != '{') return fail(QStringLiteral("JSON object root required")); if (!value(0)) return false; space(); return at == bytes.size() || fail(QStringLiteral("Trailing JSON bytes")); }
};
}
bool StrictEngineeringJson::wellFormedUtf16(const QString& text)
{
    for(qsizetype i=0;i<text.size();++i){const auto c=text[i].unicode();if(c>=0xdc00&&c<=0xdfff)return false;if(c>=0xd800&&c<=0xdbff){if(++i>=text.size())return false;const auto low=text[i].unicode();if(low<0xdc00||low>0xdfff)return false;}}
    return true;
}
bool StrictEngineeringJson::parseObject(const QByteArray& bytes, qsizetype maximumBytes, QJsonObject& output, QString* error)
{
    if (error) error->clear();
    if (bytes.isEmpty() || bytes.size() > maximumBytes) { if (error) *error = QStringLiteral("Raw JSON byte budget exceeded."); return false; }
    Scan scan(bytes, error); if (!scan.run()) return false;
    QJsonParseError parseError; const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) { if (error) *error = QStringLiteral("Qt rejected prevalidated JSON."); return false; }
    output = document.object(); return true;
}
