#include "app/control/control_protocol.h"
#include "app/control/local_control_client.h"
#include "app/control/local_control_server.h"
#include "app/control/workbench_control_service.h"

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonObject>
#include <QtCore/QScopeGuard>
#include <QtCore/QTimer>
#include <QtNetwork/QLocalSocket>
#include <QtTest/QTest>

#include <atomic>
#include <thread>
#include <utility>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace {

class DeferredControlService : public AppControl::WorkbenchControlService
{
  public:
    explicit DeferredControlService(QObject *parent = nullptr) : AppControl::WorkbenchControlService(nullptr, parent) {}

    int deferredInvocations = 0;
    int deferredCompletions = 0;

    void handleRequest(const QJsonObject &request, ResponseCallback respond) override
    {
        if (request.value(QStringLiteral("action")).toString() == QStringLiteral("test.deferred")) {
            ++deferredInvocations;
            const QJsonValue id = request.value(QStringLiteral("id"));
            const int delayMs =
                request.value(QStringLiteral("params")).toObject().value(QStringLiteral("delayMs")).toInt(60);
            QTimer::singleShot(delayMs, this, [this, id, respond = std::move(respond)]() {
                ++deferredCompletions;
                QJsonObject result;
                result.insert(QStringLiteral("deferred"), true);
                respond(AppControl::successResponse(id, result));
            });
            return;
        }
        AppControl::WorkbenchControlService::handleRequest(request, std::move(respond));
    }
};

} // namespace

class ControlServiceTest : public QObject
{
    Q_OBJECT

  private slots:
    void serviceNameIsPrivateToTheUser()
    {
#ifdef Q_OS_UNIX
        const QString name = AppControl::localServerName();
        QVERIFY(!name.isEmpty());
        QVERIFY(QDir::isAbsolutePath(name));
        // A Unix socket path must fit in sockaddr_un (104 bytes on macOS).
        QVERIFY(name.toLocal8Bit().size() < 104);
        const QFileInfo directory(QFileInfo(name).absolutePath());
        QVERIFY(directory.isDir());
        QCOMPARE(directory.ownerId(), uint(::geteuid()));
        const auto shared = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup |
                            QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
        QVERIFY((directory.permissions() & shared) == 0);

        // The GUI, CLI and MCP server are different applications but must agree.
        const QString applicationName = QCoreApplication::applicationName();
        const auto restoreName =
            qScopeGuard([applicationName]() { QCoreApplication::setApplicationName(applicationName); });
        QCoreApplication::setApplicationName(QStringLiteral("fluentserial-cli"));
        QCOMPARE(AppControl::localServerName(), name);
#else
        // Pipe names are machine-wide: the name carries the user's SID, so each user has their own.
        const QString name = AppControl::localServerName();
        QVERIFY(name.startsWith(QStringLiteral("io.github.txp666.FluentSerialAssistant.control.v1-S-1-")));
        QVERIFY(name.size() < 256);
#endif
    }

    void clientReachesTheServiceByTheSharedName()
    {
        QLocalSocket running;
        running.connectToServer(AppControl::localServerName());
        if (running.waitForConnected(100)) {
            QSKIP("A running Fluent Serial Assistant owns the control service");
        }

        AppControl::WorkbenchControlService service(nullptr);
        AppControl::LocalControlServer server(&service);
        QString error;
        QVERIFY2(server.start(&error), qPrintable(error));

        // The client only talks to a service of its own user; this one is.
        QLocalSocket probe;
        probe.connectToServer(AppControl::localServerName());
        QVERIFY(probe.waitForConnected(1000));
        QVERIFY(AppControl::serverRunsAsCurrentUser(probe));
        probe.disconnectFromServer();

        // The client blocks, so it runs beside the event loop that serves it.
        AppControl::ClientReply reply;
        std::atomic_bool done = false;
        std::thread client([&reply, &done]() {
            reply = AppControl::LocalControlClient::call(QStringLiteral("app.ping"), {}, 5000);
            done = true;
        });
        const auto joinClient = qScopeGuard([&client]() { client.join(); });
        QTRY_VERIFY_WITH_TIMEOUT(done.load(), 10000);
        QVERIFY2(reply.transportOk, qPrintable(reply.errorMessage));
        QVERIFY(reply.response.value(QStringLiteral("ok")).toBool());
        QCOMPARE(reply.response.value(QStringLiteral("result")).toObject().value(QStringLiteral("name")).toString(),
                 QStringLiteral("Fluent Serial Assistant"));
    }

