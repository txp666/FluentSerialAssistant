#include "app/view/workbench_sessions_page.h"
#include "app/core/app_i18n.h"
#include "app/core/app_settings.h"
#include "app/view/fluent_tooltip_helper.h"

#include "app/view/workbench_page.h"

#include <FluentQtWidgets/Dialogs/Dialog.h>
#include <FluentQtWidgets/Theme.h>
#include <FluentQtWidgets/Widgets/Menu.h>

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtGui/QAction>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLayout>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QVBoxLayout>

using namespace FluentQt;

namespace {

constexpr const char *WorkspaceSessionsKey = "workspace/sessions";
constexpr int WorkspaceSchemaVersion = 1;

QIcon statusDotIcon(bool connected, bool reconnecting, bool darkTheme)
{
    QColor fill;
    if (connected) {
        fill = darkTheme ? QColor(QStringLiteral("#57d163")) : QColor(QStringLiteral("#107c10"));
    } else if (reconnecting) {
        fill = darkTheme ? QColor(QStringLiteral("#f7b93e")) : QColor(QStringLiteral("#ca5010"));
    } else {
        fill = darkTheme ? QColor(QStringLiteral("#9e9e9e")) : QColor(QStringLiteral("#8a8886"));
    }

    QIcon icon;
    for (int scale : {1, 2}) {
        QPixmap pixmap(14 * scale, 14 * scale);
        pixmap.setDevicePixelRatio(static_cast<qreal>(scale));
        pixmap.fill(Qt::transparent);

        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QColor ring = fill;
        ring.setAlpha(darkTheme ? 72 : 52);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ring);
        painter.drawEllipse(QRectF(1.5, 1.5, 11.0, 11.0));
        painter.setBrush(fill);
        painter.drawEllipse(QRectF(3.0, 3.0, 8.0, 8.0));
        painter.end();

        icon.addPixmap(pixmap);
    }
    return icon;
}

QString compactPortName(QString portName)
{
    portName = portName.trimmed();
    if (portName.startsWith(QStringLiteral("/dev/"))) {
        portName = portName.mid(5);
    }
    return portName;
}

} // namespace

WorkbenchSessionsPage::WorkbenchSessionsPage(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    m_tabs = new TabWidget(this);
    m_tabs->setTabsClosable(true);
    m_tabs->setAddButtonVisible(true);
    m_tabs->setMovable(true);
    if (m_tabs->tabBar()) {
        m_tabs->tabBar()->setScrollable(true);
        m_tabs->tabBar()->setTabMaximumWidth(210);
        m_tabs->tabBar()->setTabShadowEnabled(false);
        m_tabs->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_tabs->tabBar(), &QWidget::customContextMenuRequested, this,
                &WorkbenchSessionsPage::showTabContextMenu);
        connect(m_tabs->tabBar(), &TabBar::tabMoved, this, [this](int, int) { saveWorkspaceSettings(); });
        if (m_tabs->tabBar()->addButton()) {
            AppUi::setFluentToolTip(m_tabs->tabBar()->addButton(), AppI18n::text("复制当前会话"));
        }
    }
    layout->addWidget(m_tabs, 1);

    if (!restoreWorkspaceSettings()) {
        addSession(nullptr, true, false);
    }

    connect(m_tabs, &TabWidget::tabAddRequested, this, [this]() { addSession(currentSession(), false, true); });
    connect(m_tabs, &TabWidget::tabCloseRequested, this, [this](int index) { closeSession(index, true); });
    connect(m_tabs, &TabWidget::tabBarDoubleClicked, this, &WorkbenchSessionsPage::promptRenameSession);
    connect(ThemeManager::instance(), &ThemeManager::effectiveThemeChanged, this,
            [this]() { updateAllTabPresentations(); });
    connect(FluentConfig::instance(), &FluentConfig::localeNameChanged, this,
            [this]() { updateAllTabPresentations(); });
}

WorkbenchSessionsPage::~WorkbenchSessionsPage()
{
    m_destroying = true;
    disconnect(ThemeManager::instance(), nullptr, this, nullptr);
    disconnect(FluentConfig::instance(), nullptr, this, nullptr);
    if (m_tabs) {
        disconnect(m_tabs, nullptr, this, nullptr);
        if (m_tabs->tabBar()) {
            disconnect(m_tabs->tabBar(), nullptr, this, nullptr);
        }
        for (int i = 0; i < m_tabs->count(); ++i) {
            if (auto *page = qobject_cast<WorkbenchPage *>(m_tabs->widget(i))) {
                disconnect(page, nullptr, this, nullptr);
            }
        }
    }
    for (WorkbenchPage *page : findChildren<WorkbenchPage *>()) {
        disconnect(page, nullptr, this, nullptr);
    }
}

