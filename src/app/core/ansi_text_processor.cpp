#include "app/core/ansi_text_processor.h"

#include <QtCore/QtGlobal>

namespace {

constexpr int MaxPendingEscapeLength = 32;
constexpr QChar EraseToEolMarker(u'\uE000');
constexpr QChar EraseWholeLineMarker(u'\uE002');

QColor ansi16Color(int index, bool darkTheme)
{
    static constexpr QRgb DarkPalette[16] = {
        0xFF242424, // 0 Black
        0xFFE74856, // 1 Red
        0xFF16C60C, // 2 Green
        0xFFF9F1A5, // 3 Yellow
        0xFF3B78FF, // 4 Blue
        0xFFB4009E, // 5 Magenta
        0xFF61D6D6, // 6 Cyan
        0xFFCCCCCC, // 7 White
        0xFF767676, // 8 Bright Black
        0xFFFF6B78, // 9 Bright Red
        0xFF4ADE80, // 10 Bright Green
        0xFFFDE047, // 11 Bright Yellow
        0xFF60A5FA, // 12 Bright Blue
        0xFFE879F9, // 13 Bright Magenta
        0xFF67E8F9, // 14 Bright Cyan
        0xFFF2F2F2, // 15 Bright White
    };

    static constexpr QRgb LightPalette[16] = {
        0xFF1F2328, // 0 Black
        0xFFC42B1C, // 1 Red
        0xFF0F7B0F, // 2 Green
        0xFF9D5D00, // 3 Yellow
        0xFF005FB8, // 4 Blue
        0xFF881798, // 5 Magenta
        0xFF007A87, // 6 Cyan
        0xFF5C5C5C, // 7 White
        0xFF6E7781, // 8 Bright Black
        0xFFD13438, // 9 Bright Red
        0xFF10893E, // 10 Bright Green
        0xFFB4690E, // 11 Bright Yellow
        0xFF0078D4, // 12 Bright Blue
        0xFFB146C2, // 13 Bright Magenta
        0xFF038387, // 14 Bright Cyan
        0xFF8A8A8A, // 15 Bright White
    };

    const int clamped = qBound(0, index, 15);
    return QColor::fromRgb(darkTheme ? DarkPalette[clamped] : LightPalette[clamped]);
}

QColor ansi256Color(int index, bool darkTheme)
{
    const int clamped = qBound(0, index, 255);
    if (clamped < 16) {
        return ansi16Color(clamped, darkTheme);
    }
    if (clamped < 232) {
        static constexpr int Levels[6] = {0, 95, 135, 175, 215, 255};
        const int offset = clamped - 16;
        const int r = Levels[offset / 36];
        const int g = Levels[(offset / 6) % 6];
        const int b = Levels[offset % 6];
        return QColor(r, g, b);
    }
    const int gray = 8 + (clamped - 232) * 10;
    return QColor(gray, gray, gray);
}

void applySgrParameters(const QString &params, bool darkTheme, AppAnsi::Style *style)
{
    if (!style) {
        return;
    }
    if (params.isEmpty()) {
        *style = AppAnsi::Style{};
        return;
    }

    QVector<int> codes;
    int start = 0;
    const int length = int(params.size());
    while (start <= length) {
        int sep = int(params.indexOf(QLatin1Char(';'), start));
        if (sep < 0) {
            sep = length;
        }
        const QStringView token = QStringView(params).mid(start, sep - start);
        if (token.isEmpty()) {
            codes.append(0);
        } else {
            bool ok = false;
            const int value = token.toInt(&ok);
            if (ok && value >= 0) {
                codes.append(value);
            } else {
                codes.append(-1);
            }
        }
        start = sep + 1;
    }

    for (int idx = 0; idx < codes.size(); ++idx) {
        const int code = codes.at(idx);
        if (code < 0) {
            continue;
        }
        if (code == 0) {
            *style = AppAnsi::Style{};
        } else if (code == 1) {
            style->bold = true;
        } else if (code == 2) {
            style->dim = true;
        } else if (code == 3) {
            style->italic = true;
        } else if (code == 4) {
            style->underline = true;
        } else if (code == 22) {
            style->bold = false;
            style->dim = false;
        } else if (code == 23) {
            style->italic = false;
        } else if (code == 24) {
            style->underline = false;
        } else if (code >= 30 && code <= 37) {
            style->foreground = ansi16Color(code - 30, darkTheme);
        } else if (code == 39) {
            style->foreground = QColor();
        } else if (code >= 40 && code <= 47) {
            style->background = ansi16Color(code - 40, darkTheme);
        } else if (code == 49) {
            style->background = QColor();
        } else if (code >= 90 && code <= 97) {
            style->foreground = ansi16Color(code - 90 + 8, darkTheme);
        } else if (code >= 100 && code <= 107) {
            style->background = ansi16Color(code - 100 + 8, darkTheme);
        } else if (code == 38 || code == 48) {
            QColor &target = (code == 38) ? style->foreground : style->background;
            if (idx + 2 < codes.size() && codes.at(idx + 1) == 5) {
                const int colorIndex = codes.at(idx + 2);
                if (colorIndex >= 0 && colorIndex <= 255) {
                    target = ansi256Color(colorIndex, darkTheme);
                }
                idx += 2;
            } else if (idx + 4 < codes.size() && codes.at(idx + 1) == 2) {
                const int r = codes.at(idx + 2);
                const int g = codes.at(idx + 3);
                const int b = codes.at(idx + 4);
                if (r >= 0 && g >= 0 && b >= 0) {
                    target = QColor(qBound(0, r, 255), qBound(0, g, 255), qBound(0, b, 255));
                }
                idx += 4;
            }
        }
    }
}

void appendStyledChar(AppAnsi::ProcessedChunk *chunk, QChar ch, const AppAnsi::Style &style, bool emitSpans)
{
    const int pos = int(chunk->cleanText.size());
    chunk->cleanText.append(ch);
    if (!emitSpans || style.isPlain()) {
        return;
    }
    if (!chunk->spans.isEmpty()) {
        AppAnsi::Span &last = chunk->spans.last();
        if (last.start + last.length == pos && last.style == style) {
            last.length += 1;
            return;
        }
    }
    chunk->spans.append(AppAnsi::Span{pos, 1, style});
}

struct StyledCell
{
    QChar ch;
    AppAnsi::Style style;
};

} // namespace

