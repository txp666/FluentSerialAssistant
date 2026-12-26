#include "app/core/app_settings.h"
#include "app/serial/serial_controller.h"
#include "app/serial/virtual_serial_pair.h"

#include <QtCore/QScopeGuard>
#include <QtTest/QSignalSpy>
#include <QtTest/QTest>

#include <memory>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
#endif

class VirtualSerialPairTest : public QObject
{
    Q_OBJECT

  private:
    static SerialPortConfig config(const QString &name)
    {
        SerialPortConfig result;
        result.portName = name;
        return result;
    }

    static QByteArray received(const QSignalSpy &spy)
    {
        QByteArray result;
        for (const QList<QVariant> &arguments : spy) {
            result.append(arguments.at(0).toByteArray());
        }
        return result;
    }

    static QStringList virtualPorts()
    {
        QStringList names;
        for (const SerialPortDescriptor &port : SerialController::availablePorts()) {
            if (VirtualSerialPair::isVirtualPort(port.portName)) {
                names.append(port.portName);
            }
        }
        return names;
    }

  private slots:
    void initTestCase()
    {
        AppSettings settings;
        settings.clear();
        settings.sync();
        QVERIFY(!VirtualSerialPair::instance()->isEnabled());
    }

    void init() { VirtualSerialPair::instance()->setEnabled(false); }

    void cleanup()
    {
        VirtualSerialPair::instance()->setEnabled(false);
        QCoreApplication::processEvents();
    }

    void defaultsDisabledAndPersistsToggle()
    {
        auto *pair = VirtualSerialPair::instance();
        QVERIFY(virtualPorts().isEmpty());
        QVERIFY(!VirtualSerialPair::isVirtualPort(QStringLiteral("COM1")));
        SerialController controller;
        QSignalSpy errors(&controller, &SerialController::errorOccurred);
        QVERIFY(!controller.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(!controller.isOpen());
        QVERIFY(!controller.errorString().isEmpty());
        QCOMPARE(errors.size(), 1);

        QSignalSpy toggles(pair, &VirtualSerialPair::enabledChanged);
        pair->setEnabled(true);
        pair->setEnabled(true);
        QCOMPARE(toggles.size(), 1);
        QCOMPARE(virtualPorts(), (QStringList{VirtualSerialPair::portAName(), VirtualSerialPair::portBName()}));
        AppSettings settings;
        QCOMPARE(settings.value(QStringLiteral("serial/virtualPairEnabled")).toBool(), true);
        pair->setEnabled(false);
        settings.sync();
        QCOMPARE(settings.value(QStringLiteral("serial/virtualPairEnabled")).toBool(), false);
        QCOMPARE(toggles.size(), 2);
        QVERIFY(virtualPorts().isEmpty());
    }

    void bidirectionalBinaryTrafficIsAsynchronousAndOrdered()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController a;
        SerialController b;
        QSignalSpy openedA(&a, &SerialController::opened);
        QSignalSpy rxA(&a, &SerialController::dataReceived);
        QSignalSpy rxB(&b, &SerialController::dataReceived);
        QSignalSpy txA(&a, &SerialController::writeQueued);
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        SerialPortConfig bConfig = config(VirtualSerialPair::portBName());
        bConfig.baudRate = 9600;
        bConfig.parity = QSerialPort::OddParity;
        QVERIFY(b.openPort(bConfig));
        QCOMPARE(openedA.size(), 1);
        QCOMPARE(openedA.at(0).at(0).toString(), VirtualSerialPair::portAName());
        QVERIFY(a.isOpen());
        QCOMPARE(a.portName(), VirtualSerialPair::portAName());
        QVERIFY(a.errorString().isEmpty());
        QVERIFY(a.setRequestToSend(true));
        QVERIFY(a.setDataTerminalReady(false));

        const QByteArray first = QByteArray::fromHex("0001027f80ff");
        const QByteArray second = QByteArray::fromHex("ff00aabbcc0d0a");
        QVERIFY(a.writeData(first));
        QVERIFY(a.writeData(second));
        QVERIFY(b.writeData(second));
        QVERIFY(b.writeData(first));
        QVERIFY(rxA.isEmpty());
        QVERIFY(rxB.isEmpty());
        QTRY_COMPARE(received(rxA), second + first);
        QTRY_COMPARE(received(rxB), first + second);
        QCOMPARE(rxA.size(), 1);
        QCOMPARE(rxB.size(), 1);
        QCOMPARE(txA.size(), 2);
        QCOMPARE(txA.at(0).at(0).toLongLong(), first.size());
        QCOMPARE(txA.at(1).at(0).toLongLong(), second.size());

        a.closePort();
        QVERIFY(!a.isOpen());
        QCOMPARE(a.portName(), VirtualSerialPair::portAName());
        QVERIFY(!a.setRequestToSend(false));
        QVERIFY(!a.setDataTerminalReady(true));
        QString error;
        QVERIFY(!a.writeData(first, &error));
        QVERIFY(!error.isEmpty());
    }