void WorkbenchSessionsPage::saveWorkspaceSettings() const
{
    if (m_destroying || !m_tabs) {
        return;
    }

    QJsonArray sessionsArray;
    for (int i = 0; i < m_tabs->count(); ++i) {
        const auto *page = qobject_cast<const WorkbenchPage *>(m_tabs->widget(i));
        if (!page) {
            continue;
        }
        QJsonObject entry;
        entry.insert(QStringLiteral("number"), m_sessionNumbers.value(page, i + 1));
        entry.insert(QStringLiteral("config"), page->sessionConfigToJson());
        sessionsArray.append(entry);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), WorkspaceSchemaVersion);
    root.insert(QStringLiteral("activeIndex"), m_tabs->currentIndex());
    root.insert(QStringLiteral("nextSession"), m_nextSession);
    root.insert(QStringLiteral("sessions"), sessionsArray);

    AppSettings settings;
    settings.setValue(QLatin1String(WorkspaceSessionsKey),
                      QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact)));
}

void WorkbenchSessionsPage::saveSettings() const
{
    saveWorkspaceSettings();
    if (auto *session = currentSession()) {
        session->saveSettings();
    }
}

bool WorkbenchSessionsPage::restoreWorkspaceSettings()
{
    AppSettings settings;
    const QByteArray raw = settings.value(QLatin1String(WorkspaceSessionsKey)).toString().toUtf8();
    if (raw.isEmpty()) {
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        return false;
    }

    const QJsonObject root = doc.object();
    const QJsonArray sessionsArray = root.value(QStringLiteral("sessions")).toArray();
    if (sessionsArray.isEmpty()) {
        return false;
    }

    const int savedNext = root.value(QStringLiteral("nextSession")).toInt(1);
    const int savedActive = root.value(QStringLiteral("activeIndex")).toInt(0);

    int maxNumber = 0;
    for (int i = 0; i < sessionsArray.size(); ++i) {
        if (!sessionsArray.at(i).isObject()) {
            continue;
        }
        const QJsonObject entry = sessionsArray.at(i).toObject();
        const bool wrapped =
            entry.contains(QStringLiteral("config")) && entry.value(QStringLiteral("config")).isObject();
        const QJsonObject config = wrapped ? entry.value(QStringLiteral("config")).toObject() : entry;
        const int number = qMax(1, entry.value(QStringLiteral("number")).toInt(i + 1));
        maxNumber = qMax(maxNumber, number);

        auto *session = new WorkbenchPage(m_tabs->stackedWidget(), false, false);
        session->restoreSessionConfigFromJson(config, true);
        registerSessionTab(session, number);
    }

    if (m_tabs->count() == 0) {
        return false;
    }

    m_nextSession = qMax(savedNext, maxNumber + 1);
    m_tabs->setCurrentIndex(qBound(0, savedActive, m_tabs->count() - 1));
    updateTitleBarTabMetrics();
    return true;
}

void WorkbenchSessionsPage::installTitleBarTabs(FluentTitleBar *titleBar)
{
    if (!titleBar || !m_tabs || !m_tabs->tabBar()) {
        return;
    }

    m_titleBar = titleBar;
    auto *tabBar = m_tabs->tabBar();
    AppUi::suppressFluentToolTip(tabBar->addButton());
    if (tabBar->parentWidget() != titleBar) {
        if (QLayout *sourceLayout = m_tabs->layout()) {
            sourceLayout->removeWidget(tabBar);
        }
        tabBar->setParent(titleBar);
        tabBar->setObjectName(QStringLiteral("titleBarSessionTabs"));
        tabBar->setFixedHeight(40);
        tabBar->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);

        if (auto *titleLayout = qobject_cast<QHBoxLayout *>(titleBar->layout())) {
            int insertIndex = 0;
            if (titleBar->titleLabel()) {
                for (int i = 0; i < titleLayout->count(); ++i) {
                    if (titleLayout->itemAt(i) && titleLayout->itemAt(i)->widget() == titleBar->titleLabel()) {
                        insertIndex = i + 1;
                        break;
                    }
                }
            }
            titleLayout->insertSpacing(insertIndex, 12);
            ++insertIndex;
            titleLayout->insertWidget(insertIndex, tabBar, 100, Qt::AlignVCenter);
        }
    }

    updateTitleBarTabMetrics();
    setTitleBarTabsVisible(true);
}

