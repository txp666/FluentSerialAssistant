#pragma once

#include "app/serial/serial_controller.h"

#include <QtCore/QByteArray>
#include <QtCore/QDateTime>
#include <QtCore/QString>
#include <QtCore/QVector>

namespace AppCapture {

struct CaptureHeader
{
    int version = 1;
    QDateTime createdAt;
    QString sessionAlias;
    SerialPortConfig serialConfig;
    QString protocolTemplateName;
    bool protocolEnabled = false;
};

enum class EntryKind
{
    Record,
    Event
};

struct CaptureEntry
{
    EntryKind kind = EntryKind::Record;
    qint64 offsetMs = 0;
    QDateTime timestamp;
    QString direction; // "rx" or "tx"
    QString source;
    bool stream = false;
    QByteArray bytes;
    QString eventType; // "connected", "disconnected", "trigger", "marker"
    QString detail;
};

struct CaptureDocument
{
    CaptureHeader header;
    QVector<CaptureEntry> entries;
};

QByteArray serializeHeaderLine(const CaptureHeader &header);
QByteArray serializeEntryLine(const CaptureEntry &entry);
bool loadFromFile(const QString &path, CaptureDocument *document, QString *error = nullptr);
bool saveToFile(const QString &path, const CaptureHeader &header, const QVector<CaptureEntry> &entries,
                QString *error = nullptr);

} // namespace AppCapture