namespace AppAnsi {

QString modeKey(Mode mode)
{
    switch (mode) {
    case Mode::Strip:
        return QStringLiteral("strip");
    case Mode::RawSymbols:
        return QStringLiteral("raw");
    case Mode::Color:
    default:
        return QStringLiteral("color");
    }
}

Mode modeFromKey(const QString &key)
{
    const QString normalized = key.trimmed().toLower();
    if (normalized == QStringLiteral("strip")) {
        return Mode::Strip;
    }
    if (normalized == QStringLiteral("raw")) {
        return Mode::RawSymbols;
    }
    return Mode::Color;
}

QString stripAnsi(const QString &text)
{
    QString result;
    result.reserve(text.size());
    const qsizetype length = text.size();
    qsizetype i = 0;
    while (i < length) {
        const QChar ch = text.at(i);
        if (ch != QLatin1Char('\x1b')) {
            result.append(ch);
            ++i;
            continue;
        }
        if (i + 1 >= length) {
            break;
        }
        const QChar next = text.at(i + 1);
        if (next == QLatin1Char('[')) {
            qsizetype j = i + 2;
            while (j < length) {
                const ushort code = text.at(j).unicode();
                if (code >= 0x40 && code <= 0x7E) {
                    ++j;
                    break;
                }
                if (code < 0x20 || code > 0x7E) {
                    break;
                }
                ++j;
            }
            i = j;
            continue;
        }
        if (next == QLatin1Char(']')) {
            qsizetype j = i + 2;
            while (j < length) {
                if (text.at(j) == QLatin1Char('\x07')) {
                    ++j;
                    break;
                }
                if (text.at(j) == QLatin1Char('\x1b') && j + 1 < length && text.at(j + 1) == QLatin1Char('\\')) {
                    j += 2;
                    break;
                }
                ++j;
            }
            i = j;
            continue;
        }
        const ushort nextCode = next.unicode();
        if (nextCode >= 0x20 && nextCode <= 0x2F) {
            qsizetype j = i + 2;
            while (j < length && text.at(j).unicode() >= 0x20 && text.at(j).unicode() <= 0x2F) {
                ++j;
            }
            if (j < length && text.at(j).unicode() >= 0x30 && text.at(j).unicode() <= 0x7E) {
                ++j;
            }
            i = j;
            continue;
        }
        if (nextCode >= 0x30 && nextCode <= 0x7E) {
            i += 2;
            continue;
        }
        ++i;
    }
    return result;
}

QString toVisibleControlText(const QString &text, bool keepNewlines)
{
    QString result;
    result.reserve(text.size());
    for (const QChar ch : text) {
        const ushort code = ch.unicode();
        if (code < 0x20) {
            if (ch == QLatin1Char('\t') || (keepNewlines && ch == QLatin1Char('\n'))) {
                result.append(ch);
            } else {
                result.append(QChar(static_cast<char16_t>(0x2400 + code)));
            }
        } else if (code == 0x7F) {
            result.append(QChar(u'\u2421'));
        } else {
            result.append(ch);
        }
    }
    return result;
}

ProcessedChunk processChunk(const QString &decoded, Mode mode, bool darkTheme, StreamState *state)
{
    ProcessedChunk output;
    QString input;
    if (state && !state->pendingEscape.isEmpty()) {
        input = state->pendingEscape + decoded;
        state->pendingEscape.clear();
    } else {
        input = decoded;
    }

    if (mode == Mode::RawSymbols) {
        output.cleanText = toVisibleControlText(input, true);
        return output;
    }

    const bool emitSpans = (mode == Mode::Color);
    Style activeStyle = state ? state->currentStyle : Style{};
    output.cleanText.reserve(input.size());

    const qsizetype length = input.size();
    qsizetype i = 0;
    while (i < length) {
        const QChar ch = input.at(i);
        if (ch == QLatin1Char('\x1b')) {
            if (i + 1 >= length) {
                if (state) {
                    state->pendingEscape = input.mid(i);
                }
                break;
            }
            const QChar next = input.at(i + 1);
            if (next == QLatin1Char('[')) {
                qsizetype j = i + 2;
                bool terminated = false;
                bool malformed = false;
                while (j < length) {
                    const ushort code = input.at(j).unicode();
                    if (code >= 0x40 && code <= 0x7E) {
                        terminated = true;
                        break;
                    }
                    if (code < 0x20 || code > 0x7E) {
                        malformed = true;
                        break;
                    }
                    ++j;
                }
                if (terminated) {
                    const QChar finalChar = input.at(j);
                    const QString params = input.mid(i + 2, j - (i + 2));
                    if (finalChar == QLatin1Char('m')) {
                        if (emitSpans) {
                            applySgrParameters(params, darkTheme, &activeStyle);
                        }
                    } else if (finalChar == QLatin1Char('K')) {
                        if (params.isEmpty() || params == QStringLiteral("0")) {
                            output.cleanText.append(EraseToEolMarker);
                        } else if (params == QStringLiteral("2")) {
                            output.cleanText.append(EraseWholeLineMarker);
                        }
                    }
                    i = j + 1;
                    continue;
                }
                if (malformed) {
                    i = j;
                    continue;
                }
                if (state && (length - i) <= MaxPendingEscapeLength) {
                    state->pendingEscape = input.mid(i);
                }
                break;
            }
            if (next == QLatin1Char(']')) {
                qsizetype j = i + 2;
                bool terminated = false;
                bool splitSt = false;
                while (j < length) {
                    if (input.at(j) == QLatin1Char('\x07')) {
                        j += 1;
                        terminated = true;
                        break;
                    }
                    if (input.at(j) == QLatin1Char('\x1b')) {
                        if (j + 1 < length && input.at(j + 1) == QLatin1Char('\\')) {
                            j += 2;
                            terminated = true;
                            break;
                        }
                        if (j + 1 >= length) {
                            splitSt = true;
                            break;
                        }
                    }
                    ++j;
                }
                if (terminated) {
                    i = j;
                    continue;
                }
                if ((splitSt || j >= length) && state && (length - i) <= MaxPendingEscapeLength) {
                    state->pendingEscape = input.mid(i);
                }
                break;
            }
            const ushort nextCode = next.unicode();
            if (nextCode >= 0x20 && nextCode <= 0x2F) {
                qsizetype j = i + 2;
                while (j < length && input.at(j).unicode() >= 0x20 && input.at(j).unicode() <= 0x2F) {
                    ++j;
                }
                if (j >= length) {
                    if (state && (length - i) <= MaxPendingEscapeLength) {
                        state->pendingEscape = input.mid(i);
                    }
                    break;
                }
                if (input.at(j).unicode() >= 0x30 && input.at(j).unicode() <= 0x7E) {
                    i = j + 1;
                } else {
                    i = j;
                }
                continue;
            }
            if (nextCode >= 0x30 && nextCode <= 0x7E) {
                i += 2;
                continue;
            }
            ++i;
            continue;
        }

        const ushort code = ch.unicode();
        if (code < 0x20) {
            if (ch == QLatin1Char('\r') || ch == QLatin1Char('\n') || ch == QLatin1Char('\t') ||
                ch == QLatin1Char('\b')) {
                appendStyledChar(&output, ch, activeStyle, emitSpans);
            } else {
                appendStyledChar(&output, QLatin1Char('.'), activeStyle, emitSpans);
            }
        } else {
            appendStyledChar(&output, ch, activeStyle, emitSpans);
        }
        ++i;
    }

    if (state) {
        state->currentStyle = activeStyle;
    }
    return output;
}

ProcessedChunk applyLineOverwrite(const QString &existingLine, const QVector<Span> &existingSpans,
                                  const QString &appendedSegment, const QVector<Span> &appendedSpans)
{
    QVector<StyledCell> cells;
    cells.reserve(existingLine.size() + appendedSegment.size());
    for (const QChar ch : existingLine) {
        cells.append(StyledCell{ch, Style{}});
    }
    for (const Span &span : existingSpans) {
        if (span.length <= 0) {
            continue;
        }
        const int begin = qMax(0, span.start);
        const int end = qMin(int(cells.size()), span.start + span.length);
        for (int i = begin; i < end; ++i) {
            cells[i].style = span.style;
        }
    }

    QVector<Style> appendedStyles(appendedSegment.size());
    for (const Span &span : appendedSpans) {
        if (span.length <= 0) {
            continue;
        }
        const int begin = qMax(0, span.start);
        const int end = qMin(int(appendedStyles.size()), span.start + span.length);
        for (int i = begin; i < end; ++i) {
            appendedStyles[i] = span.style;
        }
    }

    int cursor = int(cells.size());
    for (int i = 0; i < appendedSegment.size(); ++i) {
        const QChar ch = appendedSegment.at(i);
        if (ch == QLatin1Char('\r')) {
            cursor = 0;
        } else if (ch == QLatin1Char('\b')) {
            cursor = qMax(0, cursor - 1);
        } else if (ch == EraseToEolMarker) {
            if (cursor < cells.size()) {
                cells.resize(cursor);
            }
        } else if (ch == EraseWholeLineMarker) {
            cells.clear();
            cursor = 0;
        } else {
            const StyledCell cell{ch, appendedStyles.at(i)};
            if (cursor < cells.size()) {
                cells[cursor] = cell;
            } else {
                cells.append(cell);
            }
            ++cursor;
        }
    }

    ProcessedChunk result;
    result.cleanText.reserve(cells.size());
    for (const StyledCell &cell : cells) {
        appendStyledChar(&result, cell.ch, cell.style, true);
    }
    return result;
}

} // namespace AppAnsi
