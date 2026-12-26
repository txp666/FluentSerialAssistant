#pragma once

#include "app/core/protocol_template.h"

#include <QtCore/QByteArray>
#include <QtCore/QString>
#include <QtCore/QVector>

namespace AppInspector {

struct InspectedField
{
    QString section;
    QString name;
    int byteOffset = 0;
    int byteLength = 0;
    QString rawText;
    QString decodedText;
    bool ok = true;
};

struct FrameInspection
{
    bool hasTemplate = false;
    QString templateName;
    bool frameValid = false;
    bool checksumChecked = false;
    bool checksumValid = false;
    QString summary;
    QVector<InspectedField> fields;
};

enum class ByteDiffKind
{
    Unchanged,
    Modified,
    Added,
    Removed
};

struct ChangedByteDetail
{
    int offset = 0;
    ByteDiffKind kind = ByteDiffKind::Modified;
    int baselineByte = -1;
    int currentByte = -1;
    quint8 xorMask = 0;
    int changedBitCount = 0;
    QString bitTransitions;
};

struct FrameDiff
{
    int changedBytes = 0;
    int changedBits = 0;
    int lengthDelta = 0;
    QVector<ByteDiffKind> currentByteKinds;
    QVector<ChangedByteDetail> changes;
};

FrameInspection inspectFrame(const QByteArray &frame, const AppProtocol::ProtocolTemplate *protocolTemplate);
FrameDiff diffFrames(const QByteArray &current, const QByteArray &baseline);

} // namespace AppInspector