    void occupiedEndpointRejectsSecondSession()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController a;
        SerialController b;
        SerialController duplicate;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy errors(&duplicate, &SerialController::errorOccurred);
        QVERIFY(!duplicate.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(!duplicate.isOpen());
        QVERIFY(duplicate.errorString().contains(VirtualSerialPair::portAName()));
        QCOMPARE(errors.size(), 1);
        QVERIFY(!duplicate.openPort(config(VirtualSerialPair::portBName())));
        QVERIFY(a.isOpen());
        QVERIFY(b.isOpen());
        a.closePort();
        QVERIFY(duplicate.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(duplicate.errorString().isEmpty());
    }

    void disconnectedPeerDropsBytes()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController a;
        SerialController b;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(a.writeData(QByteArrayLiteral("before connection")));
        QSignalSpy rxB(&b, &SerialController::dataReceived);
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QCoreApplication::processEvents();
        QVERIFY(rxB.isEmpty());
        QVERIFY(a.writeData(QByteArrayLiteral("connected")));
        QTRY_COMPARE(received(rxB), QByteArrayLiteral("connected"));
        b.closePort();
        QVERIFY(a.writeData(QByteArrayLiteral("after disconnect")));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QCoreApplication::processEvents();
        QCOMPARE(received(rxB), QByteArrayLiteral("connected"));
    }

    void closeAndReopenDiscardsPending_data()
    {
        QTest::addColumn<bool>("closeSender");
        QTest::newRow("sender") << true;
        QTest::newRow("receiver") << false;
    }

    void closeAndReopenDiscardsPending()
    {
        QFETCH(bool, closeSender);
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController a;
        SerialController b;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy rxA(&a, &SerialController::dataReceived);
        QSignalSpy rxB(&b, &SerialController::dataReceived);
        for (int count = 0; count < 20; ++count) {
            QVERIFY(a.writeData(QByteArrayLiteral("old A")));
            QVERIFY(b.writeData(QByteArrayLiteral("old B")));
            SerialController &reopened = closeSender ? a : b;
            reopened.closePort();
            QVERIFY(reopened.openPort(
                config(closeSender ? VirtualSerialPair::portAName() : VirtualSerialPair::portBName())));
        }
        QVERIFY(a.writeData(QByteArrayLiteral("new A")));
        QVERIFY(b.writeData(QByteArrayLiteral("new B")));
        QTRY_COMPARE(received(rxB), QByteArrayLiteral("new A"));
        QTRY_COMPARE(received(rxA), QByteArrayLiteral("new B"));
        QCOMPARE(rxA.size(), 1);
        QCOMPARE(rxB.size(), 1);
    }

    void disablingClosesEndpointsBeforeNotifyingAndDropsPending()
    {
        auto *pair = VirtualSerialPair::instance();
        pair->setEnabled(true);
        SerialController a;
        SerialController b;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy rxA(&a, &SerialController::dataReceived);
        QSignalSpy rxB(&b, &SerialController::dataReceived);
        QStringList events;
        bool disabledWhenClosing = true;
        connect(&a, &SerialController::closed, &a, [&]() {
            disabledWhenClosing = disabledWhenClosing && !pair->isEnabled();
            events.append(QStringLiteral("closed-a"));
        });
        connect(&b, &SerialController::closed, &b, [&]() {
            disabledWhenClosing = disabledWhenClosing && !pair->isEnabled();
            events.append(QStringLiteral("closed-b"));
        });
        connect(pair, &VirtualSerialPair::enabledChanged, &a,
                [&](bool enabled) { events.append(enabled ? QStringLiteral("enabled") : QStringLiteral("disabled")); });
        QVERIFY(a.writeData(QByteArrayLiteral("old A")));
        QVERIFY(b.writeData(QByteArrayLiteral("old B")));
        pair->setEnabled(false);
        QVERIFY(disabledWhenClosing);
        QCOMPARE(events,
                 (QStringList{QStringLiteral("closed-a"), QStringLiteral("closed-b"), QStringLiteral("disabled")}));
        QVERIFY(!a.isOpen());
        QVERIFY(!b.isOpen());
        QVERIFY(!a.openPort(config(VirtualSerialPair::portAName())));
        pair->setEnabled(true);
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QCoreApplication::processEvents();
        QVERIFY(rxA.isEmpty());
        QVERIFY(rxB.isEmpty());
        QVERIFY(a.writeData(QByteArrayLiteral("new")));
        QTRY_COMPARE(received(rxB), QByteArrayLiteral("new"));
    }

