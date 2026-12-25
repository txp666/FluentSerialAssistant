#pragma once

#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtGui/QColor>

namespace AppAnsi {

enum class Mode
{
    Color,
    Strip,
    RawSymbols
};

QString modeKey(Mode mode); // "color", "strip", "raw"
Mode modeFromKey(const QString &key);

struct Style
{
    QColor foreground;
    QColor background;
    bool bold = false;
    bool dim = false;
    bool italic = false;
    bool underline = false;

    bool isPlain() const
    {
        return !foreground.isValid() && !background.isValid() && !bold && !dim && !italic && !underline;
    }
    bool operator==(const Style &other) const
    {
        return foreground == other.foreground && background == other.background && bold == other.bold &&
               dim == other.dim && italic == other.italic && underline == other.underline;
    }
};

struct Span
{
    int start = 0;
    int length = 0;
    Style style;
};

struct StreamState
{
    QString pendingEscape;
    Style currentStyle;
    void reset()
    {
        pendingEscape.clear();
        currentStyle = Style{};
    }
};

struct ProcessedChunk
{
    QString cleanText;
    QVector<Span> spans;
};

QString stripAnsi(const QString &text);
QString toVisibleControlText(const QString &text, bool keepNewlines = true);
ProcessedChunk processChunk(const QString &decoded, Mode mode, bool darkTheme, StreamState *state = nullptr);
ProcessedChunk applyLineOverwrite(const QString &existingLine, const QVector<Span> &existingSpans,
                                  const QString &appendedSegment, const QVector<Span> &appendedSpans);

} // namespace AppAnsi
