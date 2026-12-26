#include "app/serial/virtual_serial_pair.h"

#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/serial/serial_controller.h"

#include <QtCore/QTimer>

#include <utility>

namespace {

constexpr qsizetype kMaximumPendingBytes = 1024 * 1024;

} // namespace

VirtualSerialPair::VirtualSerialPair()
{
    AppSettings settings;
    m_enabled = settings.value(QStringLiteral("serial/virtualPairEnabled"), false).toBool();
}

VirtualSerialPair *VirtualSerialPair::instance()
{
    static VirtualSerialPair pair;
    return &pair;
}

QString VirtualSerialPair::portAName() { return QStringLiteral("VIRTUAL-A"); }

QString VirtualSerialPair::portBName() { return QStringLiteral("VIRTUAL-B"); }

bool VirtualSerialPair::isVirtualPort(const QString &portName)
{
    return portName == portAName() || portName == portBName();
}

bool VirtualSerialPair::isEnabled() const { return m_enabled; }

void VirtualSerialPair::setFaultConfig(const VirtualSerialFaultConfig &config)
{
    m_faultConfig.fragmentMaxBytes = qMax(0, config.fragmentMaxBytes);
    m_faultConfig.delayMs = qMax(0, config.delayMs);
    m_faultConfig.coalesceWrites = config.coalesceWrites;
    m_faultConfig.corruptEveryNthChunk = qMax(0, config.corruptEveryNthChunk);
    for (Endpoint &endpoint : m_endpoints) {
        endpoint.deliveredChunks = 0;
    }
}

VirtualSerialFaultConfig VirtualSerialPair::faultConfig() const { return m_faultConfig; }

void VirtualSerialPair::resetFaultConfig()
{
    m_faultConfig = {};
    for (Endpoint &endpoint : m_endpoints) {
        endpoint.deliveredChunks = 0;
    }
}

bool VirtualSerialPair::hasActiveFaults() const
{
    return m_faultConfig.fragmentMaxBytes > 0 || m_faultConfig.delayMs > 0 || m_faultConfig.coalesceWrites ||
           m_faultConfig.corruptEveryNthChunk > 0;
}

void VirtualSerialPair::setEnabled(bool enabled)
{
    if (!enabled) {
        resetFaultConfig();
    }
    if (m_enabled == enabled) {
        return;
    }
    m_enabled = enabled;
    AppSettings settings;
    settings.setValue(QStringLiteral("serial/virtualPairEnabled"), enabled);
    settings.sync();

    if (!enabled) {
        clearPending();
        const auto owners = std::array{m_endpoints[0].owner, m_endpoints[1].owner};
        for (const QPointer<SerialController> &owner : owners) {
            // A closed() handler may destroy another session or open a physical
            // port on it. Only close controllers still owning virtual endpoints.
            if (owner && (m_endpoints[0].owner == owner || m_endpoints[1].owner == owner)) {
                owner->closePort();
            }
        }
    }
    emit enabledChanged(enabled);
}

bool VirtualSerialPair::acquire(const QString &portName, SerialController *controller, QString *error)
{
    if (!m_enabled) {
        *error = AppI18n::text("虚拟串口对未开启，请先在设置中开启");
        return false;
    }
    Endpoint &endpoint = m_endpoints[portName == portAName() ? 0 : 1];
    if (endpoint.owner) {
        *error = AppI18n::text("虚拟串口 %1 已被其他会话占用").arg(portName);
        return false;
    }
    endpoint.owner = controller;
    return true;
}

void VirtualSerialPair::clearPending()
{
    for (Endpoint &endpoint : m_endpoints) {
        endpoint.pending.clear();
        endpoint.pendingChunks.clear();
        endpoint.pendingChunkBytes = 0;
        endpoint.deliveredChunks = 0;
        endpoint.deliveryScheduled = false;
        ++endpoint.generation;
    }
}

void VirtualSerialPair::release(SerialController *controller)
{
    for (Endpoint &endpoint : m_endpoints) {
        if (endpoint.owner == controller) {
            endpoint.owner.clear();
            // Also discard bytes queued by this sender at the other end. Neither
            // a reopened receiver nor a reopened sender inherits old traffic.
            clearPending();
            return;
        }
    }
}

void VirtualSerialPair::scheduleFaultDelivery(int receiverIndex)
{
    Endpoint &receiver = m_endpoints[receiverIndex];
    if (receiver.deliveryScheduled) {
        return;
    }
    receiver.deliveryScheduled = true;
    const quint64 generation = receiver.generation;
    const int delayMs = qMax(0, m_faultConfig.delayMs);
    QTimer::singleShot(delayMs, this,
                       [this, receiverIndex, generation]() { deliverNextFaultChunk(receiverIndex, generation); });
}