    void serverDeliversDeferredResponsesWithoutBlockingAndSurvivesEarlyDisconnect()
    {
        QLocalSocket running;
        running.connectToServer(AppControl::localServerName());
        if (running.waitForConnected(100)) {
            QSKIP("A running Fluent Serial Assistant owns the control service");
        }

        DeferredControlService service;
        AppControl::LocalControlServer server(&service);
        QString error;
        QVERIFY2(server.start(&error), qPrintable(error));

        // 1. Deferred async response does not block concurrent immediate requests.
        AppControl::ClientReply deferredReply;
        std::atomic_bool deferredDone = false;
        std::thread slowClient([&deferredReply, &deferredDone]() {
            QJsonObject params;
            params.insert(QStringLiteral("delayMs"), 120);
            deferredReply = AppControl::LocalControlClient::call(QStringLiteral("test.deferred"), params, 5000);
            deferredDone = true;
        });
        const auto joinSlow = qScopeGuard([&slowClient]() { slowClient.join(); });

        QTRY_COMPARE_WITH_TIMEOUT(service.deferredInvocations, 1, 2000);
        QVERIFY(!deferredDone.load());

        AppControl::ClientReply fastReply;
        std::atomic_bool fastDone = false;
        std::thread fastClient([&fastReply, &fastDone]() {
            fastReply = AppControl::LocalControlClient::call(QStringLiteral("app.ping"), {}, 5000);
            fastDone = true;
        });
        const auto joinFast = qScopeGuard([&fastClient]() { fastClient.join(); });

        QTRY_VERIFY_WITH_TIMEOUT(fastDone.load(), 2000);
        QVERIFY2(fastReply.transportOk, qPrintable(fastReply.errorMessage));
        QVERIFY(fastReply.response.value(QStringLiteral("ok")).toBool());

        QTRY_VERIFY_WITH_TIMEOUT(deferredDone.load(), 5000);
        QVERIFY2(deferredReply.transportOk, qPrintable(deferredReply.errorMessage));
        QVERIFY(deferredReply.response.value(QStringLiteral("ok")).toBool());
        QCOMPARE(deferredReply.response.value(QStringLiteral("result"))
                     .toObject()
                     .value(QStringLiteral("deferred"))
                     .toBool(),
                 true);

        // 2. Early client disconnect before deferred callback fires must not crash or wedge server.
        {
            QLocalSocket earlyClient;
            earlyClient.connectToServer(AppControl::localServerName(), QIODevice::ReadWrite);
            QVERIFY(earlyClient.waitForConnected(1000));
            QJsonObject req;
            req.insert(QStringLiteral("id"), QStringLiteral("early-disconnect-1"));
            req.insert(QStringLiteral("version"), AppControl::ProtocolVersion);
            req.insert(QStringLiteral("action"), QStringLiteral("test.deferred"));
            req.insert(QStringLiteral("params"), QJsonObject{{QStringLiteral("delayMs"), 80}});
            const QByteArray encoded = AppControl::encodeMessage(req);
            QCOMPARE(earlyClient.write(encoded), encoded.size());
            earlyClient.flush();

            QTRY_COMPARE_WITH_TIMEOUT(service.deferredInvocations, 2, 2000);
            earlyClient.abort();
        }
        QTRY_COMPARE_WITH_TIMEOUT(service.deferredCompletions, 2, 2000);
        QCoreApplication::processEvents();

        // Server remains healthy after early disconnect.
        AppControl::ClientReply afterReply;
        std::atomic_bool afterDone = false;
        std::thread afterClient([&afterReply, &afterDone]() {
            afterReply = AppControl::LocalControlClient::call(QStringLiteral("app.ping"), {}, 5000);
            afterDone = true;
        });
        const auto joinAfter = qScopeGuard([&afterClient]() { afterClient.join(); });
        QTRY_VERIFY_WITH_TIMEOUT(afterDone.load(), 5000);
        QVERIFY2(afterReply.transportOk, qPrintable(afterReply.errorMessage));
        QVERIFY(afterReply.response.value(QStringLiteral("ok")).toBool());
    }
};

QTEST_GUILESS_MAIN(ControlServiceTest)
#include "tst_control_service.moc"
