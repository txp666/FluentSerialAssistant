#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QList>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QString>

#include <array>

class SerialController;

struct VirtualSerialFaultConfig
{
    int fragmentMaxBytes = 0;     // >0: split each write into chunks of at most N bytes
    int delayMs = 0;              // >0: delay chunk delivery by delayMs via QTimer::singleShot
    bool coalesceWrites = false;  // when delayMs > 0, coalesce queued writes within the delay window
    int corruptEveryNthChunk = 0; // >0: flip bit 0 (^= 0x01) on the last byte of every N-th delivered chunk
};

// An application-local null-modem pair. All operations run on the UI thread,
// like the SerialController instances that own its endpoints.
class VirtualSerialPair : public QObject
{
    Q_OBJECT

  public:
    static VirtualSerialPair *instance();
    static QString portAName();
    static QString portBName();
    static bool isVirtualPort(const QString &portName);

    bool isEnabled() const;
    void setEnabled(bool enabled);

    void setFaultConfig(const VirtualSerialFaultConfig &config);
    VirtualSerialFaultConfig faultConfig() const;
    void resetFaultConfig();

  signals:
    // On disable, isEnabled() is already false when controllers emit closed();
    // enabledChanged(false) follows after both endpoints have been closed.
    void enabledChanged(bool enabled);

  private:
    friend class SerialController;

    struct Endpoint
    {
        QPointer<SerialController> owner;
        QByteArray pending;
        QList<QByteArray> pendingChunks;
        qsizetype pendingChunkBytes = 0;
        quint64 generation = 0;
        quint64 deliveredChunks = 0;
        bool deliveryScheduled = false;
    };

    VirtualSerialPair();
    bool hasActiveFaults() const;
    bool acquire(const QString &portName, SerialController *controller, QString *error);
    void release(SerialController *controller);
    bool write(SerialController *controller, const QByteArray &data, QString *error);
    void scheduleFaultDelivery(int receiverIndex);
    void deliverNextFaultChunk(int receiverIndex, quint64 generation);
    void clearPending();

    bool m_enabled = false;
    VirtualSerialFaultConfig m_faultConfig;
    std::array<Endpoint, 2> m_endpoints;
};
