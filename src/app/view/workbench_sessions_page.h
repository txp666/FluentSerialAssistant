#pragma once

#include "app/control/session_control.h"

#include <FluentQtWidgets/FluentQtWidgets.h>

#include <QtCore/QHash>

class WorkbenchPage;

class WorkbenchSessionsPage : public QWidget
{
    Q_OBJECT

  public:
    struct ControlSessionEntry
    {
        QString id;
        QString title;
        AppControl::SessionControl *control = nullptr;
        bool current = false;
    };

    explicit WorkbenchSessionsPage(QWidget *parent = nullptr);
    ~WorkbenchSessionsPage() override;

    void saveSettings() const;
    void saveWorkspaceSettings() const;
    void installTitleBarTabs(FluentQt::FluentTitleBar *titleBar);
    void setTitleBarTabsVisible(bool visible);
    QList<ControlSessionEntry> controlSessions() const;
    AppControl::SessionControl *controlSession(const QString &id = QString()) const;
    bool selectControlSession(const QString &id);
    void renameSession(int index, const QString &alias);
    WorkbenchPage *addBlankSession();
    bool closeSession(int index, bool confirmIfActive = true);

  public slots:
    void setTerminalFontFamily(const QString &family);
    void setTerminalRecordLimit(int count);
    void reloadTerminalColors();

  signals:
    void settingsRequested();

  private:
    WorkbenchPage *addSession(WorkbenchPage *source = nullptr, bool restoreSavedSession = false,
                              bool persistWorkspace = true);
    WorkbenchPage *currentSession() const;
    bool restoreWorkspaceSettings();
    void registerSessionTab(WorkbenchPage *session, int sessionNumber);
    void updateTabPresentation(WorkbenchPage *session);
    void updateAllTabPresentations();
    void promptRenameSession(int index);
    void showTabContextMenu(const QPoint &pos);
    void updateTitleBarTabMetrics();
    QString defaultTitleFor(const WorkbenchPage *session) const;
    QString nextRouteKey() const;
    QString nextTitle() const;

    FluentQt::TabWidget *m_tabs = nullptr;
    FluentQt::FluentTitleBar *m_titleBar = nullptr;
    QHash<const WorkbenchPage *, int> m_sessionNumbers;
    int m_nextSession = 1;
    bool m_destroying = false;
};