void WorkbenchSessionsPage::setTitleBarTabsVisible(bool visible)
{
    if (!m_tabs || !m_tabs->tabBar()) {
        return;
    }

    m_tabs->tabBar()->setVisible(visible);
    if (!m_titleBar || m_tabs->tabBar()->parentWidget() != m_titleBar) {
        return;
    }

    if (m_titleBar->iconLabel()) {
        m_titleBar->iconLabel()->setVisible(true);
    }
    if (m_titleBar->titleLabel()) {
        m_titleBar->titleLabel()->setVisible(!visible);
    }
}

void WorkbenchSessionsPage::setTerminalFontFamily(const QString &family)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *session = qobject_cast<WorkbenchPage *>(m_tabs->widget(i))) {
            session->setTerminalFontFamily(family);
        }
    }
}

void WorkbenchSessionsPage::setTerminalRecordLimit(int count)
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *session = qobject_cast<WorkbenchPage *>(m_tabs->widget(i))) {
            session->setTerminalRecordLimit(count);
        }
    }
}

void WorkbenchSessionsPage::reloadTerminalColors()
{
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *session = qobject_cast<WorkbenchPage *>(m_tabs->widget(i))) {
            session->reloadTerminalColors();
        }
    }
}

void WorkbenchSessionsPage::registerSessionTab(WorkbenchPage *session, int sessionNumber)
{
    connect(session, &WorkbenchPage::settingsRequested, this, &WorkbenchSessionsPage::settingsRequested);
    connect(session, &WorkbenchPage::sessionSummaryChanged, this,
            [this, session]() { updateTabPresentation(session); });

    QString routeKey = QStringLiteral("session-%1").arg(sessionNumber);
    while (m_tabs->tabBar() && m_tabs->tabBar()->contains(routeKey)) {
        ++sessionNumber;
        routeKey = QStringLiteral("session-%1").arg(sessionNumber);
    }
    session->setObjectName(routeKey);
    m_sessionNumbers.insert(session, sessionNumber);
    const QString initialTitle = AppI18n::text("会话 %1").arg(sessionNumber);
    const bool dark = ThemeManager::instance()->effectiveTheme() == Theme::Dark;
    const int index = m_tabs->addTab(session, initialTitle, statusDotIcon(false, false, dark), routeKey);
    if (index >= 0) {
        updateTabPresentation(session);
    }
}

WorkbenchPage *WorkbenchSessionsPage::addSession(WorkbenchPage *source, bool restoreSavedSession, bool persistWorkspace)
{
    auto *session = new WorkbenchPage(m_tabs->stackedWidget(), restoreSavedSession, restoreSavedSession);
    if (source) {
        session->copySessionConfigFrom(*source);
    }

    const int sessionNumber = m_nextSession;
    registerSessionTab(session, sessionNumber);
    const int index = m_tabs->indexOf(session);
    if (index >= 0) {
        m_tabs->setCurrentIndex(index);
        ++m_nextSession;
        updateTitleBarTabMetrics();
        if (persistWorkspace) {
            saveWorkspaceSettings();
        }
    } else {
        m_sessionNumbers.remove(session);
        session->deleteLater();
        return nullptr;
    }
    return session;
}

WorkbenchPage *WorkbenchSessionsPage::addBlankSession() { return addSession(nullptr, false, true); }

