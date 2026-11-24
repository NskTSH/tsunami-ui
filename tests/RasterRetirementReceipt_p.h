#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

namespace RasterRetirementReceipt {
inline bool Unsigned(const QJsonValue& value, quint64& output)
{
    if (!value.isString()) return false;
    const auto text = value.toString(); bool okay = false;
    const quint64 parsed = text.toULongLong(&okay);
    if (!okay || QString::number(parsed) != text) return false;
    output = parsed; return true;
}
inline bool Boolean(const QJsonObject& row, const QString& field, bool expected)
{ return row.value(field).isBool() && row.value(field).toBool() == expected; }
inline bool Validate(const QByteArray& bytes, quint64 processId, const QString& birth,
    const QString& sourceSha, quint64 encodedBytes, QString* error = nullptr)
{
    const auto reject = [error](const QString& why) { if (error) *error = why; return false; };
    if (bytes.isEmpty() || bytes.size() > 64 * 1024 || !bytes.endsWith('\n')) return reject("Missing/bounded child receipt.");
    auto lines = bytes.split('\n'); lines.removeLast();
    const QStringList events{"started", "source-opened", "hdf-read-held", "close-requested", "ui-heartbeat", "ui-heartbeat",
        "hdf-read-release", "native-tls-held", "tls-heartbeat", "tls-heartbeat", "native-tls-release",
        "all-workers-stopped", "window-closed", "quit-authorized", "about-to-quit", "event-loop-returned"};
    if (lines.size() != events.size()) return reject("The actual close event set/order is incomplete or contains failure/unknown events.");
    quint64 previous = 0;
    for (qsizetype index = 0; index < lines.size(); ++index) {
        QJsonParseError parse; const auto document = QJsonDocument::fromJson(lines[index], &parse);
        if (parse.error != QJsonParseError::NoError || !document.isObject()) return reject("Malformed child receipt.");
        const auto row = document.object(); quint64 sequence = 0, pid = 0, elapsed = 0;
        if (row.value("event") != QJsonValue(events[index]) || !Unsigned(row.value("sequence"), sequence) ||
            sequence != static_cast<quint64>(index + 1) || !Unsigned(row.value("process_id"), pid) || pid != processId ||
            row.value("birth_filetime") != QJsonValue(birth) || !Unsigned(row.value("elapsed_ns"), elapsed) || elapsed < previous)
            return reject("Child identity, monotonic ordering or exact close event differs.");
        previous = elapsed;
        if (index == 0 && !Boolean(row, "negative_control", false)) return reject("Negative child cannot qualify normal close.");
        if (index == 1) {
            quint64 size = 0;
            if (row.value("source_sha256") != QJsonValue(sourceSha) || !Unsigned(row.value("encoded_bytes"), size) ||
                size != encodedBytes || !Boolean(row, "full_payload_validated", false))
                return reject("Real HDF identity/payload scope differs from the independent fixture bytes.");
        }
        if (index == 2) {
            quint64 completed = 0, total = 0, request = 0;
            if (!Unsigned(row.value("bytes_completed"), completed) || !Unsigned(row.value("bytes_total"), total) ||
                !Unsigned(row.value("request_id"), request) || !request || !completed || completed >= total || total != 4 * 4 * sizeof(double))
                return reject("No controlled active nonzero HDF selected payload was proved.");
        }
        if (index == 3 && (!Boolean(row, "accepted", false) || !Boolean(row, "visible", true) ||
                !Boolean(row, "runtime_stopped", false))) return reject("Window close escaped the active HDF barrier.");
        if ((index == 4 || index == 5) && (row.value("index") != QJsonValue(static_cast<int>(index - 3)) ||
                !Boolean(row, "visible", true) || !Boolean(row, "runtime_stopped", false)))
            return reject("Responsive owner heartbeats while actual HDF work was held were not proved.");
        if ((index == 7 || index == 8 || index == 9) && (!Boolean(row, "cleanup_complete", true) ||
                !Boolean(row, "runtime_stopped", false) || !Boolean(row, "visible", true)))
            return reject("Backend cleanup did not retain the native/TLS tail behind the close barrier.");
        if ((index == 8 || index == 9) && row.value("index") != QJsonValue(static_cast<int>(index - 7)))
            return reject("Native/TLS-tail owner heartbeat order differs.");
        if ((index == 11 || index == 12) && (!Boolean(row, "all_stopped", true) || !Boolean(row, "runtime_stopped", true)))
            return reject("A close event preceded actual retirement of all participants.");
        if (index >= 13 && !Boolean(row, "all_stopped", true)) return reject("Quit/static teardown preceded worker stop.");
        if (index == 14 && !Boolean(row, "authorized", true)) return reject("Application quit bypassed its sole retirement owner.");
        if (index == 15 && row.value("result") != QJsonValue(0)) return reject("Application event loop did not return normally.");
    }
    return true;
}
}