    void destroyingSessionReleasesEndpointAndPendingTraffic()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        auto a = std::make_unique<SerialController>();
        auto b = std::make_unique<SerialController>();
        QVERIFY(a->openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b->openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy rxA(a.get(), &SerialController::dataReceived);
        QVERIFY(a->writeData(QByteArrayLiteral("old A")));
        QVERIFY(b->writeData(QByteArrayLiteral("old B")));
        b.reset();
        b = std::make_unique<SerialController>();
        QVERIFY(b->openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy rxB(b.get(), &SerialController::dataReceived);
        QCoreApplication::processEvents();
        QVERIFY(rxA.isEmpty());
        QVERIFY(rxB.isEmpty());
        QVERIFY(b->writeData(QByteArrayLiteral("new B")));
        QTRY_COMPARE(received(rxA), QByteArrayLiteral("new B"));
        a.reset();
        a = std::make_unique<SerialController>();
        QVERIFY(a->openPort(config(VirtualSerialPair::portAName())));
    }

    void bufferLimitRejectsWholeWriteAndRecoversAfterDelivery()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController a;
        SerialController b;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy rxB(&b, &SerialController::dataReceived);
        QSignalSpy errors(&a, &SerialController::errorOccurred);
        const QByteArray prefix(1024 * 1024 - 4, 'x');
        QVERIFY(a.writeData(prefix));
        QString error;
        QVERIFY(!a.writeData(QByteArrayLiteral("12345"), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(a.errorString(), error);
        QCOMPARE(errors.size(), 1);
        QVERIFY(a.isOpen());
        QVERIFY(b.isOpen());
        QVERIFY(a.writeData(QByteArrayLiteral("tail")));
        QVERIFY(a.writeData(QByteArray()));
        QVERIFY(!a.writeData(QByteArrayLiteral("!")));
        QVERIFY(rxB.isEmpty());
        QTRY_COMPARE(received(rxB), prefix + QByteArrayLiteral("tail"));
        QCOMPARE(rxB.size(), 1);
        rxB.clear();
        QVERIFY(a.writeData(QByteArrayLiteral("recovered")));
        QVERIFY(a.errorString().isEmpty());
        QTRY_COMPARE(received(rxB), QByteArrayLiteral("recovered"));
    }

    void immediateRepliesDoNotRecurse()
    {
        VirtualSerialPair::instance()->setEnabled(true);
        SerialController a;
        SerialController b;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        int depth = 0;
        int maximumDepth = 0;
        int replies = 0;
        connect(&b, &SerialController::dataReceived, &b, [&](const QByteArray &data) {
            ++depth;
            maximumDepth = qMax(maximumDepth, depth);
            b.writeData(data);
            --depth;
        });
        connect(&a, &SerialController::dataReceived, &a, [&](const QByteArray &data) {
            ++depth;
            maximumDepth = qMax(maximumDepth, depth);
            if (++replies < 10) {
                a.writeData(data);
            }
            --depth;
        });
        QVERIFY(a.writeData(QByteArrayLiteral("ping")));
        QCOMPARE(replies, 0);
        QTRY_COMPARE(replies, 10);
        QCOMPARE(maximumDepth, 1);
    }

    void hardwareFlowControlOpensWithoutRtsErrors()
    {
#ifdef Q_OS_UNIX
        const int terminal = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
        QVERIFY(terminal >= 0);
        const auto closeTerminal = qScopeGuard([terminal]() { ::close(terminal); });
        QCOMPARE(grantpt(terminal), 0);
        QCOMPARE(unlockpt(terminal), 0);
        const char *portName = ptsname(terminal);
        QVERIFY(portName);

        // Qt rejects RTS changes under hardware flow control without touching the device.
        QSerialPort probe(QString::fromLocal8Bit(portName));
        probe.setFlowControl(QSerialPort::HardwareControl);
        QVERIFY2(probe.open(QIODevice::ReadWrite), qPrintable(probe.errorString()));
        QVERIFY(!probe.setRequestToSend(false));
        QCOMPARE(probe.error(), QSerialPort::UnsupportedOperationError);
        const QString rtsError = probe.errorString();
        probe.close();

        SerialController port;
        QStringList errors;
        connect(&port, &SerialController::errorOccurred, &port,
                [&errors](const QString &message) { errors.append(message); });
        SerialPortConfig hardware = config(QString::fromLocal8Bit(portName));
        hardware.flowControl = QSerialPort::HardwareControl;
        QVERIFY2(port.openPort(hardware), qPrintable(port.errorString()));
        // The driver owns RTS, so opening must not try to set it. Pseudo-terminals
        // also reject modem-line ioctls such as DTR, which are not checked here.
        QVERIFY2(!errors.contains(rtsError), qPrintable(errors.join(QStringLiteral("; "))));
        port.closePort();
#else
        QSKIP("Pseudo-terminal serial integration is available on Unix platforms");
#endif
    }

    void physicalPortRemainsConnectedAcrossVirtualPairToggle()
    {
#ifdef Q_OS_UNIX
        struct PseudoTerminal
        {
            int descriptor = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
            ~PseudoTerminal()
            {
                if (descriptor >= 0) {
                    ::close(descriptor);
                }
            }
        } terminal;
        QVERIFY(terminal.descriptor >= 0);
        QCOMPARE(grantpt(terminal.descriptor), 0);
        QCOMPARE(unlockpt(terminal.descriptor), 0);
        const char *portName = ptsname(terminal.descriptor);
        QVERIFY(portName);

        SerialController physical;
        QVERIFY2(physical.openPort(config(QString::fromLocal8Bit(portName))), qPrintable(physical.errorString()));
        const QString physicalPortName = physical.portName();
        QSignalSpy closed(&physical, &SerialController::closed);
        QSignalSpy incoming(&physical, &SerialController::dataReceived);
        SerialController a;
        SerialController b;
        auto *pair = VirtualSerialPair::instance();
        for (int stage = 0; stage < 3; ++stage) {
            if (stage == 1) {
                pair->setEnabled(true);
                QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
                QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
                QVERIFY(a.writeData(QByteArrayLiteral("virtual only")));
            } else if (stage == 2) {
                pair->setEnabled(false);
                QVERIFY(!a.isOpen());
                QVERIFY(!b.isOpen());
            }
            QVERIFY(physical.isOpen());
            QCOMPARE(physical.portName(), physicalPortName);
            QVERIFY(closed.isEmpty());

            incoming.clear();
            const QByteArray toPhysical = QByteArray::fromHex("00ff807f") + QByteArray::number(stage);
            QCOMPARE(::write(terminal.descriptor, toPhysical.constData(), toPhysical.size()), toPhysical.size());
            QTRY_COMPARE(received(incoming), toPhysical);

            const QByteArray toTerminal = QByteArray::number(stage) + QByteArray::fromHex("ff000d0a");
            QVERIFY(physical.writeData(toTerminal));
            QByteArray terminalReceived;
            const auto readTerminal = [&]() {
                char buffer[256];
                const auto count = ::read(terminal.descriptor, buffer, sizeof(buffer));
                if (count > 0) {
                    terminalReceived.append(buffer, count);
                }
                return terminalReceived;
            };
            QTRY_COMPARE(readTerminal(), toTerminal);
            QVERIFY(physical.isOpen());
            QCOMPARE(physical.portName(), physicalPortName);
            QVERIFY(closed.isEmpty());
        }
#else
        QSKIP("Pseudo-terminal serial integration is available on Unix platforms");
#endif
    }

    void faultInjectionFragmentsCoalescesCorruptsAndResets()
    {
        auto *pair = VirtualSerialPair::instance();
        pair->setEnabled(true);
        SerialController a;
        SerialController b;
        QVERIFY(a.openPort(config(VirtualSerialPair::portAName())));
        QVERIFY(b.openPort(config(VirtualSerialPair::portBName())));
        QSignalSpy rxB(&b, &SerialController::dataReceived);

        // 1. Fragmentation
        VirtualSerialFaultConfig fragConfig;
        fragConfig.fragmentMaxBytes = 3;
        pair->setFaultConfig(fragConfig);
        QCOMPARE(pair->faultConfig().fragmentMaxBytes, 3);

        const QByteArray payload = QByteArrayLiteral("ABCDEFGHIJ"); // 10 bytes -> 3, 3, 3, 1
        QVERIFY(a.writeData(payload));
        QTRY_COMPARE(received(rxB), payload);
        QCOMPARE(rxB.size(), 4);
        for (const QList<QVariant> &chunkArgs : rxB) {
            QVERIFY(chunkArgs.at(0).toByteArray().size() <= 3);
        }

        // 2. Delayed coalescing vs separate delayed writes
        rxB.clear();
        VirtualSerialFaultConfig coalesceConfig;
        coalesceConfig.delayMs = 40;
        coalesceConfig.coalesceWrites = true;
        pair->setFaultConfig(coalesceConfig);
        QVERIFY(a.writeData(QByteArrayLiteral("PART1-")));
        QTest::qWait(10);
        QVERIFY(a.writeData(QByteArrayLiteral("PART2")));
        QTRY_COMPARE_WITH_TIMEOUT(received(rxB), QByteArrayLiteral("PART1-PART2"), 1000);
        QCOMPARE(rxB.size(), 1);

        rxB.clear();
        coalesceConfig.coalesceWrites = false;
        pair->setFaultConfig(coalesceConfig);
        QVERIFY(a.writeData(QByteArrayLiteral("ONE")));
        QTest::qWait(10);
        QVERIFY(a.writeData(QByteArrayLiteral("TWO")));
        QTRY_COMPARE_WITH_TIMEOUT(received(rxB), QByteArrayLiteral("ONETWO"), 1000);
        QCOMPARE(rxB.size(), 2);

        // 3. Deterministic bit-flip on every N-th delivered chunk
        rxB.clear();
        VirtualSerialFaultConfig corruptConfig;
        corruptConfig.fragmentMaxBytes = 4;
        corruptConfig.corruptEveryNthChunk = 2;
        pair->setFaultConfig(corruptConfig);
        const QByteArray raw = QByteArray::fromHex("101112132021222430313233"); // 3 chunks of 4 bytes
        QVERIFY(a.writeData(raw));
        QTRY_COMPARE(rxB.size(), 3);
        QCOMPARE(rxB.at(0).at(0).toByteArray(), QByteArray::fromHex("10111213")); // chunk 1 untouched
        QCOMPARE(rxB.at(1).at(0).toByteArray(),
                 QByteArray::fromHex("20212225")); // chunk 2 last byte 0x24 ^ 0x01 = 0x25
        QCOMPARE(rxB.at(2).at(0).toByteArray(), QByteArray::fromHex("30313233")); // chunk 3 untouched

        // 4. resetFaultConfig restores clean fast path and resets counters
        rxB.clear();
        pair->resetFaultConfig();
        QCOMPARE(pair->faultConfig().fragmentMaxBytes, 0);
        QCOMPARE(pair->faultConfig().delayMs, 0);
        QCOMPARE(pair->faultConfig().coalesceWrites, false);
        QCOMPARE(pair->faultConfig().corruptEveryNthChunk, 0);
        QVERIFY(a.writeData(QByteArrayLiteral("CLEAN1")));
        QVERIFY(a.writeData(QByteArrayLiteral("CLEAN2")));
        QTRY_COMPARE(received(rxB), QByteArrayLiteral("CLEAN1CLEAN2"));
        QCOMPARE(rxB.size(), 1);

        // 5. setEnabled(false) also resets fault config
        pair->setFaultConfig(corruptConfig);
        QCOMPARE(pair->faultConfig().corruptEveryNthChunk, 2);
        pair->setEnabled(false);
        QCOMPARE(pair->faultConfig().fragmentMaxBytes, 0);
        QCOMPARE(pair->faultConfig().delayMs, 0);
        QCOMPARE(pair->faultConfig().coalesceWrites, false);
        QCOMPARE(pair->faultConfig().corruptEveryNthChunk, 0);
    }
};

QTEST_GUILESS_MAIN(VirtualSerialPairTest)

#include "tst_virtual_serial_pair.moc"