void WorkbenchSessionsPage::renameSession(int index, const QString &alias)
{
    if (!m_tabs || index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto *session = qobject_cast<WorkbenchPage *>(m_tabs->widget(index));
    if (!session) {
        return;
    }
    session->setCustomAlias(alias);
    updateTabPresentation(session);
    saveWorkspaceSettings();
}

void WorkbenchSessionsPage::promptRenameSession(int index)
{
    if (!m_tabs || index < 0 || index >= m_tabs->count()) {
        return;
    }
    auto *session = qobject_cast<WorkbenchPage *>(m_tabs->widget(index));
    if (!session) {
        return;
    }

    MessageBoxBase dialog(window());
    dialog.setWindowTitle(AppI18n::text("重命名会话"));
    dialog.view()->setMinimumWidth(360);

    auto *titleLabel = new SubtitleLabel(AppI18n::text("重命名会话"), dialog.view());
    auto *hintLabel = new BodyLabel(AppI18n::text("输入会话别名（留空恢复默认名称）"), dialog.view());
    hintLabel->setWordWrap(true);
    auto *aliasEdit = new LineEdit(dialog.view());
    aliasEdit->setObjectName(QStringLiteral("sessionAliasEdit"));
    aliasEdit->setFixedHeight(34);
    aliasEdit->setText(session->customAlias());
    aliasEdit->setPlaceholderText(defaultTitleFor(session));
    aliasEdit->selectAll();

    dialog.viewLayout()->addWidget(titleLabel);
    dialog.viewLayout()->addWidget(hintLabel);
    dialog.viewLayout()->addWidget(aliasEdit);
    dialog.yesButton()->setText(AppI18n::text("确定"));
    dialog.cancelButton()->setText(AppI18n::text("取消"));
    connect(aliasEdit, &LineEdit::returnPressed, &dialog, &QDialog::accept);
    aliasEdit->setFocus();

    if (dialog.exec() == QDialog::Accepted) {
        renameSession(index, aliasEdit->text());
    }
}

void WorkbenchSessionsPage::showTabContextMenu(const QPoint &pos)
{
    if (!m_tabs || !m_tabs->tabBar() || m_tabs->count() == 0) {
        return;
    }
    auto *tabBar = m_tabs->tabBar();
    const QPoint globalPos = tabBar->mapToGlobal(pos);

    int targetIndex = -1;
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (TabItem *item = tabBar->tabItem(i)) {
            if (item->rect().contains(item->mapFromGlobal(globalPos))) {
                targetIndex = i;
                break;
            }
        }
    }
    if (targetIndex < 0) {
        targetIndex = m_tabs->currentIndex();
    }
    if (targetIndex < 0 || targetIndex >= m_tabs->count()) {
        return;
    }

    auto *targetSession = qobject_cast<WorkbenchPage *>(m_tabs->widget(targetIndex));
    if (!targetSession) {
        return;
    }

    RoundMenu menu(this);
    QAction *renameAction = menu.addAction(FluentIcon::Edit, AppI18n::text("重命名会话…"));
    QAction *duplicateAction = menu.addAction(FluentIcon::Copy, AppI18n::text("复制会话"));
    QAction *blankAction = menu.addAction(FluentIcon::Add, AppI18n::text("新建空白会话"));
    menu.addSeparator();
    QAction *closeOthersAction = menu.addAction(FluentIcon::Close, AppI18n::text("关闭其他会话"));
    closeOthersAction->setEnabled(m_tabs->count() > 1);
    QAction *closeAction = menu.addAction(FluentIcon::Delete, AppI18n::text("关闭会话"));

    QAction *chosen = menu.execAndWait(globalPos);
    if (!chosen) {
        return;
    }
    const int currentIdx = m_tabs->indexOf(targetSession);
    if (chosen == renameAction && currentIdx >= 0) {
        promptRenameSession(currentIdx);
    } else if (chosen == duplicateAction) {
        addSession(targetSession, false, true);
    } else if (chosen == blankAction) {
        addBlankSession();
    } else if (chosen == closeOthersAction) {
        for (int i = m_tabs->count() - 1; i >= 0; --i) {
            if (m_tabs->widget(i) != targetSession) {
                closeSession(i, true);
            }
        }
    } else if (chosen == closeAction && currentIdx >= 0) {
        closeSession(currentIdx, true);
    }
}

void WorkbenchSessionsPage::updateTabPresentation(WorkbenchPage *session)
{
    if (m_destroying || !m_tabs || !session) {
        return;
    }
    const int index = m_tabs->indexOf(session);
    if (index < 0) {
        return;
    }

    const QString alias = session->customAlias().trimmed();
    const QString base = !alias.isEmpty() ? alias : defaultTitleFor(session);
    const QString portSummary = session->displayPortSummary().trimmed();
    const QString shortPort = compactPortName(portSummary);
    const QString tabText = !shortPort.isEmpty() ? QStringLiteral("%1 · %2").arg(base, shortPort) : base;

    const bool dark = ThemeManager::instance()->effectiveTheme() == Theme::Dark;
    const bool connected = session->controlStatus().connected;
    const bool reconnecting = session->isReconnecting();

    m_tabs->setTabText(index, tabText);
    m_tabs->setTabIcon(index, statusDotIcon(connected, reconnecting, dark));

    if (m_tabs->tabBar()) {
        if (TabItem *item = m_tabs->tabBar()->tabItem(index)) {
            const QString stateText =
                connected ? AppI18n::text("已连接")
                          : (reconnecting ? AppI18n::text("正在尝试自动重连") : AppI18n::text("未连接"));
            const QString tip = !portSummary.isEmpty()
                                    ? QStringLiteral("%1 · %2 (%3)").arg(base, portSummary, stateText)
                                    : QStringLiteral("%1 (%2)").arg(base, stateText);
            item->setToolTip(tip);
        }
    }
}

