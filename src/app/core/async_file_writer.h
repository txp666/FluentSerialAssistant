#pragma once

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QIODevice>
#include <QtCore/QMutex>
#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QWaitCondition>

class QThread;

class AsyncFileWriter : public QObject
{
    Q_OBJECT

  public:
    explicit AsyncFileWriter(QObject *parent = nullptr);
    ~AsyncFileWriter() override;

    bool open(const QString &filePath, QIODevice::OpenMode mode = QIODevice::WriteOnly | QIODevice::Truncate,
              QString *error = nullptr);
    bool isOpen() const;
    QString fileName() const;
    qint64 totalBytesQueued() const;
    qint64 totalBytesWritten() const;

    void append(const QByteArray &data);
    bool flush(int timeoutMs = 5000);
    void flushAndClose();

  signals:
    void writeFailed(const QString &errorMessage);

  private:
    class WorkerThread;

    void runWorker();

    mutable QMutex m_mutex;
    QWaitCondition m_workerCond;
    QWaitCondition m_flushCond;
    QFile m_file;
    QString m_fileName;
    QByteArray m_queue;
    qint64 m_totalQueued = 0;
    qint64 m_totalWritten = 0;
    bool m_open = false;
    bool m_failed = false;
    bool m_closeRequested = false;
    quint64 m_flushGeneration = 0;
    quint64 m_completedFlushGeneration = 0;
    QThread *m_thread = nullptr;
};
