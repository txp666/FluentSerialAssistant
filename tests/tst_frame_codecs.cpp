#include "app/core/ansi_text_processor.h"
#include "app/core/app_i18n.h"
#include "app/core/async_file_writer.h"
#include "app/core/checksum_utils.h"
#include "app/core/hex_utils.h"
#include "app/core/modbus_utils.h"
#include "app/core/protocol_template.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTranslator>
#include <QtTest/QTest>

#include <functional>

class FrameCodecsTest : public QObject
{
    Q_OBJECT

  private slots:
    void hexPayloadsParse_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("spaced") << QStringLiteral("AA 55 10") << QByteArray::fromHex("AA5510");
        QTest::newRow("separators") << QStringLiteral("aa,55;10-ff\t01\n02") << QByteArray::fromHex("AA5510FF0102");
        QTest::newRow("prefixed") << QStringLiteral("0xAA 0X5 0x0a") << QByteArray::fromHex("AA050A");
        QTest::newRow("packed") << QStringLiteral("AA55FF") << QByteArray::fromHex("AA55FF");
        QTest::newRow("prefixed packed") << QStringLiteral("0xAA55") << QByteArray::fromHex("AA55");
        QTest::newRow("single digits") << QStringLiteral("A B") << QByteArray::fromHex("0A0B");
        QTest::newRow("empty") << QString() << QByteArray();
        QTest::newRow("blank") << QStringLiteral(" \n\t ") << QByteArray();
    }

    void hexPayloadsParse()
    {
        QFETCH(QString, input);
        QFETCH(QByteArray, bytes);
        const HexParseResult result = parseHexPayload(input);
        QVERIFY2(result.ok, qPrintable(result.errorMessage));
        QCOMPARE(result.bytes, bytes);
        QCOMPARE(result.errorOffset, qsizetype(-1));
    }

    void malformedHexReportsWhere_data()
    {
        QTest::addColumn<QString>("input");
        QTest::addColumn<int>("offset");
        QTest::addColumn<QByteArray>("message");
        QTest::newRow("letter") << QStringLiteral("AA ZZ") << 3 << QByteArray("包含非 HEX 字符");
        QTest::newRow("full width") << QStringLiteral("ＡＡ") << 0 << QByteArray("包含非 HEX 字符");
        QTest::newRow("prefix inside") << QStringLiteral("AA0x55") << 3 << QByteArray("包含非 HEX 字符");
        QTest::newRow("bare prefix") << QStringLiteral("AA 0x") << 3 << QByteArray("0x 后缺少字节");
        QTest::newRow("odd packed") << QStringLiteral("ABC") << 0 << QByteArray("连续 HEX 字符数量必须为偶数");
        QTest::newRow("odd prefixed") << QStringLiteral("11 0xABC") << 5 << QByteArray("连续 HEX 字符数量必须为偶数");
        QTest::newRow("only separators") << QStringLiteral(", ;-") << 0 << QByteArray("没有解析到有效字节");
    }

    void malformedHexReportsWhere()
    {
        QFETCH(QString, input);
        QFETCH(int, offset);
        QFETCH(QByteArray, message);
        const HexParseResult result = parseHexPayload(input);
        QVERIFY(!result.ok);
        QVERIFY(result.bytes.isEmpty());
        QCOMPARE(result.errorOffset, qsizetype(offset));
        QCOMPARE(result.errorMessage, AppI18n::text(message.constData()));
    }

    void hexRoundTripsEveryByte()
    {
        QByteArray bytes;
        for (int value = 0; value < 256; ++value) {
            bytes.append(static_cast<char>(value));
        }
        const QString hex = bytesToHex(bytes);
        QVERIFY(hex.startsWith(QStringLiteral("00 01 02")));
        QVERIFY(hex.endsWith(QStringLiteral("FE FF")));
        QCOMPARE(parseHexPayload(hex).bytes, bytes);
        QCOMPARE(bytesToHex(QByteArray()), QString());
    }

    void checksumsMatchStandardCheckValues_data()
    {
        QTest::addColumn<QString>("algorithm");
        QTest::addColumn<quint32>("value");
        // Check values of each algorithm for the ASCII input "123456789".
        QTest::newRow("crc16-modbus") << QStringLiteral("crc16-modbus") << quint32(0x4B37);
        QTest::newRow("crc16-ccitt-false") << QStringLiteral("crc16-ccitt") << quint32(0x29B1);
        QTest::newRow("crc32") << QStringLiteral("crc32") << quint32(0xCBF43926);
        QTest::newRow("modbus-alias") << QStringLiteral(" Modbus ") << quint32(0x4B37);
    }

    void checksumsMatchStandardCheckValues()
    {
        QFETCH(QString, algorithm);
        QFETCH(quint32, value);
        const auto result =
            AppChecksum::calculate(QByteArrayLiteral("123456789"), algorithm, AppChecksum::ByteOrder::BigEndian);
        QVERIFY(result.ok);
        QCOMPARE(result.value, value);
    }

    void unsupportedChecksumAlgorithmIsReportedInsteadOfReplaced()
    {
        QVERIFY(AppChecksum::isSupportedAlgorithm(QStringLiteral("CRC32")));
        QVERIFY(!AppChecksum::isSupportedAlgorithm(QStringLiteral("crc8")));
        const auto unknown = AppChecksum::calculate(QByteArrayLiteral("123456789"), QStringLiteral("crc8"),
                                                    AppChecksum::ByteOrder::LittleEndian);
        QVERIFY(!unknown.ok);
        QVERIFY(!unknown.errorMessage.isEmpty());

        AppProtocol::ProtocolTemplate protocol = AppProtocol::defaultTemplate();
        QByteArray checked = QByteArray::fromHex("AA550310010203");
        checked += AppChecksum::calculate(checked, protocol.checksumAlgorithm, protocol.checksumByteOrder).bytes;
        QVERIFY(AppProtocol::parseFrame(checked, protocol).checksumValid);
        // A template naming an unsupported algorithm must not be checked as CRC16-Modbus.
        protocol.checksumAlgorithm = QStringLiteral("crc8");
        const auto parsed = AppProtocol::parseFrame(checked, protocol);
        QVERIFY(!parsed.ok);
        QVERIFY(!parsed.checksumChecked);
        QCOMPARE(parsed.errorMessage, unknown.errorMessage);
    }

    void checksumRangeSkipsLeadingAndTrailingBytes()
    {
        const auto order = AppChecksum::ByteOrder::LittleEndian;
        const QString crc = QStringLiteral("crc16-modbus");
        const QByteArray data = QByteArray::fromHex("AA55010203040D0A");
        const auto ranged = AppChecksum::calculate(data, crc, order, 2, 2);
        QVERIFY(ranged.ok);
        QCOMPARE(ranged.bytes, AppChecksum::calculate(QByteArray::fromHex("01020304"), crc, order).bytes);
        QCOMPARE(AppChecksum::calculate(data, crc, order, 0, 0).bytes, AppChecksum::calculate(data, crc, order).bytes);
        // Skipping every byte, or a negative count, leaves nothing to check.
        for (const auto &skip :
             {qMakePair(8, 0), qMakePair(0, 8), qMakePair(4, 4), qMakePair(6, 3), qMakePair(-1, 0)}) {
            const auto empty = AppChecksum::calculate(data, crc, order, skip.first, skip.second);
            QVERIFY(!empty.ok);
            QVERIFY(!empty.errorMessage.isEmpty());
        }
    }

    void checksumStartAndTrailerShapeTheFrame()
    {
        AppProtocol::ProtocolTemplate protocol = AppProtocol::defaultTemplate();
        protocol.checksumStart = 2;
        protocol.trailer = QByteArray::fromHex("0D0A");
        // AA 55 | LEN 03 | CMD 10 | 01 02 03 | CRC over LEN..payload | 0D 0A
        const QByteArray body = QByteArray::fromHex("AA550310010203");
        const QByteArray crc =
            AppChecksum::calculate(body.mid(2), protocol.checksumAlgorithm, protocol.checksumByteOrder).bytes;
        const QByteArray frame = body + crc + protocol.trailer;
        const auto parsed = AppProtocol::parseFrame(frame, protocol);
        QVERIFY2(parsed.ok && parsed.checksumValid, qPrintable(parsed.errorMessage));
        QCOMPARE(parsed.frameLength, int(frame.size()));
        QCOMPARE(parsed.payload, QByteArray::fromHex("010203"));
        QCOMPARE(parsed.checksum, crc);
        const auto layout = AppProtocol::frameLayout(frame, protocol);
        QCOMPARE(layout.checksumOffset, qint64(7));
        QCOMPARE(layout.trailerOffset, qint64(9));
        QCOMPARE(layout.frameLength, qint64(11));

        AppProtocol::ProtocolTemplate wholeFrame = protocol;
        wholeFrame.checksumStart = 0;
        QVERIFY(!AppProtocol::parseFrame(frame, wholeFrame).checksumValid);

        QByteArray wrongTrailer = frame;
        wrongTrailer[wrongTrailer.size() - 1] = '\x0B';
        const auto mismatch = AppProtocol::parseFrame(wrongTrailer, protocol);
        QVERIFY(!mismatch.ok);
        QCOMPARE(mismatch.errorMessage, AppI18n::text("帧尾不匹配"));

        AppProtocol::ProtocolTemplate frameLength = protocol;
        frameLength.lengthMode = AppProtocol::LengthMode::FrameLength;
        const QByteArray example = AppProtocol::exampleFrame(frameLength);
        QVERIFY(example.endsWith(protocol.trailer));
        QCOMPARE(int(static_cast<unsigned char>(example.at(2))), int(example.size()));
        const auto parsedExample = AppProtocol::parseFrame(example, frameLength);
        QVERIFY2(parsedExample.ok && parsedExample.checksumValid, qPrintable(parsedExample.errorMessage));

        AppProtocol::ProtocolTemplate pastChecksum = protocol;
        pastChecksum.checksumStart = 7;
        const auto late = AppProtocol::parseFrame(frame, pastChecksum);
        QVERIFY(!late.ok);
        QCOMPARE(late.errorMessage, AppI18n::text("校验起始偏移应小于校验位置 %1").arg(7));
        // The example frame has a longer payload, so it needs a later start to fail.
        QVERIFY(!AppProtocol::exampleFrame(pastChecksum).isEmpty());
        pastChecksum.checksumStart = 100;
        QVERIFY(AppProtocol::exampleFrame(pastChecksum).isEmpty());

        QVERIFY(AppProtocol::fromJson(AppProtocol::toJson(protocol)) == protocol);
        // Templates saved before these fields existed check the whole frame and have no trailer.
        QJsonObject saved = AppProtocol::toJson(AppProtocol::defaultTemplate());
        saved.remove(QStringLiteral("checksumStart"));
        saved.remove(QStringLiteral("trailer"));
        QVERIFY(AppProtocol::fromJson(saved) == AppProtocol::defaultTemplate());
    }

    void exampleFramesParseWithTheirTemplate()
    {
        AppProtocol::ProtocolTemplate frameLength = AppProtocol::defaultTemplate();
        frameLength.lengthMode = AppProtocol::LengthMode::FrameLength;
        frameLength.lengthSize = 2;
        frameLength.lengthByteOrder = AppChecksum::ByteOrder::LittleEndian;
        frameLength.commandOffset = 4;
        frameLength.payloadOffset = 5;
        frameLength.checksumAlgorithm = QStringLiteral("crc32");
        for (const AppProtocol::ProtocolTemplate &protocol : {AppProtocol::defaultTemplate(), frameLength}) {
            const auto parsed = AppProtocol::parseFrame(AppProtocol::exampleFrame(protocol), protocol);
            QVERIFY2(parsed.ok && parsed.checksumValid, qPrintable(parsed.errorMessage));
        }
        // A header longer than the frame its fields describe cannot form a frame.
        AppProtocol::ProtocolTemplate impossible = AppProtocol::defaultTemplate();
        impossible.header = QByteArray(16, '\xAA');
        QVERIFY(AppProtocol::exampleFrame(impossible).isEmpty());
    }

    void frameLayoutMatchesTheParser()
    {
        AppProtocol::ProtocolTemplate frameLength = AppProtocol::defaultTemplate();
        frameLength.lengthMode = AppProtocol::LengthMode::FrameLength;
        AppProtocol::ProtocolTemplate fixedPayload = AppProtocol::defaultTemplate();
        fixedPayload.lengthSize = 0;
        fixedPayload.payloadLength = 2;
        AppProtocol::ProtocolTemplate noLength = AppProtocol::defaultTemplate();
        noLength.lengthSize = 0;
        AppProtocol::ProtocolTemplate trailer = AppProtocol::defaultTemplate();
        trailer.trailer = QByteArray::fromHex("0D0A");
        AppProtocol::ProtocolTemplate trailerNoLength = noLength;
        trailerNoLength.trailer = QByteArray::fromHex("03");
        for (const AppProtocol::ProtocolTemplate &protocol :
             {AppProtocol::defaultTemplate(), frameLength, fixedPayload, noLength, trailer, trailerNoLength}) {
            const QByteArray frame = AppProtocol::exampleFrame(protocol);
            const auto parsed = AppProtocol::parseFrame(frame, protocol);
            QVERIFY2(parsed.ok && parsed.checksumValid, qPrintable(parsed.errorMessage));
            const auto layout = AppProtocol::frameLayout(frame, protocol);
            QCOMPARE(layout.lengthValue, parsed.lengthValue);
            QCOMPARE(layout.frameLength, qint64(parsed.frameLength));
            QCOMPARE(layout.payloadLength, qint64(parsed.payload.size()));
            QCOMPARE(layout.trailerOffset, qint64(parsed.frameLength - protocol.trailer.size()));
            QCOMPARE(layout.checksumOffset, layout.trailerOffset - parsed.checksum.size());
        }
        // A length field past the end of the frame reads as 0.
        const auto truncated = AppProtocol::frameLayout(QByteArray::fromHex("AA55"), AppProtocol::defaultTemplate());
        QCOMPARE(truncated.lengthValue, 0u);
        QCOMPARE(truncated.frameLength, qint64(6));
    }

    void templatesCompareEveryField()
    {
        const AppProtocol::ProtocolTemplate base = AppProtocol::defaultTemplate();
        QVERIFY(base == AppProtocol::defaultTemplate());
        const QList<std::function<void(AppProtocol::ProtocolTemplate &)>> changes = {
            [](auto &item) { item.name = QStringLiteral("other"); },
            [](auto &item) { item.header = QByteArray::fromHex("BB66"); },
            [](auto &item) { item.lengthOffset = 1; },
            [](auto &item) { item.lengthSize = 2; },
            [](auto &item) { item.lengthMode = AppProtocol::LengthMode::FrameLength; },
            [](auto &item) { item.lengthByteOrder = AppChecksum::ByteOrder::LittleEndian; },
            [](auto &item) { item.commandOffset = 4; },
            [](auto &item) { item.commandSize = 2; },
            [](auto &item) { item.payloadOffset = 5; },
            [](auto &item) { item.payloadLength = 3; },
            [](auto &item) { item.checksumAlgorithm = QStringLiteral("crc32"); },
            [](auto &item) { item.checksumByteOrder = AppChecksum::ByteOrder::BigEndian; },
            [](auto &item) { item.checksumStart = 2; },
            [](auto &item) { item.trailer = QByteArray::fromHex("0D0A"); },
        };
        for (const auto &change : changes) {
            AppProtocol::ProtocolTemplate changed = base;
            change(changed);
            QVERIFY(!(changed == base));
        }
    }

    void englishModbusSummariesKeepTheirCase()
    {
        Q_INIT_RESOURCE(app);
        QTranslator translator;
        QVERIFY(translator.load(QStringLiteral(":/app/i18n/fluentserialassistant.en_US.qm")));
        QVERIFY(QCoreApplication::installTranslator(&translator));
        const auto withCrc = [](QByteArray frame) {
            return frame +
                   AppChecksum::calculate(frame, QStringLiteral("crc16-modbus"), AppChecksum::ByteOrder::LittleEndian)
                       .bytes;
        };
        const auto response = AppModbus::parseResponse(withCrc(QByteArray::fromHex("010F0000000A")));
        const auto exception = AppModbus::parseResponse(withCrc(QByteArray::fromHex("018F02")));
        QCoreApplication::removeTranslator(&translator);
        QVERIFY(response.recognized && exception.recognized);
        // Only the function code is upper case.
        QVERIFY2(response.summary.startsWith(QStringLiteral("Modbus response · Slave ID 1 · Function 0x0F")),
                 qPrintable(response.summary));
        QVERIFY2(exception.summary.startsWith(QStringLiteral("Modbus exception · Slave ID 1 · Function 0x8F")),
                 qPrintable(exception.summary));
    }

    void modbusQuantitiesFitOneFrame_data()
    {
        QTest::addColumn<QString>("function");
        QTest::addColumn<int>("maximum");
        QTest::newRow("read-coils") << QStringLiteral("read-coils") << 2000;
        QTest::newRow("read-registers") << QStringLiteral("read-holding-registers") << 125;
        QTest::newRow("write-coils") << QStringLiteral("write-multiple-coils") << 1968;
        QTest::newRow("write-registers") << QStringLiteral("write-multiple-registers") << 123;
        QTest::newRow("write-single-register") << QStringLiteral("write-single-register") << 1;
    }

    void modbusQuantitiesFitOneFrame()
    {
        QFETCH(QString, function);
        QFETCH(int, maximum);
        const AppModbus::FunctionOption option = AppModbus::functionForKey(function);
        QCOMPARE(int(AppModbus::maximumQuantity(option)), maximum);
        const auto values = [&option](int count) {
            return QStringList(count, option.coil ? QStringLiteral("1") : QStringLiteral("7")).join(QLatin1Char(' '));
        };

        AppModbus::RequestConfig config;
        config.functionKey = function;
        config.quantity = static_cast<quint16>(maximum);
        config.valuesText = option.write ? values(maximum) : QString();
        const auto accepted = AppModbus::buildRequest(config);
        QVERIFY2(accepted.ok, qPrintable(accepted.errorMessage));
        // An RTU frame (address, PDU and CRC) holds at most 256 bytes.
        QVERIFY(accepted.frame.size() <= 256);

        if (option.write && !option.multiple) {
            return;
        }
        config.quantity = static_cast<quint16>(maximum + 1);
        config.valuesText = option.write ? values(maximum + 1) : QString();
        const auto rejected = AppModbus::buildRequest(config);
        QVERIFY(!rejected.ok);
        QVERIFY(rejected.errorMessage.contains(QString::number(maximum)));
    }

    void ansiProcessorParsesColorsSplitEscapesAndModes()
    {
        QCOMPARE(AppAnsi::modeKey(AppAnsi::Mode::Color), QStringLiteral("color"));
        QCOMPARE(AppAnsi::modeKey(AppAnsi::Mode::Strip), QStringLiteral("strip"));
        QCOMPARE(AppAnsi::modeKey(AppAnsi::Mode::RawSymbols), QStringLiteral("raw"));
        QCOMPARE(AppAnsi::modeFromKey(QStringLiteral("strip")), AppAnsi::Mode::Strip);
        QCOMPARE(AppAnsi::modeFromKey(QStringLiteral("RAW")), AppAnsi::Mode::RawSymbols);
        QCOMPARE(AppAnsi::modeFromKey(QStringLiteral("unknown")), AppAnsi::Mode::Color);

        // 16-color SGR differs between light and dark themes and supports attributes/resets.
        const QString sgr16 = QStringLiteral("\x1b[1;3;4;31;42mHi\x1b[22;23;24;39;49mPlain\x1b[94mBright");
        const auto dark16 = AppAnsi::processChunk(sgr16, AppAnsi::Mode::Color, true);
        const auto light16 = AppAnsi::processChunk(sgr16, AppAnsi::Mode::Color, false);
        QCOMPARE(dark16.cleanText, QStringLiteral("HiPlainBright"));
        QCOMPARE(dark16.spans.size(), 2);
        QCOMPARE(dark16.spans.at(0).start, 0);
        QCOMPARE(dark16.spans.at(0).length, 2);
        QVERIFY(dark16.spans.at(0).style.bold && dark16.spans.at(0).style.italic && dark16.spans.at(0).style.underline);
        QVERIFY(dark16.spans.at(0).style.foreground.isValid() && dark16.spans.at(0).style.background.isValid());
        QVERIFY(dark16.spans.at(0).style.foreground != light16.spans.at(0).style.foreground);
        QCOMPARE(dark16.spans.at(1).start, 7);
        QCOMPARE(dark16.spans.at(1).length, 6);
        QVERIFY(!dark16.spans.at(1).style.bold && dark16.spans.at(1).style.foreground.isValid());

        // 256-color and 24-bit TrueColor + OSC stripping.
        const QString extended = QStringLiteral(
            "\x1b]0;Window Title\x07\x1b[38;5;196;48;5;238mA\x1b[38;2;12;34;56;48;2;78;90;123mB\x1b]0;ST\x1b\\");
        const auto extChunk = AppAnsi::processChunk(extended, AppAnsi::Mode::Color, true);
        QCOMPARE(extChunk.cleanText, QStringLiteral("AB"));
        QCOMPARE(extChunk.spans.size(), 2);
        QCOMPARE(extChunk.spans.at(0).style.foreground, QColor(255, 0, 0));
        QCOMPARE(extChunk.spans.at(0).style.background, QColor(68, 68, 68));
        QCOMPARE(extChunk.spans.at(1).style.foreground, QColor(12, 34, 56));
        QCOMPARE(extChunk.spans.at(1).style.background, QColor(78, 90, 123));

        // Split CSI across chunks using StreamState.
        AppAnsi::StreamState state;
        const auto part1 =
            AppAnsi::processChunk(QStringLiteral("Pre\x1b[38;2;100;"), AppAnsi::Mode::Color, true, &state);
        QCOMPARE(part1.cleanText, QStringLiteral("Pre"));
        QVERIFY(!state.pendingEscape.isEmpty());
        const auto part2 =
            AppAnsi::processChunk(QStringLiteral("150;200mPost\x1b[0m"), AppAnsi::Mode::Color, true, &state);
        QCOMPARE(part2.cleanText, QStringLiteral("Post"));
        QVERIFY(state.pendingEscape.isEmpty());
        QCOMPARE(part2.spans.size(), 1);
        QCOMPARE(part2.spans.at(0).style.foreground, QColor(100, 150, 200));
        QVERIFY(state.currentStyle.isPlain());

        // Strip mode removes SGR spans, keeps \r/\n/\b, converts other controls to '.', maps EL markers.
        const QString stripInput = QStringLiteral("\x1b[31mA\x01\r\b\x1b[K\x1b[2K\n");
        const auto stripped = AppAnsi::processChunk(stripInput, AppAnsi::Mode::Strip, true);
        QVERIFY(stripped.spans.isEmpty());
        QCOMPARE(stripped.cleanText,
                 QStringLiteral("A.\r\b") + QChar(u'\uE000') + QChar(u'\uE002') + QLatin1Char('\n'));
        QCOMPARE(AppAnsi::stripAnsi(QStringLiteral("\x1b[1;32mOK\x1b[0m\x1b]0;T\x07!")), QStringLiteral("OK!"));

        // RawSymbols mode flushes pending escape and renders control pictures.
        AppAnsi::StreamState rawState;
        rawState.pendingEscape = QStringLiteral("\x1b[");
        const auto rawChunk =
            AppAnsi::processChunk(QString::fromLatin1("31m\0\r\t\n", 7), AppAnsi::Mode::RawSymbols, true, &rawState);
        QVERIFY(rawState.pendingEscape.isEmpty());
        QCOMPARE(rawChunk.cleanText, QStringLiteral("\u241B[31m\u2400\u240D\t\n"));
        QCOMPARE(AppAnsi::toVisibleControlText(QStringLiteral("A\nB"), false), QStringLiteral("A\u240AB"));
    }

    void ansiLineOverwriteHandlesCarriageReturnBackspaceAndErase()
    {
        AppAnsi::Style red;
        red.foreground = QColor(200, 0, 0);
        AppAnsi::Style green;
        green.foreground = QColor(0, 180, 0);

        const auto overwritten = AppAnsi::applyLineOverwrite(QStringLiteral("Progress:  10%"), {{0, 14, red}},
                                                             QStringLiteral("\rProgress: 100%"), {{1, 14, green}});
        QCOMPARE(overwritten.cleanText, QStringLiteral("Progress: 100%"));
        QCOMPARE(overwritten.spans.size(), 1);
        QCOMPARE(overwritten.spans.at(0).start, 0);
        QCOMPARE(overwritten.spans.at(0).length, 14);
        QCOMPARE(overwritten.spans.at(0).style, green);

        // Partial overwrite preserves untouched tail and its style; EL truncates to cursor.
        const auto partial = AppAnsi::applyLineOverwrite(QStringLiteral("abcdef"), {{0, 6, red}},
                                                         QStringLiteral("\rXY"), {{1, 2, green}});
        QCOMPARE(partial.cleanText, QStringLiteral("XYcdef"));
        QCOMPARE(partial.spans.size(), 2);
        QCOMPARE(partial.spans.at(0).style, green);
        QCOMPARE(partial.spans.at(1).style, red);

        const auto erasedEol = AppAnsi::applyLineOverwrite(QStringLiteral("Long text"), {},
                                                           QStringLiteral("\rDone") + QChar(u'\uE000'), {});
        QCOMPARE(erasedEol.cleanText, QStringLiteral("Done"));

        const auto backspaced = AppAnsi::applyLineOverwrite(QStringLiteral("ABC"), {}, QStringLiteral("\bD"), {});
        QCOMPARE(backspaced.cleanText, QStringLiteral("ABD"));

        const auto erasedAll = AppAnsi::applyLineOverwrite(QStringLiteral("Old"), {},
                                                           QString(QChar(u'\uE002')) + QStringLiteral("New"), {});
        QCOMPARE(erasedAll.cleanText, QStringLiteral("New"));
    }

    void asyncFileWriterBatchesAndFlushesSynchronously()
    {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString path = tempDir.filePath(QStringLiteral("capture.bin"));

        AsyncFileWriter writer;
        QString error;
        QVERIFY2(writer.open(path, QIODevice::WriteOnly | QIODevice::Truncate, &error), qPrintable(error));
        QVERIFY(writer.isOpen());
        QCOMPARE(writer.fileName(), path);

        const QByteArray smallChunk("hello-async-writer\n");
        const QByteArray largeChunk(70 * 1024, 'Z');
        const QByteArray finalChunk("tail-bytes");
        writer.append(smallChunk);
        writer.append(largeChunk);
        QCOMPARE(writer.totalBytesQueued(), qint64(smallChunk.size() + largeChunk.size()));
        QVERIFY(writer.flush(5000));
        QCOMPARE(writer.totalBytesWritten(), writer.totalBytesQueued());

        writer.append(finalChunk);
        writer.flushAndClose();
        QVERIFY(!writer.isOpen());
        QCOMPARE(writer.totalBytesWritten(), qint64(smallChunk.size() + largeChunk.size() + finalChunk.size()));

        QFile verifyFile(path);
        QVERIFY(verifyFile.open(QIODevice::ReadOnly));
        QCOMPARE(verifyFile.readAll(), smallChunk + largeChunk + finalChunk);

        // Opening inside a non-existent directory fails synchronously and reports an error.
        QString openError;
        QVERIFY(!writer.open(tempDir.filePath(QStringLiteral("missing_dir/out.bin")),
                             QIODevice::WriteOnly | QIODevice::Truncate, &openError));
        QVERIFY(!openError.isEmpty());
        QVERIFY(!writer.isOpen());
    }

    void textProtocolTemplateParsesFramesChecksumsAndStreams()
    {
        QCOMPARE(AppProtocol::frameFormatKey(AppProtocol::FrameFormat::Binary), QStringLiteral("binary"));
        QCOMPARE(AppProtocol::frameFormatKey(AppProtocol::FrameFormat::Text), QStringLiteral("text"));
        QCOMPARE(AppProtocol::frameFormatFromKey(QStringLiteral("TEXT")), AppProtocol::FrameFormat::Text);
        QCOMPARE(AppProtocol::frameFormatFromKey(QStringLiteral("other")), AppProtocol::FrameFormat::Binary);

        const AppProtocol::ProtocolTemplate textTpl = AppProtocol::defaultTextTemplate();
        QCOMPARE(textTpl.format, AppProtocol::FrameFormat::Text);
        QVERIFY(AppProtocol::payloadConfigurationError(textTpl).isEmpty());

        const QByteArray sample = AppProtocol::exampleFrame(textTpl);
        QVERIFY(sample.startsWith("$MOTOR,"));
        QVERIFY(sample.endsWith('\n'));
        const auto parsed = AppProtocol::parseFrame(sample, textTpl);
        QVERIFY2(parsed.ok && parsed.checksumChecked && parsed.checksumValid, qPrintable(parsed.errorMessage));
        QCOMPARE(AppProtocol::extractTextAddress(sample, textTpl), QStringLiteral("01"));
        const auto extracted = AppProtocol::extractTextFieldSamples(textTpl, parsed.payload);
        QCOMPARE(extracted.size(), 3);
        QCOMPARE(extracted.at(0).name, QStringLiteral("Speed"));
        QCOMPARE(extracted.at(1).name, QStringLiteral("Current"));
        QCOMPARE(extracted.at(2).name, QStringLiteral("Temp"));

        // Verify NMEA XOR starts after '$' when prefix begins with '$', and from index 0 otherwise.
        QByteArray crlfSample = sample;
        crlfSample.chop(1);
        crlfSample.append("\r\n");
        const auto parsedCrlf = AppProtocol::parseFrame(crlfSample, textTpl);
        QVERIFY2(parsedCrlf.ok && parsedCrlf.checksumValid, qPrintable(parsedCrlf.errorMessage));

        QByteArray tampered = sample;
        tampered[8] = tampered[8] == '1' ? '2' : '1';
        const auto badCrc = AppProtocol::parseFrame(tampered, textTpl);
        QVERIFY(badCrc.ok && badCrc.checksumChecked && !badCrc.checksumValid);

        AppProtocol::ProtocolTemplate nonDollar = textTpl;
        nonDollar.textPrefix = QStringLiteral("DATA,");
        nonDollar.textTerminator = QStringLiteral(";");
        nonDollar.textFields[0].scale = 0.5;
        nonDollar.textFields[0].add = 2.0;
        const QByteArray semiFrame = AppProtocol::exampleFrame(nonDollar);
        QVERIFY(semiFrame.endsWith(';'));
        const auto parsedSemi = AppProtocol::parseFrame(semiFrame, nonDollar);
        QVERIFY2(parsedSemi.ok && parsedSemi.checksumValid, qPrintable(parsedSemi.errorMessage));
        const auto scaledSamples = AppProtocol::extractTextFieldSamples(nonDollar, parsedSemi.payload);
        QCOMPARE(scaledSamples.at(0).value, 10.0 * 0.5 + 2.0);

        // Escaped terminator tokens ("\\r\\n", "\\r", "\\n").
        AppProtocol::ProtocolTemplate escapedCrLf = textTpl;
        escapedCrLf.textTerminator = QStringLiteral("\\r\\n");
        escapedCrLf.textChecksumMode = QStringLiteral("none");
        QVERIFY(AppProtocol::parseFrame(QByteArrayLiteral("$MOTOR,02,100,1.5,30\r\n"), escapedCrLf).ok);
        QVERIFY(!AppProtocol::parseFrame(QByteArrayLiteral("$MOTOR,02,100,1.5,30\n"), escapedCrLf).ok);

        // Stream reassembly across split chunks and recovery after a corrupted frame.
        QByteArray streamBuffer;
        const QByteArray streamData = QByteArrayLiteral("junk") + tampered + sample + crlfSample;
        QList<AppProtocol::DecodedFrame> decoded;
        for (qsizetype pos = 0; pos < streamData.size(); pos += 5) {
            decoded.append(AppProtocol::takeFrames(streamBuffer, streamData.mid(pos, 5), textTpl, true));
        }
        QCOMPARE(decoded.size(), 2);
        QCOMPARE(decoded.at(0).bytes, sample);
        QCOMPARE(decoded.at(1).bytes, crlfSample);
        QVERIFY(streamBuffer.isEmpty());

        // JSON round-trip for Text template and strict backward compatibility for Binary templates.
        const QJsonObject textJson = AppProtocol::toJson(textTpl);
        QCOMPARE(textJson.value(QStringLiteral("format")).toString(), QStringLiteral("text"));
        QVERIFY(AppProtocol::fromJson(textJson) == textTpl);

        const QJsonObject binaryJson = AppProtocol::toJson(AppProtocol::defaultTemplate());
        QVERIFY(!binaryJson.contains(QStringLiteral("format")));
        QVERIFY(!binaryJson.contains(QStringLiteral("textPrefix")));
        QVERIFY(AppProtocol::fromJson(binaryJson) == AppProtocol::defaultTemplate());
    }
};

QTEST_GUILESS_MAIN(FrameCodecsTest)
#include "tst_frame_codecs.moc"