void WorkbenchSessionsPage::updateAllTabPresentations()
{
    if (m_destroying || !m_tabs) {
        return;
    }
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (auto *session = qobject_cast<WorkbenchPage *>(m_tabs->widget(i))) {
            updateTabPresentation(session);
        }
    }
}

QList<WorkbenchSessionsPage::ControlSessionEntry> WorkbenchSessionsPage::controlSessions() const
{
    QList<ControlSessionEntry> sessions;
    if (!m_tabs) {
        return sessions;
    }

    sessions.reserve(m_tabs->count());
    for (int index = 0; index < m_tabs->count(); ++index) {
        auto *page = qobject_cast<WorkbenchPage *>(m_tabs->widget(index));
        if (!page) {
            continue;
        }
        ControlSessionEntry entry;
        entry.id = page->objectName();
        entry.title = m_tabs->tabText(index);
        entry.control = page;
        entry.current = index == m_tabs->currentIndex();
        sessions.append(entry);
    }
    return sessions;
}

AppControl::SessionControl *WorkbenchSessionsPage::controlSession(const QString &id) const
{
    if (!m_tabs) {
        return nullptr;
    }
    if (id.trimmed().isEmpty() || id == QStringLiteral("current")) {
        return currentSession();
    }
    for (int index = 0; index < m_tabs->count(); ++index) {
        auto *page = qobject_cast<WorkbenchPage *>(m_tabs->widget(index));
        if (page && page->objectName() == id) {
            return page;
        }
    }
    return nullptr;
}

bool WorkbenchSessionsPage::selectControlSession(const QString &id)
{
    if (!m_tabs) {
        return false;
    }
    for (int index = 0; index < m_tabs->count(); ++index) {
        QWidget *page = m_tabs->widget(index);
        if (page && page->objectName() == id) {
            m_tabs->setCurrentIndex(index);
            return true;
        }
    }
    return false;
}

void WorkbenchSessionsPage::updateTitleBarTabMetrics()
{
    if (!m_tabs || !m_tabs->tabBar()) {
        return;
    }

    auto *tabBar = m_tabs->tabBar();
    if (tabBar->parentWidget() == m_titleBar) {
        tabBar->setFixedHeight(50);
    }

    if (auto *tabStrip = tabBar->findChild<QWidget *>(QStringLiteral("view"))) {
        if (QLayout *stripLayout = tabStrip->layout()) {
            stripLayout->setContentsMargins(5, 0, 5, 0);
        }
    }
}

WorkbenchPage *WorkbenchSessionsPage::currentSession() const
{
    return m_tabs ? qobject_cast<WorkbenchPage *>(m_tabs->currentWidget()) : nullptr;
}

bool WorkbenchSessionsPage::closeSession(int index, bool confirmIfActive)
{
    if (!m_tabs || index < 0 || index >= m_tabs->count()) {
        return false;
    }

    QWidget *page = m_tabs->widget(index);
    auto *session = qobject_cast<WorkbenchPage *>(page);
    if (confirmIfActive && isVisible() && session && session->hasActiveTransferOrConnection()) {
        MessageBox confirm(AppI18n::text("确认关闭会话"), AppI18n::text("该会话正在连接或传输数据，确定断开并关闭吗？"),
                           window());
        confirm.yesButton()->setText(AppI18n::text("确定"));
        confirm.cancelButton()->setText(AppI18n::text("取消"));
        if (confirm.exec() != QDialog::Accepted) {
            return false;
        }
    }

    m_sessionNumbers.remove(session);
    m_tabs->removeTab(index);
    if (page) {
        page->deleteLater();
    }

    if (m_tabs->count() == 0) {
        addSession(nullptr, false, false);
    }
    saveWorkspaceSettings();
    return true;
}

QString WorkbenchSessionsPage::defaultTitleFor(const WorkbenchPage *session) const
{
    const int number = m_sessionNumbers.value(session, 1);
    return AppI18n::text("会话 %1").arg(number);
}

QString WorkbenchSessionsPage::nextRouteKey() const { return QStringLiteral("session-%1").arg(m_nextSession); }

QString WorkbenchSessionsPage::nextTitle() const { return AppI18n::text("会话 %1").arg(m_nextSession); }