void VirtualSerialPair::deliverNextFaultChunk(int receiverIndex, quint64 generation)
{
    Endpoint &endpoint = m_endpoints[receiverIndex];
    if (endpoint.generation != generation) {
        return;
    }
    endpoint.deliveryScheduled = false;

    QByteArray chunk;
    if (!endpoint.pending.isEmpty()) {
        chunk = std::exchange(endpoint.pending, {});
    } else if (!endpoint.pendingChunks.isEmpty()) {
        chunk = endpoint.pendingChunks.takeFirst();
        endpoint.pendingChunkBytes = qMax<qsizetype>(0, endpoint.pendingChunkBytes - chunk.size());
    }

    if (!chunk.isEmpty() && m_faultConfig.corruptEveryNthChunk > 0) {
        ++endpoint.deliveredChunks;
        if (endpoint.deliveredChunks % static_cast<quint64>(m_faultConfig.corruptEveryNthChunk) == 0) {
            chunk[chunk.size() - 1] = static_cast<char>(static_cast<unsigned char>(chunk.at(chunk.size() - 1)) ^ 0x01u);
        }
    }

    if (m_enabled && endpoint.owner && !chunk.isEmpty()) {
        emit endpoint.owner->dataReceived(chunk);
    }

    if (endpoint.generation == generation && m_enabled && endpoint.owner && !endpoint.deliveryScheduled &&
        (!endpoint.pending.isEmpty() || !endpoint.pendingChunks.isEmpty())) {
        scheduleFaultDelivery(receiverIndex);
    }
}

bool VirtualSerialPair::write(SerialController *controller, const QByteArray &data, QString *error)
{
    int receiverIndex = -1;
    for (int index = 0; index < 2; ++index) {
        if (m_endpoints[index].owner == controller) {
            receiverIndex = 1 - index;
            break;
        }
    }
    if (!m_enabled || receiverIndex < 0) {
        *error = AppI18n::text("串口未连接");
        return false;
    }
    Endpoint &receiver = m_endpoints[receiverIndex];
    if (!receiver.owner || data.isEmpty()) {
        // A disconnected peer does not retain bytes for a future connection.
        return true;
    }
    const qsizetype queuedBytes = receiver.pending.size() + receiver.pendingChunkBytes;
    if (data.size() > kMaximumPendingBytes - queuedBytes) {
        *error = AppI18n::text("虚拟串口接收缓冲区已满，请降低发送速率");
        return false;
    }

    if (!hasActiveFaults() && receiver.pendingChunks.isEmpty()) {
        receiver.pending.append(data);
        if (!receiver.deliveryScheduled) {
            receiver.deliveryScheduled = true;
            const quint64 generation = receiver.generation;
            QTimer::singleShot(0, this, [this, receiverIndex, generation]() {
                Endpoint &endpoint = m_endpoints[receiverIndex];
                if (endpoint.generation != generation) {
                    return;
                }
                endpoint.deliveryScheduled = false;
                const QByteArray payload = std::exchange(endpoint.pending, {});
                if (m_enabled && endpoint.owner && !payload.isEmpty()) {
                    emit endpoint.owner->dataReceived(payload);
                }
                if (endpoint.generation == generation && m_enabled && endpoint.owner && !endpoint.deliveryScheduled &&
                    !endpoint.pendingChunks.isEmpty()) {
                    scheduleFaultDelivery(receiverIndex);
                }
            });
        }
        return true;
    }

    if (m_faultConfig.fragmentMaxBytes > 0) {
        const qsizetype maxChunk = m_faultConfig.fragmentMaxBytes;
        for (qsizetype offset = 0; offset < data.size(); offset += maxChunk) {
            const QByteArray piece = data.mid(offset, qMin(maxChunk, data.size() - offset));
            receiver.pendingChunks.append(piece);
            receiver.pendingChunkBytes += piece.size();
        }
    } else if (m_faultConfig.coalesceWrites && m_faultConfig.delayMs > 0 && !receiver.pendingChunks.isEmpty()) {
        receiver.pendingChunks.last().append(data);
        receiver.pendingChunkBytes += data.size();
    } else {
        receiver.pendingChunks.append(data);
        receiver.pendingChunkBytes += data.size();
    }

    scheduleFaultDelivery(receiverIndex);
    return true;
}
