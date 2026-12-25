#include "app/core/async_file_writer.h"

#include <QtCore/QDeadlineTimer>
#include <QtCore/QMetaObject>
#include <QtCore/QMutexLocker>
#include <QtCore/QThread>

namespace {

constexpr qsizetype BatchFlushThresholdBytes = 64 * 1024;
constexpr qint64 BatchWaitIntervalMs = 150;

} // namespace

class AsyncFileWriter::WorkerThread final : public QThread
{
  public:
    explicit WorkerThread(AsyncFileWriter *owner) : m_owner(owner) {}

  protected:
    void run() override { m_owner->runWorker(); }

  private:
    AsyncFileWriter *m_owner = nullptr;
};

AsyncFileWriter::AsyncFileWriter(QObject *parent) : QObject(parent) {}

AsyncFileWriter::~AsyncFileWriter() { flushAndClose(); }

bool AsyncFileWriter::open(const QString &filePath, QIODevice::OpenMode mode, QString *error)
{
    flushAndClose();

    m_file.setFileName(filePath);
    if (!m_file.open(mode)) {
        if (error) {
            *error = m_file.errorString();
        }
        QMutexLocker locker(&m_mutex);
        m_fileName.clear();
        m_open = false;
        m_failed = false;
        return false;
    }

    {
        QMutexLocker locker(&m_mutex);
        m_fileName = m_file.fileName();
        m_queue.clear();
        m_totalQueued = 0;
        m_totalWritten = 0;
        m_open = true;
        m_failed = false;
        m_closeRequested = false;
        m_flushGeneration = 0;
        m_completedFlushGeneration = 0;
    }

    m_thread = new WorkerThread(this);
    m_thread->start();
    return true;
}

bool AsyncFileWriter::isOpen() const
{
    QMutexLocker locker(&m_mutex);
    return m_open && !m_failed;
}

QString AsyncFileWriter::fileName() const
{
    QMutexLocker locker(&m_mutex);
    return m_fileName;
}

qint64 AsyncFileWriter::totalBytesQueued() const
{
    QMutexLocker locker(&m_mutex);
    return m_totalQueued;
}

qint64 AsyncFileWriter::totalBytesWritten() const
{
    QMutexLocker locker(&m_mutex);
    return m_totalWritten;
}

void AsyncFileWriter::append(const QByteArray &data)
{
    if (data.isEmpty()) {
        return;
    }
    QMutexLocker locker(&m_mutex);
    if (!m_open || m_failed || m_closeRequested) {
        return;
    }
    m_queue.append(data);
    m_totalQueued += data.size();
    if (m_queue.size() >= BatchFlushThresholdBytes) {
        m_workerCond.wakeOne();
    }
}

bool AsyncFileWriter::flush(int timeoutMs)
{
    QMutexLocker locker(&m_mutex);
    if (!m_open || m_failed) {
        return false;
    }
    const quint64 targetGeneration = ++m_flushGeneration;
    m_workerCond.wakeOne();

    const QDeadlineTimer deadline = timeoutMs < 0 ? QDeadlineTimer(QDeadlineTimer::Forever) : QDeadlineTimer(timeoutMs);
    while (m_completedFlushGeneration < targetGeneration && m_open && !m_failed) {
        if (!m_flushCond.wait(&m_mutex, deadline)) {
            if (m_completedFlushGeneration < targetGeneration && m_open && !m_failed) {
                return false;
            }
        }
    }
    return !m_failed && m_completedFlushGeneration >= targetGeneration;
}

void AsyncFileWriter::flushAndClose()
{
    {
        QMutexLocker locker(&m_mutex);
        m_closeRequested = true;
        m_workerCond.wakeAll();
    }

    if (m_thread) {
        m_thread->wait();
        delete m_thread;
        m_thread = nullptr;
    }

    QMutexLocker locker(&m_mutex);
    if (m_file.isOpen()) {
        m_file.close();
    }
    m_open = false;
    m_closeRequested = false;
    m_flushCond.wakeAll();
}

void AsyncFileWriter::runWorker()
{
    for (;;) {
        QByteArray batch;
        quint64 flushTarget = 0;
        bool closing = false;
        {
            QMutexLocker locker(&m_mutex);
            if (m_queue.size() < BatchFlushThresholdBytes && m_flushGeneration == m_completedFlushGeneration &&
                !m_closeRequested) {
                m_workerCond.wait(&m_mutex, QDeadlineTimer(BatchWaitIntervalMs));
            }
            if (!m_queue.isEmpty()) {
                batch.swap(m_queue);
            }
            flushTarget = m_flushGeneration;
            closing = m_closeRequested;
        }

        bool writeOk = true;
        QString errorMessage;
        if (!batch.isEmpty()) {
            qint64 offset = 0;
            while (offset < batch.size()) {
                const qint64 written = m_file.write(batch.constData() + offset, batch.size() - offset);
                if (written <= 0) {
                    writeOk = false;
                    errorMessage =
                        m_file.errorString().isEmpty() ? QStringLiteral("File write failed") : m_file.errorString();
                    break;
                }
                offset += written;
            }
            if (writeOk && !m_file.flush()) {
                writeOk = false;
                errorMessage =
                    m_file.errorString().isEmpty() ? QStringLiteral("File flush failed") : m_file.errorString();
            }
            if (writeOk) {
                QMutexLocker locker(&m_mutex);
                m_totalWritten += offset;
            }
        } else if (flushTarget > 0 || closing) {
            if (m_file.isOpen() && !m_file.flush()) {
                writeOk = false;
                errorMessage =
                    m_file.errorString().isEmpty() ? QStringLiteral("File flush failed") : m_file.errorString();
            }
        }

        if (!writeOk) {
            if (m_file.isOpen()) {
                m_file.close();
            }
            {
                QMutexLocker locker(&m_mutex);
                m_failed = true;
                m_open = false;
                m_queue.clear();
                if (flushTarget > m_completedFlushGeneration) {
                    m_completedFlushGeneration = flushTarget;
                }
                m_flushCond.wakeAll();
            }
            QMetaObject::invokeMethod(
                this, [this, errorMessage]() { emit writeFailed(errorMessage); }, Qt::QueuedConnection);
            return;
        }

        QMutexLocker locker(&m_mutex);
        if (flushTarget > m_completedFlushGeneration) {
            m_completedFlushGeneration = flushTarget;
            m_flushCond.wakeAll();
        }
        if (closing && m_queue.isEmpty()) {
            if (m_file.isOpen()) {
                m_file.close();
            }
            m_open = false;
            m_flushCond.wakeAll();
            return;
        }
    }
}
