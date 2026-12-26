#pragma once

#include <QtCore/QJsonObject>
#include <QtCore/QObject>

#include <functional>

class WorkbenchSessionsPage;

namespace AppControl {

class WorkbenchControlService : public QObject
{
    Q_OBJECT

  public:
    using ResponseCallback = std::function<void(const QJsonObject &)>;

    explicit WorkbenchControlService(WorkbenchSessionsPage *sessions, QObject *parent = nullptr);

    virtual QJsonObject handleRequest(const QJsonObject &request);
    virtual void handleRequest(const QJsonObject &request, ResponseCallback respond);

  private:
    WorkbenchSessionsPage *m_sessions = nullptr;
};

} // namespace AppControl
