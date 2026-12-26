#include "app/view/protocol_template_window.h"
#include "app/core/app_i18n.h"
#include "app/core/font_preferences.h"
#include "app/core/hex_utils.h"
#include "app/view/muted_text.h"
#include "app/view/protocol_payload_editor.h"
#include <FluentQtWidgets/FluentQtWidgets.h>
#include <QtCore/QMimeData>
#include <QtCore/QScopedValueRollback>
#include <QtCore/QSet>
#include <QtCore/QSignalBlocker>
#include <QtCore/QUrl>
#include <QtGui/QDrag>
#include <QtGui/QIntValidator>
#include <QtGui/QPainter>
#include <QtGui/QPixmap>
#include <QtGui/QResizeEvent>
#include <QtGui/QShowEvent>
#include <QtGui/QStandardItemModel>
#include <QtGui/QTextDocument>
#include <QtWidgets/QFormLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QStackedWidget>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <functional>

namespace {
constexpr auto PayloadFieldMime = "application/x-fluent-serial-payload-field";

class FieldResultModel final : public QStandardItemModel
{
  public:
    using QStandardItemModel::QStandardItemModel;
    std::function<bool(int, int)> moveField;

    QStringList mimeTypes() const override { return {QLatin1String(PayloadFieldMime)}; }
    Qt::DropActions supportedDropActions() const override { return Qt::MoveAction; }
    QMimeData *mimeData(const QModelIndexList &indexes) const override
    {
        auto *mime = new QMimeData;
        if (!indexes.isEmpty()) {
            const auto index = indexes.first().siblingAtColumn(0);
            if (index.data(Qt::UserRole).toString() == QLatin1String("field"))
                mime->setData(QLatin1String(PayloadFieldMime), index.data(Qt::UserRole + 1).toString().toUtf8());
        }
        return mime;
    }
    bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int,
                         const QModelIndex &parent) const override
    {
        if (action != Qt::MoveAction || !data->hasFormat(QLatin1String(PayloadFieldMime)) || parent.isValid())
            return false;
        int first = -1, last = -1;
        for (int i = 0; i < rowCount(); ++i) {
            if (index(i, 0).data(Qt::UserRole).toString() == QLatin1String("field")) {
                if (first < 0)
                    first = i;
                last = i;
            }
        }
        const int insertion = row < 0 ? rowCount() : row;
        return first >= 0 && insertion >= first && insertion <= last + 1;
    }
    bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
                      const QModelIndex &parent) override
    {
        if (!canDropMimeData(data, action, row, column, parent))
            return false;
        int before = -1;
        for (int i = row < 0 ? rowCount() : row; i < rowCount(); ++i) {
            const auto target = index(i, 0);
            if (target.data(Qt::UserRole).toString() == QLatin1String("field")) {
                before = target.data(Qt::UserRole + 1).toInt();
                break;
            }
        }
        return moveField(data->data(QLatin1String(PayloadFieldMime)).toInt(), before);
    }
};

class FieldResultTable final : public FluentQt::TableView
{
  public:
    using FluentQt::TableView::TableView;

  protected:
    void startDrag(Qt::DropActions) override
    {
        const auto index = currentIndex().siblingAtColumn(0);
        if (index.data(Qt::UserRole).toString() != QLatin1String("field"))
            return;
        QDrag drag(this);
        drag.setMimeData(model()->mimeData({index}));
        drag.setPixmap(viewport()->grab(visualRect(index)));
        // The protocol editor performs the move and rebuilds the preview; the view must not remove source cells.
        drag.exec(Qt::MoveAction);
    }
};

QString byteRange(int offset, int size)
{
    if (size <= 0)
        return QStringLiteral("—");
    return size == 1 ? QString::number(offset) : QStringLiteral("%1–%2").arg(offset).arg(offset + size - 1);
}
struct FieldRow
{
    QString kind, name, type, raw, value, status, details;
    int offset = 0, size = 0, field = -1;
    bool warning = false;
};
QString rowColor(const QString &kind, int field)
{
    if (kind == QLatin1String("field")) {
        const QStringList colors{QStringLiteral("#def3e5"), QStringLiteral("#dff2fb"), QStringLiteral("#eee2fb"),
                                 QStringLiteral("#fff1ba")};
        return colors.at(qMax(0, field) % colors.size());
    }
    if (kind == QLatin1String("header"))
        return QStringLiteral("#dff2fb");
    if (kind == QLatin1String("length"))
        return QStringLiteral("#fff1ba");
    if (kind == QLatin1String("checksum"))
        return QStringLiteral("#ffe5d8");
    if (kind == QLatin1String("trailer"))
        return QStringLiteral("#fbe1ee");
    if (kind == QLatin1String("address"))
        return QStringLiteral("#e8e6f8");
    if (kind == QLatin1String("command"))
        return QStringLiteral("#eee2fb");
    if (kind == QLatin1String("payload"))
        return QStringLiteral("#def3e5");
    return QStringLiteral("#eeeeee");
}
} // namespace

ProtocolTemplateWindow::ProtocolTemplateWindow(QWidget *editor, QWidget *parent, ProtocolPayloadEditor *payloadEditor)
    : QWidget(parent, Qt::Window), m_payloadEditor(payloadEditor), m_internalPayloadEditor(!payloadEditor)
{
    using namespace FluentQt;
    setObjectName(QStringLiteral("protocolTemplateWindow"));
    setWindowTitle(AppI18n::text("帧协议编辑器"));
    setMinimumSize(1000, 720);
    resize(1200, 850);
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(16, 12, 16, 12);
    root->setSpacing(10);
    m_templateTitle = new BodyLabel(AppI18n::text("协议结构与样例解析"), this);
    QFont titleFont = m_templateTitle->font();
    titleFont.setBold(true);
    titleFont.setPixelSize(18);
    m_templateTitle->setFont(titleFont);
    root->addWidget(m_templateTitle);
    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    auto *listPanel = new QWidget(splitter);
    auto *listLayout = new QVBoxLayout(listPanel);
    listLayout->setContentsMargins(0, 0, 8, 0);
    listLayout->setSpacing(12);
    auto *sampleCard = new SimpleCardWidget(listPanel);
    auto *sampleLayout = new QVBoxLayout(sampleCard);
    sampleLayout->setContentsMargins(12, 12, 12, 12);
    sampleLayout->setSpacing(6);
    auto *sampleToolbar = new QHBoxLayout;
    m_sampleHeading = new StrongBodyLabel(AppI18n::text("样例帧 HEX"), sampleCard);
    sampleToolbar->addWidget(m_sampleHeading);
    sampleToolbar->addStretch();
    m_lastFrameButton = new PushButton(AppI18n::text("最新接收"), this);
    m_lastFrameButton->setObjectName(QStringLiteral("protocolTemplateLastFrameButton"));
    m_lastFrameButton->setEnabled(false);
    sampleToolbar->addWidget(m_lastFrameButton);
    m_createPlotButton = new PushButton(AppI18n::text("创建曲线"), sampleCard);
    m_createPlotButton->setObjectName(QStringLiteral("protocolTemplateCreatePlotButton"));
    sampleToolbar->addWidget(m_createPlotButton);
    connect(m_createPlotButton, &PushButton::clicked, this, &ProtocolTemplateWindow::createPlotRequested);
    sampleLayout->addLayout(sampleToolbar);
    m_sampleEdit = new PlainTextEdit(this);
    m_sampleEdit->setObjectName(QStringLiteral("protocolTemplateSampleEdit"));
    m_sampleEdit->setPlaceholderText(AppI18n::text("自动样例随配置更新；粘贴 HEX 后保留，清空可恢复自动生成"));
    m_sampleEdit->setFont(AppFontPreferences::inputMonospaceFont());
    m_sampleEdit->setFixedHeight(48);
    sampleLayout->addWidget(m_sampleEdit);
    m_validationLabel = new CaptionLabel(this);
    m_validationLabel->setObjectName(QStringLiteral("protocolTemplateValidationLabel"));
    m_validationLabel->setWordWrap(true);
    m_validationLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    sampleLayout->addWidget(m_validationLabel);
    m_structureView = new TextBrowser(this);
    m_structureView->setObjectName(QStringLiteral("protocolTemplateStructureView"));
    m_structureView->setFont(AppFontPreferences::inputMonospaceFont());
    m_structureView->setOpenLinks(false);
    m_structureView->setOpenExternalLinks(false);
    m_structureView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_structureView->viewport()->installEventFilter(this);
    sampleLayout->addWidget(m_structureView);
    m_parseStatusLabel = new CaptionLabel(this);
    m_parseStatusLabel->setObjectName(QStringLiteral("protocolTemplateParseStatusLabel"));
    m_parseStatusLabel->setWordWrap(true);
    m_parseStatusLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    AppUi::setMutedTextColor(m_parseStatusLabel);
    sampleLayout->addWidget(m_parseStatusLabel);
    listLayout->addWidget(sampleCard);
    const QList<QPair<QString, QString>> frameKinds{
        {QStringLiteral("header"), AppI18n::text("帧头")},      {QStringLiteral("length"), AppI18n::text("长度")},
        {QStringLiteral("address"), AppI18n::text("设备地址")}, {QStringLiteral("command"), AppI18n::text("命令")},
        {QStringLiteral("payload"), AppI18n::text("载荷")},     {QStringLiteral("checksum"), AppI18n::text("校验")},
        {QStringLiteral("trailer"), AppI18n::text("帧尾")}};
    auto *resultsCard = new SimpleCardWidget(listPanel);
    auto *resultsLayout = new QVBoxLayout(resultsCard);
    resultsLayout->setContentsMargins(12, 12, 12, 12);
    resultsLayout->setSpacing(8);
    auto *resultsHeading = new QHBoxLayout;
    resultsHeading->addWidget(new StrongBodyLabel(AppI18n::text("字段解析"), resultsCard));
    resultsHeading->addStretch();
    m_positionHint = new CaptionLabel(AppI18n::text("拖动数据字段调整顺序与偏移"), resultsCard);
    AppUi::setMutedTextColor(m_positionHint);
    resultsHeading->addWidget(m_positionHint);
    resultsLayout->addLayout(resultsHeading);
    m_binaryFieldBar = new QWidget(resultsCard);
    auto *fieldButtons = new QHBoxLayout(m_binaryFieldBar);
    fieldButtons->setContentsMargins(0, 0, 0, 0);
    fieldButtons->setSpacing(6);
    fieldButtons->addWidget(new CaptionLabel(AppI18n::text("添加数据"), m_binaryFieldBar));
    const QList<QPair<QString, AppPlot::BinaryType>> types{{QStringLiteral("1 B"), AppPlot::BinaryType::UInt8},
                                                           {QStringLiteral("2 B"), AppPlot::BinaryType::UInt16},
                                                           {QStringLiteral("4 B"), AppPlot::BinaryType::UInt32},
                                                           {QStringLiteral("8 B"), AppPlot::BinaryType::UInt64},
                                                           {QStringLiteral("Float32"), AppPlot::BinaryType::Float32},
                                                           {QStringLiteral("Float64"), AppPlot::BinaryType::Float64}};
    for (int i = 0; i < types.size(); ++i) {
        const auto entry = types.at(i);
        auto *button = new PushButton(entry.first, m_binaryFieldBar);
        button->setFixedHeight(32);
        button->setObjectName(i == 0 ? QStringLiteral("protocolPayloadAddField")
                                     : QStringLiteral("protocolPayloadAdd-") + AppPlot::binaryTypeKey(entry.second));
        button->setAccessibleName(AppI18n::text("添加 %1 字段").arg(entry.first));
        fieldButtons->addWidget(button);
        m_addFieldButtons.append(button);
        connect(button, &PushButton::clicked, this, [this, type = entry.second]() { m_payloadEditor->addField(type); });
    }
    fieldButtons->addSpacing(6);
    m_removeFieldButton = new PushButton(AppI18n::text("删除字段"), m_binaryFieldBar);
    m_removeFieldButton->setObjectName(QStringLiteral("protocolPayloadRemoveField"));
    fieldButtons->addWidget(m_removeFieldButton);
    fieldButtons->addStretch();
    resultsLayout->addWidget(m_binaryFieldBar);
    auto *resultModel = new FieldResultModel(this);
    resultModel->moveField = [this](int field, int before) { return m_payloadEditor->moveFieldBefore(field, before); };
    m_resultModel = resultModel;
    m_resultModel->setHorizontalHeaderLabels({AppI18n::text("字段"), AppI18n::text("类型"), AppI18n::text("整帧字节"),
                                              QStringLiteral("HEX"), AppI18n::text("解析值"), AppI18n::text("状态")});
    m_resultTable = new FieldResultTable(listPanel);
    m_resultTable->setObjectName(QStringLiteral("protocolTemplateResultsTable"));
    m_resultTable->setModel(m_resultModel);
    m_resultTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_resultTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_resultTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_resultTable->setDragDropMode(QAbstractItemView::InternalMove);
    m_resultTable->setDragDropOverwriteMode(false);
    m_resultTable->setDefaultDropAction(Qt::MoveAction);
    m_resultTable->setAlternatingRowColors(true);
    m_resultTable->setWordWrap(false);
    m_resultTable->setIconSize(QSize(12, 12));
    m_resultTable->verticalHeader()->hide();
    m_resultTable->verticalHeader()->setDefaultSectionSize(32);
    m_resultTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_resultTable->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_resultTable->horizontalHeader()->setStyleSheet(
        QStringLiteral("QHeaderView::section { padding-left:16px; padding-right:16px; }"));
    m_resultTable->viewport()->installEventFilter(this);
    resultsLayout->addWidget(m_resultTable, 1);
    listLayout->addWidget(resultsCard, 1);
    auto *configurationPanel = new QWidget(splitter);
    configurationPanel->setObjectName(QStringLiteral("protocolTemplateConfiguration"));
    configurationPanel->setMinimumWidth(330);
    configurationPanel->setMaximumWidth(420);
    auto *configurationLayout = new QVBoxLayout(configurationPanel);
    configurationLayout->setContentsMargins(0, 0, 0, 0);
    configurationLayout->setSpacing(10);
    auto *metadata = editor->findChild<QWidget *>(QStringLiteral("protocolGroup-metadata"));
    if (metadata) {
        editor->layout()->removeWidget(metadata);
        metadata->setParent(configurationPanel);
        configurationLayout->addWidget(metadata);
    }
    if (auto *actionBar = editor->findChild<QWidget *>(QStringLiteral("protocolTemplateActionBar"))) {
        editor->layout()->removeWidget(actionBar);
        if (metadata)
            metadata->layout()->addWidget(actionBar);
        else
            configurationLayout->addWidget(actionBar);
    }
    auto *inspectorCard = new SimpleCardWidget(configurationPanel);
    auto *inspectorLayout = new QVBoxLayout(inspectorCard);
    inspectorLayout->setContentsMargins(12, 12, 12, 12);
    inspectorLayout->setSpacing(12);
    m_formatSegment = new SegmentedWidget(inspectorCard);
    m_formatSegment->setObjectName(QStringLiteral("protocolTemplateFormatSegment"));
    m_formatSegment->addItem(QStringLiteral("binary"), AppI18n::text("二进制帧"));
    m_formatSegment->addItem(QStringLiteral("text"), AppI18n::text("文本帧"));
    m_formatSegment->setCurrentItem(QStringLiteral("binary"));
    inspectorLayout->addWidget(m_formatSegment);

    m_formatStack = new QStackedWidget(inspectorCard);
    auto *binaryPage = new QWidget(m_formatStack);
    auto *binaryPageLayout = new QVBoxLayout(binaryPage);
    binaryPageLayout->setContentsMargins(0, 0, 0, 0);
    binaryPageLayout->setSpacing(12);
    m_sectionCombo = new ComboBox(binaryPage);
    m_sectionCombo->setObjectName(QStringLiteral("protocolTemplateSectionCombo"));
    m_sectionCombo->setAccessibleName(AppI18n::text("字段"));
    for (const auto &entry : frameKinds)
        m_sectionCombo->addItem(entry.second, QIcon(), entry.first);
    m_sectionCombo->addItem(AppI18n::text("数据字段"), QIcon(), QStringLiteral("field"));
    binaryPageLayout->addWidget(m_sectionCombo);
    m_inspector = new QStackedWidget(binaryPage);
    m_editorScroll = new SingleDirectionScrollArea(Qt::Vertical, m_inspector);
    m_editorScroll->setObjectName(QStringLiteral("protocolTemplateEditorScroll"));
    m_editorScroll->enableTransparentBackground();
    m_editorScroll->setWidgetResizable(true);
    m_editorScroll->setWidget(editor);
    for (const QString &kind : {QStringLiteral("header"), QStringLiteral("length"), QStringLiteral("command"),
                                QStringLiteral("payload"), QStringLiteral("checksum"), QStringLiteral("trailer")}) {
        if (auto *group = editor->findChild<QWidget *>(QStringLiteral("protocolGroup-") + kind))
            m_frameGroups.insert(kind, group);
    }
    m_inspector->addWidget(m_editorScroll);
    auto *payloadScroll = new SingleDirectionScrollArea(Qt::Vertical, m_inspector);
    payloadScroll->enableTransparentBackground();
    payloadScroll->setWidgetResizable(true);
    if (!m_payloadEditor)
        m_payloadEditor = new ProtocolPayloadEditor;
    payloadScroll->setWidget(m_payloadEditor);
    m_inspector->addWidget(payloadScroll);
    binaryPageLayout->addWidget(m_inspector, 1);
    m_formatStack->addWidget(binaryPage);

    auto *textScroll = new SingleDirectionScrollArea(Qt::Vertical, m_formatStack);
    textScroll->enableTransparentBackground();
    textScroll->setWidgetResizable(true);
    textScroll->setWidget(createTextEditorPage(textScroll));
    m_formatStack->addWidget(textScroll);
    inspectorLayout->addWidget(m_formatStack, 1);

    auto *timestampRow = new QHBoxLayout;
    timestampRow->setContentsMargins(0, 0, 0, 0);
    timestampRow->setSpacing(6);
    auto *timestampLabel = new CaptionLabel(AppI18n::text("时间轴"), inspectorCard);
    m_timestampFieldCombo = new ComboBox(inspectorCard);
    m_timestampFieldCombo->setObjectName(QStringLiteral("protocolTimestampFieldCombo"));
    m_timestampFieldCombo->setFixedHeight(32);
    m_timestampFieldCombo->setAccessibleName(AppI18n::text("时间轴字段"));
    m_timestampFieldCombo->addItem(AppI18n::text("系统接收时间"), QIcon(), QString());
    m_timestampUnitCombo = new ComboBox(inspectorCard);
    m_timestampUnitCombo->setObjectName(QStringLiteral("protocolTimestampUnitCombo"));
    m_timestampUnitCombo->setFixedHeight(32);
    m_timestampUnitCombo->setMinimumWidth(88);
    m_timestampUnitCombo->setAccessibleName(AppI18n::text("时间轴单位"));
    m_timestampUnitCombo->addItem(QStringLiteral("ms"), QIcon(), QStringLiteral("ms"));
    m_timestampUnitCombo->addItem(QStringLiteral("s"), QIcon(), QStringLiteral("s"));
    m_timestampUnitCombo->addItem(QStringLiteral("μs"), QIcon(), QStringLiteral("us"));
    m_timestampUnitCombo->addItem(AppI18n::text("采样序号"), QIcon(), QStringLiteral("sample"));
    m_timestampUnitCombo->setEnabled(false);
    timestampRow->addWidget(timestampLabel, 0, Qt::AlignVCenter);
    timestampRow->addWidget(m_timestampFieldCombo, 1, Qt::AlignVCenter);
    timestampRow->addWidget(m_timestampUnitCombo, 0, Qt::AlignVCenter);
    inspectorLayout->addLayout(timestampRow);

    configurationLayout->addWidget(inspectorCard, 1);
    splitter->addWidget(listPanel);
    splitter->addWidget(configurationPanel);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    splitter->setSizes({790, 350});
    root->addWidget(splitter, 1);
    connect(m_formatSegment, &SegmentedWidget::currentItemChanged, this,
            [this](const QString &) { onTextConfigEdited(true); });
    connect(m_timestampFieldCombo, &ComboBox::currentIndexChanged, this, [this](int) { onTextConfigEdited(false); });
    connect(m_timestampUnitCombo, &ComboBox::currentIndexChanged, this, [this](int) { onTextConfigEdited(false); });
    connect(m_sectionCombo, &ComboBox::currentIndexChanged, this, [this](int index) {
        const QString kind = m_sectionCombo->itemData(index).toString();
        selectSection(kind, kind == QLatin1String("field") ? m_payloadEditor->selectedField() : -1);
    });
    connect(m_removeFieldButton, &PushButton::clicked, m_payloadEditor, &ProtocolPayloadEditor::removeField);
    connect(m_sampleEdit, &QPlainTextEdit::textChanged, this, [this]() {
        m_generatedSample = m_sampleEdit->toPlainText().trimmed().isEmpty();
        updatePreview();
    });
    connect(m_lastFrameButton, &PushButton::clicked, this, [this]() {
        if (!m_lastFrame.isEmpty()) {
            if (m_protocolTemplate.format == AppProtocol::FrameFormat::Text)
                setSampleHex(QString::fromUtf8(m_lastFrame));
            else
                setSampleHex(bytesToHex(m_lastFrame));
        }
    });
    connect(m_payloadEditor, &ProtocolPayloadEditor::fieldSelected, this, [this](int field) {
        selectSection(field >= 0 ? QStringLiteral("field") : QStringLiteral("header"), field);
    });
    if (m_internalPayloadEditor)
        connect(m_payloadEditor, &ProtocolPayloadEditor::changed, this, [this]() {
            m_payloadEditor->applyTo(m_protocolTemplate);
            refreshTimestampFieldOptions(m_protocolTemplate);
            if (m_timestampFieldCombo) {
                m_protocolTemplate.timestampField = m_timestampFieldCombo->currentData().toString().trimmed();
            }
            emit changed();
            refreshGeneratedSample();
            updatePreview();
        });
    connect(m_resultTable->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &index) {
                if (!m_refreshing && index.isValid() && m_protocolTemplate.format == AppProtocol::FrameFormat::Binary) {
                    const auto key = m_resultModel->index(index.row(), 0);
                    selectSection(key.data(Qt::UserRole).toString(), key.data(Qt::UserRole + 1).toInt());
                }
            });
    connect(m_structureView, &TextBrowser::anchorClicked, this, [this](const QUrl &url) {
        if (url.scheme() == QLatin1String("field"))
            selectSection(QStringLiteral("field"), url.path().toInt());
        else if (url.scheme() == QLatin1String("section"))
            selectSection(url.path());
    });
    connect(ThemeManager::instance(), &ThemeManager::themeChangedFinished, this, [this]() {
        if (isVisible() && !isMinimized())
            updatePreview();
    });
    m_protocolTemplate = AppProtocol::defaultTemplate();
    syncTextFieldsFromTemplate(m_protocolTemplate);
    generateMatchingSample();
    updateInspector();
}

QWidget *ProtocolTemplateWindow::createTextEditorPage(QWidget *parent)
{
    using namespace FluentQt;

    auto *page = new QWidget(parent);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 4, 0);
    layout->setSpacing(10);

    auto *form = new QFormLayout;
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(8);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    m_textPrefixEdit = new LineEdit(page);
    m_textPrefixEdit->setObjectName(QStringLiteral("protocolTextPrefixEdit"));
    m_textPrefixEdit->setPlaceholderText(QStringLiteral("$MOTOR,"));
    form->addRow(AppI18n::text("前缀"), m_textPrefixEdit);

    m_textDelimiterEdit = new LineEdit(page);
    m_textDelimiterEdit->setObjectName(QStringLiteral("protocolTextDelimiterEdit"));
    m_textDelimiterEdit->setText(QStringLiteral(","));
    form->addRow(AppI18n::text("分隔符"), m_textDelimiterEdit);

    m_textTerminatorCombo = new ComboBox(page);
    m_textTerminatorCombo->setObjectName(QStringLiteral("protocolTextTerminatorCombo"));
    m_textTerminatorCombo->addItem(QStringLiteral("LF / CRLF"), QIcon(), QStringLiteral("\n"));
    m_textTerminatorCombo->addItem(QStringLiteral("CRLF"), QIcon(), QStringLiteral("\r\n"));
    m_textTerminatorCombo->addItem(QStringLiteral("CR"), QIcon(), QStringLiteral("\r"));
    m_textTerminatorCombo->addItem(QStringLiteral(";"), QIcon(), QStringLiteral(";"));
    form->addRow(AppI18n::text("结束符"), m_textTerminatorCombo);

    m_textAddressColumnEdit = new LineEdit(page);
    m_textAddressColumnEdit->setObjectName(QStringLiteral("protocolTextAddressColumnEdit"));
    m_textAddressColumnEdit->setValidator(new QIntValidator(-1, 31, m_textAddressColumnEdit));
    m_textAddressColumnEdit->setText(QStringLiteral("-1"));
    m_textAddressColumnEdit->setPlaceholderText(AppI18n::text("-1 表示无地址列"));
    form->addRow(AppI18n::text("地址列"), m_textAddressColumnEdit);

    m_textChecksumCombo = new ComboBox(page);
    m_textChecksumCombo->setObjectName(QStringLiteral("protocolTextChecksumCombo"));
    m_textChecksumCombo->addItem(AppI18n::text("无校验"), QIcon(), QStringLiteral("none"));
    m_textChecksumCombo->addItem(AppI18n::text("NMEA *XX 异或"), QIcon(), QStringLiteral("nmea-xor"));
    form->addRow(AppI18n::text("校验"), m_textChecksumCombo);

    layout->addLayout(form);

    auto *fieldsHeading = new StrongBodyLabel(AppI18n::text("文本字段"), page);
    layout->addWidget(fieldsHeading);

    m_textFieldsTable = new TableWidget(page);
    m_textFieldsTable->setObjectName(QStringLiteral("protocolTextFieldsTable"));
    m_textFieldsTable->setBorderVisible(true);
    m_textFieldsTable->setBorderRadius(8);
    m_textFieldsTable->setWordWrap(false);
    m_textFieldsTable->setColumnCount(4);
    m_textFieldsTable->setHorizontalHeaderLabels(
        {AppI18n::text("字段"), AppI18n::text("列号"), AppI18n::text("倍率"), AppI18n::text("偏移")});
    auto *header = m_textFieldsTable->horizontalHeader();
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::Fixed);
    header->setSectionResizeMode(2, QHeaderView::Fixed);
    header->setSectionResizeMode(3, QHeaderView::Fixed);
    header->resizeSection(1, 52);
    header->resizeSection(2, 60);
    header->resizeSection(3, 60);
    m_textFieldsTable->verticalHeader()->hide();
    m_textFieldsTable->verticalHeader()->setDefaultSectionSize(34);
    m_textFieldsTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_textFieldsTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_textFieldsTable->setMinimumHeight(160);
    layout->addWidget(m_textFieldsTable, 1);

    auto *buttonRow = new QHBoxLayout;
    buttonRow->setSpacing(8);
    m_textAddFieldButton = new PushButton(icon(FluentIcon::Add), AppI18n::text("添加字段"), page);
    m_textAddFieldButton->setObjectName(QStringLiteral("protocolTextAddFieldButton"));
    m_textRemoveFieldButton = new PushButton(icon(FluentIcon::Delete), AppI18n::text("删除字段"), page);
    m_textRemoveFieldButton->setObjectName(QStringLiteral("protocolTextRemoveFieldButton"));
    buttonRow->addWidget(m_textAddFieldButton);
    buttonRow->addWidget(m_textRemoveFieldButton);
    buttonRow->addStretch(1);
    layout->addLayout(buttonRow);

    connect(m_textPrefixEdit, &LineEdit::textChanged, this, [this]() { onTextConfigEdited(false); });
    connect(m_textDelimiterEdit, &LineEdit::textChanged, this, [this]() { onTextConfigEdited(false); });
    connect(m_textTerminatorCombo, &ComboBox::currentIndexChanged, this, [this](int) { onTextConfigEdited(false); });
    connect(m_textAddressColumnEdit, &LineEdit::textChanged, this, [this]() { onTextConfigEdited(false); });
    connect(m_textChecksumCombo, &ComboBox::currentIndexChanged, this, [this](int) { onTextConfigEdited(false); });
    connect(m_textFieldsTable, &QTableWidget::itemChanged, this,
            [this](QTableWidgetItem *) { onTextConfigEdited(false); });
    connect(m_textAddFieldButton, &PushButton::clicked, this, &ProtocolTemplateWindow::addDefaultTextField);
    connect(m_textRemoveFieldButton, &PushButton::clicked, this, &ProtocolTemplateWindow::removeSelectedTextFields);

    return page;
}

void ProtocolTemplateWindow::syncTextFieldsFromTemplate(const AppProtocol::ProtocolTemplate &protocolTemplate)
{
    QScopedValueRollback<bool> syncGuard(m_syncingTextUi, true);
    const QString formatKey = AppProtocol::frameFormatKey(protocolTemplate.format);
    if (m_formatSegment) {
        const QSignalBlocker blocker(m_formatSegment);
        m_formatSegment->setCurrentItem(formatKey);
    }
    if (m_textPrefixEdit) {
        const QSignalBlocker blocker(m_textPrefixEdit);
        m_textPrefixEdit->setText(protocolTemplate.textPrefix);
    }
    if (m_textDelimiterEdit) {
        const QSignalBlocker blocker(m_textDelimiterEdit);
        m_textDelimiterEdit->setText(protocolTemplate.textDelimiter.isEmpty() ? QStringLiteral(",")
                                                                              : protocolTemplate.textDelimiter);
    }
    if (m_textTerminatorCombo) {
        const QSignalBlocker blocker(m_textTerminatorCombo);
        const int idx = m_textTerminatorCombo->findData(protocolTemplate.textTerminator);
        m_textTerminatorCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_textAddressColumnEdit) {
        const QSignalBlocker blocker(m_textAddressColumnEdit);
        m_textAddressColumnEdit->setText(QString::number(protocolTemplate.textAddressColumn));
    }
    if (m_textChecksumCombo) {
        const QSignalBlocker blocker(m_textChecksumCombo);
        const QString mode =
            protocolTemplate.textChecksumMode.isEmpty() ? QStringLiteral("none") : protocolTemplate.textChecksumMode;
        const int idx = m_textChecksumCombo->findData(mode);
        m_textChecksumCombo->setCurrentIndex(idx >= 0 ? idx : 0);
    }
    if (m_textFieldsTable) {
        const QSignalBlocker blocker(m_textFieldsTable);
        m_textFieldsTable->setRowCount(0);
        for (const AppProtocol::TextField &field : protocolTemplate.textFields) {
            addTextFieldRow(field);
        }
    }
    refreshTimestampFieldOptions(protocolTemplate);
    syncTimestampUnitCombo(protocolTemplate.timestampUnitSeconds);
    updateFormatModeUi();
}

void ProtocolTemplateWindow::applyTo(AppProtocol::ProtocolTemplate &protocolTemplate) const
{
    if (m_internalPayloadEditor && m_payloadEditor) {
        m_payloadEditor->applyTo(protocolTemplate);
    }
    applyTextFieldsToTemplate(&protocolTemplate);
}

void ProtocolTemplateWindow::refreshTimestampFieldOptions(const AppProtocol::ProtocolTemplate &protocolTemplate)
{
    if (!m_timestampFieldCombo) {
        return;
    }
    const QString desiredField = protocolTemplate.timestampField.trimmed();
    QStringList fieldNames;
    QSet<QString> seen;
    if (protocolTemplate.format == AppProtocol::FrameFormat::Text) {
        for (const AppProtocol::TextField &field : protocolTemplate.textFields) {
            const QString name = field.name.simplified();
            if (!name.isEmpty() && !seen.contains(name)) {
                seen.insert(name);
                fieldNames.append(name);
            }
        }
    } else {
        for (const AppPlot::BinaryField &field : protocolTemplate.payloadFields) {
            const QString name = field.name.simplified();
            if (!name.isEmpty() && !seen.contains(name)) {
                seen.insert(name);
                fieldNames.append(name);
            }
        }
    }

    const QSignalBlocker blocker(m_timestampFieldCombo);
    m_timestampFieldCombo->clear();
    m_timestampFieldCombo->addItem(AppI18n::text("系统接收时间"), QIcon(), QString());
    for (const QString &name : fieldNames) {
        m_timestampFieldCombo->addItem(name, QIcon(), name);
    }
    int matchedIndex = 0;
    if (!desiredField.isEmpty()) {
        for (int index = 1; index < m_timestampFieldCombo->count(); ++index) {
            if (m_timestampFieldCombo->itemData(index).toString().compare(desiredField, Qt::CaseInsensitive) == 0) {
                matchedIndex = index;
                break;
            }
        }
    }
    m_timestampFieldCombo->setCurrentIndex(matchedIndex);
    if (m_timestampUnitCombo) {
        m_timestampUnitCombo->setEnabled(matchedIndex > 0);
    }
}

double ProtocolTemplateWindow::currentTimestampUnitSeconds() const
{
    if (!m_timestampUnitCombo) {
        return 0.001;
    }
    const QString key = m_timestampUnitCombo->currentData().toString();
    if (key == QLatin1String("s") || key == QLatin1String("sample")) {
        return 1.0;
    }
    if (key == QLatin1String("us")) {
        return 0.000001;
    }
    return 0.001;
}

void ProtocolTemplateWindow::syncTimestampUnitCombo(double unitSeconds)
{
    if (!m_timestampUnitCombo) {
        return;
    }
    const double normalized = (std::isfinite(unitSeconds) && unitSeconds > 0.0) ? unitSeconds : 0.001;
    if (m_timestampUnitCombo->currentIndex() >= 0 && qFuzzyCompare(currentTimestampUnitSeconds(), normalized)) {
        return;
    }
    QString targetKey = QStringLiteral("ms");
    if (qFuzzyCompare(normalized, 1.0)) {
        targetKey = QStringLiteral("s");
    } else if (qFuzzyCompare(normalized, 0.000001)) {
        targetKey = QStringLiteral("us");
    }
    const QSignalBlocker blocker(m_timestampUnitCombo);
    const int idx = m_timestampUnitCombo->findData(targetKey);
    m_timestampUnitCombo->setCurrentIndex(idx >= 0 ? idx : 0);
}

void ProtocolTemplateWindow::applyTextFieldsToTemplate(AppProtocol::ProtocolTemplate *protocolTemplate) const
{
    if (!protocolTemplate) {
        return;
    }
    const QString formatKey = m_formatSegment ? m_formatSegment->currentItem() : QStringLiteral("binary");
    protocolTemplate->format = AppProtocol::frameFormatFromKey(formatKey);
    if (m_textPrefixEdit) {
        protocolTemplate->textPrefix = m_textPrefixEdit->text();
    }
    if (m_textDelimiterEdit) {
        protocolTemplate->textDelimiter = m_textDelimiterEdit->text();
    }
    if (m_textTerminatorCombo) {
        const QString term = m_textTerminatorCombo->currentData().toString();
        protocolTemplate->textTerminator = term.isEmpty() ? QStringLiteral("\n") : term;
    }
    if (m_textAddressColumnEdit) {
        bool ok = false;
        const int col = m_textAddressColumnEdit->text().trimmed().toInt(&ok);
        protocolTemplate->textAddressColumn = ok ? qBound(-1, col, 31) : -1;
    }
    if (m_textChecksumCombo) {
        const QString mode = m_textChecksumCombo->currentData().toString();
        protocolTemplate->textChecksumMode = mode.isEmpty() ? QStringLiteral("none") : mode;
    }
    if (m_textFieldsTable) {
        protocolTemplate->textFields.clear();
        for (int row = 0; row < m_textFieldsTable->rowCount(); ++row) {
            AppProtocol::TextField field;
            auto *nameItem = m_textFieldsTable->item(row, 0);
            auto *colItem = m_textFieldsTable->item(row, 1);
            auto *scaleItem = m_textFieldsTable->item(row, 2);
            auto *addItem = m_textFieldsTable->item(row, 3);
            field.name = nameItem ? nameItem->text().simplified() : QString();
            bool colOk = false;
            const int column = colItem ? colItem->text().trimmed().toInt(&colOk) : -1;
            field.column = colOk ? column : -1;
            bool scaleOk = false;
            const double scale = scaleItem ? scaleItem->text().trimmed().toDouble(&scaleOk) : 1.0;
            field.scale = (scaleOk && std::isfinite(scale)) ? scale : 1.0;
            bool addOk = false;
            const double add = addItem ? addItem->text().trimmed().toDouble(&addOk) : 0.0;
            field.add = (addOk && std::isfinite(add)) ? add : 0.0;
            protocolTemplate->textFields.append(field);
        }
    }
    if (m_timestampFieldCombo) {
        protocolTemplate->timestampField = m_timestampFieldCombo->currentData().toString().trimmed();
    }
    if (m_timestampUnitCombo) {
        protocolTemplate->timestampUnitSeconds = currentTimestampUnitSeconds();
    }
}

void ProtocolTemplateWindow::updateFormatModeUi()
{
    const bool isText = m_formatSegment && AppProtocol::frameFormatFromKey(m_formatSegment->currentItem()) ==
                                               AppProtocol::FrameFormat::Text;
    if (m_formatStack) {
        m_formatStack->setCurrentIndex(isText ? 1 : 0);
    }
    if (m_sampleHeading) {
        m_sampleHeading->setText(isText ? AppI18n::text("样例帧文本") : AppI18n::text("样例帧 HEX"));
    }
    if (m_sampleEdit) {
        m_sampleEdit->setPlaceholderText(
            isText ? AppI18n::text("自动样例随配置更新；粘贴文本帧后保留，清空可恢复自动生成")
                   : AppI18n::text("自动样例随配置更新；粘贴 HEX 后保留，清空可恢复自动生成"));
    }
    if (m_binaryFieldBar) {
        m_binaryFieldBar->setVisible(!isText);
    }
    if (m_positionHint) {
        m_positionHint->setVisible(!isText);
    }
    if (m_textRemoveFieldButton && m_textFieldsTable) {
        m_textRemoveFieldButton->setEnabled(m_textFieldsTable->rowCount() > 0);
    }
    if (m_textAddFieldButton && m_textFieldsTable) {
        m_textAddFieldButton->setEnabled(m_textFieldsTable->rowCount() < AppPlot::MaximumChannels);
    }
}

void ProtocolTemplateWindow::onTextConfigEdited(bool formatSwitched)
{
    if (m_syncingTextUi) {
        return;
    }
    QScopedValueRollback<bool> editGuard(m_inTextConfigEdit, true);
    const AppProtocol::FrameFormat previousFormat = m_protocolTemplate.format;
    applyTextFieldsToTemplate(&m_protocolTemplate);
    refreshTimestampFieldOptions(m_protocolTemplate);
    if (m_timestampFieldCombo) {
        m_protocolTemplate.timestampField = m_timestampFieldCombo->currentData().toString().trimmed();
    }
    if (m_timestampUnitCombo) {
        m_timestampUnitCombo->setEnabled(!m_protocolTemplate.timestampField.isEmpty());
    }
    const bool formatChanged = formatSwitched && (previousFormat != m_protocolTemplate.format);
    updateFormatModeUi();
    if (formatChanged) {
        m_generatedSample = true;
    }
    emit textConfigChanged();
    emit changed();
    if (m_generatedSample) {
        generateMatchingSample();
    } else {
        updatePreview();
    }
}

void ProtocolTemplateWindow::addTextFieldRow(const AppProtocol::TextField &field)
{
    if (!m_textFieldsTable) {
        return;
    }
    const int row = m_textFieldsTable->rowCount();
    m_textFieldsTable->insertRow(row);
    m_textFieldsTable->setItem(row, 0, new QTableWidgetItem(field.name));
    m_textFieldsTable->setItem(row, 1, new QTableWidgetItem(QString::number(field.column)));
    m_textFieldsTable->setItem(row, 2, new QTableWidgetItem(QString::number(field.scale, 'g', 12)));
    m_textFieldsTable->setItem(row, 3, new QTableWidgetItem(QString::number(field.add, 'g', 12)));
}

void ProtocolTemplateWindow::addDefaultTextField()
{
    if (!m_textFieldsTable || m_textFieldsTable->rowCount() >= AppPlot::MaximumChannels) {
        return;
    }
    QSet<int> usedColumns;
    bool addrOk = false;
    const int addrCol = m_textAddressColumnEdit ? m_textAddressColumnEdit->text().trimmed().toInt(&addrOk) : -1;
    if (addrOk && addrCol >= 0) {
        usedColumns.insert(addrCol);
    }
    for (int row = 0; row < m_textFieldsTable->rowCount(); ++row) {
        bool ok = false;
        const int col = m_textFieldsTable->item(row, 1)->text().trimmed().toInt(&ok);
        if (ok && col >= 0) {
            usedColumns.insert(col);
        }
    }
    int nextColumn = 0;
    while (usedColumns.contains(nextColumn)) {
        ++nextColumn;
    }
    AppProtocol::TextField field;
    field.name = QStringLiteral("field_%1").arg(m_textFieldsTable->rowCount() + 1);
    field.column = nextColumn;
    field.scale = 1.0;
    field.add = 0.0;
    {
        const QSignalBlocker blocker(m_textFieldsTable);
        addTextFieldRow(field);
    }
    m_textFieldsTable->selectRow(m_textFieldsTable->rowCount() - 1);
    onTextConfigEdited(false);
}

void ProtocolTemplateWindow::removeSelectedTextFields()
{
    if (!m_textFieldsTable || m_textFieldsTable->rowCount() == 0) {
        return;
    }
    QModelIndexList rows = m_textFieldsTable->selectionModel()->selectedRows();
    {
        const QSignalBlocker blocker(m_textFieldsTable);
        if (!rows.isEmpty()) {
            std::sort(rows.begin(), rows.end(),
                      [](const QModelIndex &left, const QModelIndex &right) { return left.row() > right.row(); });
            for (const QModelIndex &index : rows) {
                m_textFieldsTable->removeRow(index.row());
            }
        } else if (m_textFieldsTable->currentRow() >= 0) {
            m_textFieldsTable->removeRow(m_textFieldsTable->currentRow());
        } else {
            m_textFieldsTable->removeRow(m_textFieldsTable->rowCount() - 1);
        }
    }
    onTextConfigEdited(false);
}

void ProtocolTemplateWindow::setProtocolTemplate(const AppProtocol::ProtocolTemplate &protocolTemplate)
{
    const bool changedName = m_protocolTemplate.name != protocolTemplate.name;
    m_protocolTemplate = protocolTemplate;
    if (m_internalPayloadEditor)
        m_payloadEditor->setProtocolTemplate(protocolTemplate);
    m_payloadEditor->setPayloadOffset(protocolTemplate.payloadOffset);
    if (!m_inTextConfigEdit)
        syncTextFieldsFromTemplate(protocolTemplate);
    else
        updateFormatModeUi();
    if (changedName && !isVisible()) {
        m_selectedKind = protocolTemplate.payloadFields.isEmpty() ? QStringLiteral("header") : QStringLiteral("field");
        m_selectedField = protocolTemplate.payloadFields.isEmpty() ? -1 : 0;
        updateInspector();
    } else if (m_selectedKind == QLatin1String("field") && m_selectedField >= protocolTemplate.payloadFields.size()) {
        m_selectedKind = protocolTemplate.payloadFields.isEmpty() ? QStringLiteral("header") : QStringLiteral("field");
        m_selectedField =
            protocolTemplate.payloadFields.isEmpty() ? -1 : int(protocolTemplate.payloadFields.size()) - 1;
        updateInspector();
    }
    m_templateTitle->setText(AppI18n::text("协议结构与样例解析") + QStringLiteral(" · ") + protocolTemplate.name);
    if (isVisible() && !isMinimized())
        updatePreview();
}
void ProtocolTemplateWindow::setConfigurationError(const QString &error)
{
    if (m_configurationError == error)
        return;
    m_configurationError = error;
    if (isVisible() && !isMinimized())
        updatePreview();
}
void ProtocolTemplateWindow::setSampleHex(const QString &hex)
{
    m_generatedSample = hex.trimmed().isEmpty();
    const QSignalBlocker blocker(m_sampleEdit);
    m_sampleEdit->setPlainText(hex);
    if (isVisible() && !isMinimized())
        updatePreview();
}
QString ProtocolTemplateWindow::sampleHex() const { return m_sampleEdit->toPlainText(); }
void ProtocolTemplateWindow::setLastFrame(const QByteArray &frame)
{
    m_lastFrame = frame;
    m_lastFrameButton->setEnabled(!frame.isEmpty());
}
void ProtocolTemplateWindow::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updatePreview();
    updateResultColumnWidths();
}
bool ProtocolTemplateWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::Resize) {
        const auto *resize = static_cast<QResizeEvent *>(event);
        if (resize->size().width() != resize->oldSize().width()) {
            if (m_resultTable && watched == m_resultTable->viewport())
                updateResultColumnWidths();
            else if (watched == m_structureView->viewport() && m_resultTable)
                updatePreview();
        }
    }
    return QWidget::eventFilter(watched, event);
}
void ProtocolTemplateWindow::updateResultColumnWidths()
{
    QFont hexFont = AppFontPreferences::inputMonospaceFont();
    hexFont.setPixelSize(13);
    const QFontMetrics hexMetrics(hexFont);
    const QFontMetrics headerMetrics(m_resultTable->horizontalHeader()->font());
    QList<int> widths{132, 64, 84, hexMetrics.horizontalAdvance(QStringLiteral("00 00 00 00 00 00 00 00")) + 36,
                      104, 80};
    for (int row = 0; row < m_resultModel->rowCount(); ++row)
        widths[5] =
            qMax(widths[5],
                 m_resultTable->fontMetrics().horizontalAdvance(m_resultModel->index(row, 5).data().toString()) + 48);
    int total = 0;
    for (int column = 0; column < widths.size(); ++column) {
        widths[column] =
            qMax(widths[column],
                 headerMetrics.horizontalAdvance(m_resultModel->headerData(column, Qt::Horizontal).toString()) + 32);
        total += widths[column];
    }
    // Share extra room between the information columns instead of stretching only the field name.
    const int extra = qMax(0, m_resultTable->viewport()->width() - total);
    widths[0] += extra * 3 / 10;
    widths[3] += extra * 4 / 10;
    widths[4] += extra - extra * 3 / 10 - extra * 4 / 10;
    for (int column = 0; column < widths.size(); ++column)
        m_resultTable->setColumnWidth(column, widths[column]);
}
void ProtocolTemplateWindow::generateMatchingSample()
{
    m_generatedSample = true;
    const auto frame = AppProtocol::exampleFrame(m_protocolTemplate);
    const QSignalBlocker blocker(m_sampleEdit);
    if (m_protocolTemplate.format == AppProtocol::FrameFormat::Text)
        m_sampleEdit->setPlainText(QString::fromUtf8(frame));
    else
        m_sampleEdit->setPlainText(bytesToHex(frame));
    updatePreview();
}
void ProtocolTemplateWindow::refreshGeneratedSample()
{
    if (m_generatedSample)
        generateMatchingSample();
}
void ProtocolTemplateWindow::selectSection(const QString &kind, int field)
{
    if (m_refreshing)
        return;
    m_selectedKind = kind;
    m_selectedField = field;
    updateInspector();
    updatePreview();
}
void ProtocolTemplateWindow::updateInspector()
{
    const QSignalBlocker blocker(m_payloadEditor);
    const QSignalBlocker sectionBlocker(m_sectionCombo);
    m_sectionCombo->setCurrentIndex(m_sectionCombo->findData(m_selectedKind));
    if (m_selectedKind == QLatin1String("field") || m_selectedKind == QLatin1String("address")) {
        m_inspector->setCurrentIndex(1);
        if (m_selectedKind == QLatin1String("address"))
            m_payloadEditor->setAddressEditing(true);
        else
            m_payloadEditor->selectPayloadField(m_selectedField);
    } else {
        for (auto it = m_frameGroups.begin(); it != m_frameGroups.end(); ++it)
            it.value()->setVisible(it.key() == m_selectedKind);
        m_inspector->setCurrentWidget(m_editorScroll);
    }
    m_removeFieldButton->setEnabled(m_selectedKind == QLatin1String("field") && m_selectedField >= 0);
}

void ProtocolTemplateWindow::updatePreview()
{
    if (m_refreshing)
        return;
    if (m_protocolTemplate.format == AppProtocol::FrameFormat::Text) {
        updateTextPreview();
        return;
    }
    m_refreshing = true;
    m_resultModel->setHorizontalHeaderLabels({AppI18n::text("字段"), AppI18n::text("类型"), AppI18n::text("整帧字节"),
                                              QStringLiteral("HEX"), AppI18n::text("解析值"), AppI18n::text("状态")});
    for (auto *button : m_addFieldButtons)
        button->setEnabled(m_protocolTemplate.payloadFields.size() < AppPlot::MaximumChannels);
    const auto sample = parseHexPayload(m_sampleEdit->toPlainText());
    const QString configurationError = m_configurationError.isEmpty()
                                           ? AppProtocol::payloadConfigurationError(m_protocolTemplate)
                                           : m_configurationError;
    m_createPlotButton->setEnabled(configurationError.isEmpty() && !m_protocolTemplate.payloadFields.isEmpty());
    if (!sample.ok || !configurationError.isEmpty()) {
        m_resultModel->setRowCount(0);
        const QString error =
            !configurationError.isEmpty()
                ? configurationError
                : AppI18n::text("样例 HEX 无效：%1，位置 %2").arg(sample.errorMessage).arg(sample.errorOffset + 1);
        m_validationLabel->setText(error);
        m_validationLabel->setTextColor(QColor(180, 62, 35), QColor(255, 150, 126));
        m_parseStatusLabel->setText(error);
        m_structureView->clear();
        m_structureView->setFixedHeight(88);
        m_refreshing = false;
        return;
    }
    const QByteArray frame = sample.bytes;
    const auto result = AppProtocol::parseFrame(frame, m_protocolTemplate);
    const auto layout = AppProtocol::frameLayout(frame, m_protocolTemplate);
    const int checksumSize = AppProtocol::checksumSize(m_protocolTemplate);
    const bool valid = result.ok && (!result.checksumChecked || result.checksumValid);
    const qint64 required = AppProtocol::requiredPayloadBytes(m_protocolTemplate);
    const bool fieldsFit = result.ok && result.payload.size() >= required;
    QString validation;
    if (!valid)
        validation = result.ok ? AppI18n::text("样例校验失败，请检查校验设置或重新生成样例。") : result.errorMessage;
    else if (!fieldsFit)
        validation =
            AppI18n::text("样例载荷不足：当前 %1 B，数据字段至少需要 %2 B。").arg(result.payload.size()).arg(required);
    else
        validation = AppI18n::text("样例解析通过 · %1 B 载荷 · %2 个数据字段")
                         .arg(result.payload.size())
                         .arg(m_protocolTemplate.payloadFields.size());
    m_validationLabel->setText(validation);
    m_validationLabel->setTextColor(valid && fieldsFit ? QColor(33, 117, 66) : QColor(180, 62, 35),
                                    valid && fieldsFit ? QColor(128, 217, 162) : QColor(255, 150, 126));
    m_parseStatusLabel->setText(result.ok
                                    ? AppI18n::text("整帧 %1 B · 载荷从字节 %2 开始 · %3")
                                          .arg(result.frameLength)
                                          .arg(m_protocolTemplate.payloadOffset)
                                          .arg(result.checksumChecked ? result.checksumValid ? AppI18n::text("校验正确")
                                                                                             : AppI18n::text("校验错误")
                                                                      : AppI18n::text("无校验"))
                                    : result.errorMessage);
    const auto samples =
        valid ? AppPlot::extractSamples(AppProtocol::payloadParserConfig(m_protocolTemplate), {}, frame, result.payload)
              : QVector<AppPlot::PlotSample>();
    const auto values = samples.isEmpty() ? AppPlot::PlotSample() : samples.first();
    QVector<FieldRow> rows;
    const auto rawBytes = [&frame](int offset, int count) {
        return offset >= 0 && offset < frame.size() ? bytesToHex(frame.mid(offset, qMax(0, count))) : QString();
    };
    const auto addFrameRow = [&](const QString &kind, const QString &name, int offset, int size, const QString &value) {
        if (size <= 0)
            return;
        FieldRow row;
        row.kind = kind;
        row.name = name;
        row.type = QStringLiteral("%1 B").arg(size);
        row.offset = offset;
        row.size = size;
        row.raw = rawBytes(offset, size);
        row.value = value;
        row.warning = offset < 0 || offset > frame.size() - size;
        row.status = row.warning ? AppI18n::text("样例不足") : AppI18n::text("已识别");
        if ((kind == QLatin1String("header") && !frame.startsWith(m_protocolTemplate.header)) ||
            (kind == QLatin1String("trailer") && !row.warning &&
             frame.mid(offset, size) != m_protocolTemplate.trailer)) {
            row.warning = true;
            row.status = AppI18n::text("不匹配");
        }
        rows.append(row);
    };
    addFrameRow(QStringLiteral("header"), AppI18n::text("帧头"), 0, m_protocolTemplate.header.size(),
                AppI18n::text("固定字节"));
    addFrameRow(QStringLiteral("length"), AppI18n::text("长度"), m_protocolTemplate.lengthOffset,
                m_protocolTemplate.lengthSize, QString::number(layout.lengthValue));
    addFrameRow(QStringLiteral("address"), AppI18n::text("设备地址"), m_protocolTemplate.addressOffset,
                m_protocolTemplate.addressSize,
                rawBytes(m_protocolTemplate.addressOffset, m_protocolTemplate.addressSize));
    addFrameRow(QStringLiteral("command"), AppI18n::text("命令"), m_protocolTemplate.commandOffset,
                m_protocolTemplate.commandSize, bytesToHex(result.command));
    if (m_protocolTemplate.payloadFields.isEmpty())
        addFrameRow(QStringLiteral("payload"), AppI18n::text("载荷"), m_protocolTemplate.payloadOffset,
                    int(qMax<qint64>(0, layout.payloadLength)), bytesToHex(result.payload));
    for (int index = 0; index < m_protocolTemplate.payloadFields.size(); ++index) {
        const auto &field = m_protocolTemplate.payloadFields.at(index);
        FieldRow row;
        row.kind = QStringLiteral("field");
        row.field = index;
        row.name = field.name;
        row.type = AppPlot::binaryTypeKey(field.type);
        row.offset = m_protocolTemplate.payloadOffset + field.byteOffset;
        row.size = AppPlot::binaryTypeSize(field.type);
        const int available = qMax(0, qMin(row.size, int(result.payload.size()) - field.byteOffset));
        row.raw = bytesToHex(result.payload.mid(field.byteOffset, available));
        const auto value =
            std::find_if(values.cbegin(), values.cend(), [&field](const auto &v) { return v.name == field.name; });
        if (!valid) {
            row.value = AppI18n::text("无法解析");
            row.status = AppI18n::text("帧无效");
            row.warning = true;
        } else if (available < row.size) {
            row.value = AppI18n::text("无法解析");
            row.status = AppI18n::text("缺少 %1 B").arg(row.size - available);
            row.warning = true;
        } else if (value == values.cend() || !std::isfinite(value->value)) {
            row.value = AppI18n::text("无法解析");
            row.status = AppI18n::text("数值无效");
            row.warning = true;
        } else {
            row.value = QString::number(value->value, 'g', 12);
            row.status = AppI18n::text("已解析");
        }
        rows.append(row);
    }
    addFrameRow(QStringLiteral("checksum"), AppI18n::text("校验"), int(qMax<qint64>(0, layout.checksumOffset)),
                checksumSize,
                result.checksumChecked ? result.checksumValid ? AppI18n::text("正确") : AppI18n::text("错误")
                                       : AppI18n::text("无法解析"));
    if (checksumSize > 0 && result.checksumChecked && valid)
        rows.last().status = AppI18n::text("已校验");
    if (checksumSize > 0 && !rows.isEmpty() && rows.last().kind == QLatin1String("checksum") && !valid) {
        rows.last().warning = true;
        rows.last().status = result.checksumChecked ? AppI18n::text("校验错误") : AppI18n::text("无法校验");
    }
    if (checksumSize > 0 && result.checksumChecked && !rows.isEmpty()) {
        const int start = m_protocolTemplate.checksumStart;
        const int end = int(layout.checksumOffset);
        const auto checksum = AppChecksum::calculate(
            frame.mid(start, end - start), m_protocolTemplate.checksumAlgorithm, m_protocolTemplate.checksumByteOrder);
        rows.last().details = AppI18n::text("预期 %1").arg(bytesToHex(checksum.bytes)) + QStringLiteral(" · ") +
                              AppI18n::text("覆盖 %1").arg(byteRange(start, end - start));
    }
    addFrameRow(QStringLiteral("trailer"), AppI18n::text("帧尾"), int(qMax<qint64>(0, layout.trailerOffset)),
                m_protocolTemplate.trailer.size(), AppI18n::text("固定字节"));
    std::stable_sort(rows.begin(), rows.end(), [](const auto &a, const auto &b) { return a.offset < b.offset; });
    // Keep indexes and accessibility cells alive while selection callbacks run.
    // Rebuilding the model here can invalidate a native selection query in progress.
    m_resultModel->setRowCount(rows.size());
    int selectedRow = -1;
    for (int index = 0; index < rows.size(); ++index) {
        const auto &row = rows.at(index);
        QList<QStandardItem *> items;
        const QStringList texts{row.name, row.type, byteRange(row.offset, row.size), row.raw, row.value, row.status};
        for (int column = 0; column < texts.size(); ++column) {
            auto *item = m_resultModel->item(index, column);
            if (!item) {
                item = new QStandardItem;
                m_resultModel->setItem(index, column, item);
            }
            item->setText(texts.at(column));
            item->setToolTip(texts.at(column));
            item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled |
                           (row.kind == QLatin1String("field") ? Qt::ItemIsDragEnabled : Qt::NoItemFlags));
            item->setData(QVariant(), Qt::ForegroundRole);
            if (column == 2 || column == 3) {
                QFont font = AppFontPreferences::inputMonospaceFont();
                font.setPixelSize(13);
                item->setFont(font);
            }
            items.append(item);
        }
        items.first()->setData(row.kind, Qt::UserRole);
        items.first()->setData(row.field, Qt::UserRole + 1);
        const QColor color(rowColor(row.kind, row.field));
        QPixmap swatch(12, 12);
        swatch.fill(color);
        if (row.kind == QLatin1String("field")) {
            QPainter painter(&swatch);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(QStringLiteral("#617d80")));
            for (int y : {2, 5, 8})
                for (int x : {3, 7})
                    painter.drawEllipse(QRect(x, y, 2, 2));
        }
        items.first()->setIcon(QIcon(swatch));
        items.at(3)->setBackground(color);
        items.at(3)->setForeground(QColor(QStringLiteral("#243740")));
        if (!row.details.isEmpty())
            items.at(4)->setToolTip(row.value + QLatin1Char('\n') + row.details);
        if (row.warning)
            items.last()->setForeground(FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark
                                            ? QColor(255, 150, 126)
                                            : QColor(180, 62, 35));
        if (row.kind == m_selectedKind && (row.kind != QLatin1String("field") || row.field == m_selectedField))
            selectedRow = index;
    }
    if (selectedRow >= 0 && (m_resultTable->currentIndex().row() != selectedRow ||
                             !m_resultTable->selectionModel()->isRowSelected(selectedRow)))
        m_resultTable->selectRow(selectedRow);
    else if (selectedRow < 0)
        m_resultTable->setCurrentIndex(QModelIndex());
    const auto ownerAt = [&rows, &layout](int byte) {
        const FieldRow *owner = nullptr;
        for (const auto &row : rows)
            if (byte >= row.offset && byte < row.offset + row.size) {
                if (row.kind == QLatin1String("field") && byte >= layout.checksumOffset)
                    continue;
                if (!owner || row.kind == QLatin1String("field") || row.kind == QLatin1String("address"))
                    owner = &row;
            }
        return owner;
    };
    const auto targetFor = [](const FieldRow *owner) {
        return owner ? owner->kind == QLatin1String("field") ? QStringLiteral("field:%1").arg(owner->field)
                                                             : QStringLiteral("section:") + owner->kind
                     : QStringLiteral("section:payload");
    };
    const int cellWidth = qMax(56, m_structureView->fontMetrics().horizontalAdvance(QStringLiteral("000")) + 16);
    const int availableWidth = qMax(cellWidth, m_structureView->viewport()->width() - 16);
    const int columns = qBound(8, availableWidth / (cellWidth + 3), 32);
    QFont labelFont = font();
    labelFont.setPixelSize(12);
    const QFontMetrics labelMetrics(labelFont);
    const int visibleBytes = qMin<qsizetype>(frame.size(), 1024);
    QString html = QStringLiteral("<table width='%1' cellspacing='3' cellpadding='4'>")
                       .arg(qMin(columns, visibleBytes) * (cellWidth + 3));
    for (int start = 0; start < visibleBytes; start += columns) {
        const int end = qMin(start + columns, visibleBytes);
        html += QStringLiteral("<tr>");
        for (int byte = start; byte < end;) {
            const auto *owner = ownerAt(byte);
            int next = byte + 1;
            while (next < end && ownerAt(next) == owner)
                ++next;
            const auto label = owner ? owner->name : AppI18n::text("其他");
            const auto shortLabel = labelMetrics.elidedText(label, Qt::ElideRight, (next - byte) * cellWidth - 8);
            html += QStringLiteral("<td colspan='%1' align='center' bgcolor='%2'><nobr><a href='%3' "
                                   "title='%4' style=\"text-decoration:none;color:#243740;"
                                   "font-family:'%6';font-size:12px;\">%5</a></nobr></td>")
                        .arg(next - byte)
                        .arg(owner ? rowColor(owner->kind, owner->field) : QStringLiteral("#eeeeee"), targetFor(owner),
                             label.toHtmlEscaped(), shortLabel.toHtmlEscaped(), labelFont.family().toHtmlEscaped());
            byte = next;
        }
        html += QStringLiteral("</tr><tr>");
        for (int byte = start; byte < end; ++byte) {
            const auto *owner = ownerAt(byte);
            const bool selected = owner && owner->kind == m_selectedKind &&
                                  (owner->kind != QLatin1String("field") || owner->field == m_selectedField);
            const auto byteText =
                QStringLiteral("%1").arg(static_cast<uchar>(frame.at(byte)), 2, 16, QLatin1Char('0')).toUpper();
            html += QStringLiteral(
                        "<td width='%6' align='center' bgcolor='%1' style='border:%2px solid #009faa;'><a href='%3' "
                        "style='text-decoration:none;color:#243740;'><small>%4</small><br/><b>%5</b></a></td>")
                        .arg(owner ? rowColor(owner->kind, owner->field) : QStringLiteral("#eeeeee"))
                        .arg(selected ? 2 : 0)
                        .arg(targetFor(owner), QString::number(byte), byteText)
                        .arg(cellWidth);
        }
        if (end - start < columns && start > 0)
            html += QStringLiteral("<td colspan='%1'></td>").arg(columns - (end - start));
        html += QStringLiteral("</tr>");
    }
    html += QStringLiteral("</table>");
    m_structureView->setHtml(html);
    const int documentHeight = int(std::ceil(m_structureView->document()->size().height()));
    const int viewportMargins = m_structureView->height() - m_structureView->viewport()->height();
    m_structureView->setFixedHeight(qBound(88, documentHeight + viewportMargins, 240));
    m_refreshing = false;
}

void ProtocolTemplateWindow::updateTextPreview()
{
    QScopedValueRollback<bool> refreshingGuard(m_refreshing, true);
    m_resultModel->setHorizontalHeaderLabels({AppI18n::text("字段"), AppI18n::text("类型"), AppI18n::text("列号"),
                                              AppI18n::text("原文"), AppI18n::text("解析值"), AppI18n::text("状态")});

    const QString configurationError = m_configurationError.isEmpty()
                                           ? AppProtocol::payloadConfigurationError(m_protocolTemplate)
                                           : m_configurationError;
    m_createPlotButton->setEnabled(configurationError.isEmpty() && !m_protocolTemplate.textFields.isEmpty());
    if (!configurationError.isEmpty()) {
        m_resultModel->setRowCount(0);
        m_validationLabel->setText(configurationError);
        m_validationLabel->setTextColor(QColor(180, 62, 35), QColor(255, 150, 126));
        m_parseStatusLabel->setText(configurationError);
        m_structureView->clear();
        m_structureView->setFixedHeight(88);
        return;
    }

    QString sampleText = m_sampleEdit->toPlainText();
    if (sampleText.trimmed().isEmpty()) {
        m_resultModel->setRowCount(0);
        const QString error = AppI18n::text("请输入文本帧样例或清空以自动生成");
        m_validationLabel->setText(error);
        m_validationLabel->setTextColor(QColor(180, 62, 35), QColor(255, 150, 126));
        m_parseStatusLabel->setText(error);
        m_structureView->clear();
        m_structureView->setFixedHeight(88);
        return;
    }
    if (m_protocolTemplate.textTerminator == QStringLiteral("\r\n")) {
        sampleText.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        sampleText.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));
    } else if (m_protocolTemplate.textTerminator == QStringLiteral("\r")) {
        sampleText.replace(QLatin1Char('\n'), QLatin1Char('\r'));
    }
    const QByteArray frame = sampleText.toUtf8();
    const auto result = AppProtocol::parseFrame(frame, m_protocolTemplate);
    const bool valid = result.ok && (!result.checksumChecked || result.checksumValid);
    const QString address = valid ? AppProtocol::extractTextAddress(frame, m_protocolTemplate) : QString();
    const AppPlot::PlotSample values =
        valid ? AppProtocol::extractTextFieldSamples(m_protocolTemplate, result.payload) : AppPlot::PlotSample();
    const QString delimiter =
        m_protocolTemplate.textDelimiter.isEmpty() ? QStringLiteral(",") : m_protocolTemplate.textDelimiter;
    const QString payloadText = QString::fromUtf8(result.payload);
    const QStringList tokens = payloadText.isEmpty() ? QStringList() : payloadText.split(delimiter, Qt::KeepEmptyParts);

    bool allFieldsResolved = valid;
    for (const auto &field : m_protocolTemplate.textFields) {
        const auto it =
            std::find_if(values.cbegin(), values.cend(), [&field](const auto &v) { return v.name == field.name; });
        if (it == values.cend() || !std::isfinite(it->value)) {
            allFieldsResolved = false;
            break;
        }
    }
    QString validation;
    if (!valid) {
        validation = result.ok ? AppI18n::text("样例校验失败，请检查校验设置或重新生成样例。") : result.errorMessage;
    } else if (!allFieldsResolved) {
        validation = AppI18n::text("样例列数或数值不完整，请检查列号设置。");
    } else {
        validation = AppI18n::text("样例解析通过 · %1 列 · %2 个数据字段")
                         .arg(tokens.size())
                         .arg(m_protocolTemplate.textFields.size());
    }
    m_validationLabel->setText(validation);
    m_validationLabel->setTextColor(allFieldsResolved ? QColor(33, 117, 66) : QColor(180, 62, 35),
                                    allFieldsResolved ? QColor(128, 217, 162) : QColor(255, 150, 126));
    m_parseStatusLabel->setText(
        result.ok ? (!result.summary.isEmpty()
                         ? result.summary
                         : AppI18n::text("整帧 %1 B · %2")
                               .arg(result.frameLength)
                               .arg(result.checksumChecked
                                        ? (result.checksumValid ? AppI18n::text("校验正确") : AppI18n::text("校验错误"))
                                        : AppI18n::text("无校验")))
                  : result.errorMessage);

    struct TextResultRow
    {
        QString kind, name, type, columnText, raw, value, status;
        int field = -1;
        bool warning = false;
    };
    QVector<TextResultRow> rows;
    if (!m_protocolTemplate.textPrefix.isEmpty()) {
        TextResultRow row;
        row.kind = QStringLiteral("header");
        row.name = AppI18n::text("前缀");
        row.type = AppI18n::text("文本");
        row.columnText = QStringLiteral("—");
        row.raw = m_protocolTemplate.textPrefix;
        row.value = AppI18n::text("固定前缀");
        row.warning = !frame.startsWith(m_protocolTemplate.textPrefix.toUtf8());
        row.status = row.warning ? AppI18n::text("不匹配") : AppI18n::text("已识别");
        rows.append(row);
    }
    if (m_protocolTemplate.textAddressColumn >= 0) {
        TextResultRow row;
        row.kind = QStringLiteral("address");
        row.name = AppI18n::text("设备地址");
        row.type = AppI18n::text("地址");
        row.columnText = QString::number(m_protocolTemplate.textAddressColumn);
        row.raw = m_protocolTemplate.textAddressColumn < tokens.size()
                      ? tokens.at(m_protocolTemplate.textAddressColumn).trimmed()
                      : QString();
        row.value = address;
        row.warning = !valid || address.isEmpty();
        row.status = row.warning ? AppI18n::text("列不足") : AppI18n::text("已识别");
        rows.append(row);
    }
    for (int index = 0; index < m_protocolTemplate.textFields.size(); ++index) {
        const auto &field = m_protocolTemplate.textFields.at(index);
        TextResultRow row;
        row.kind = QStringLiteral("field");
        row.field = index;
        row.name = field.name;
        row.type = QStringLiteral("Text");
        row.columnText = QString::number(field.column);
        row.raw = field.column >= 0 && field.column < tokens.size() ? tokens.at(field.column).trimmed() : QString();
        const auto value =
            std::find_if(values.cbegin(), values.cend(), [&field](const auto &v) { return v.name == field.name; });
        if (!valid) {
            row.value = AppI18n::text("无法解析");
            row.status = AppI18n::text("帧无效");
            row.warning = true;
        } else if (field.column < 0 || field.column >= tokens.size()) {
            row.value = AppI18n::text("无法解析");
            row.status = AppI18n::text("列不足");
            row.warning = true;
        } else if (value == values.cend() || !std::isfinite(value->value)) {
            row.value = AppI18n::text("无法解析");
            row.status = AppI18n::text("数值无效");
            row.warning = true;
        } else {
            row.value = QString::number(value->value, 'g', 12);
            row.status = AppI18n::text("已解析");
        }
        rows.append(row);
    }
    if (!m_protocolTemplate.textChecksumMode.isEmpty() &&
        m_protocolTemplate.textChecksumMode != QLatin1String("none")) {
        TextResultRow row;
        row.kind = QStringLiteral("checksum");
        row.name = AppI18n::text("校验");
        row.type = m_protocolTemplate.textChecksumMode;
        row.columnText = QStringLiteral("—");
        row.raw = QString::fromUtf8(result.checksum);
        row.value = result.checksumChecked ? (result.checksumValid ? AppI18n::text("正确") : AppI18n::text("错误"))
                                           : AppI18n::text("无法解析");
        row.warning = !result.checksumChecked || !result.checksumValid;
        row.status = row.warning ? AppI18n::text("校验错误") : AppI18n::text("已校验");
        rows.append(row);
    }

    m_resultModel->setRowCount(rows.size());
    for (int index = 0; index < rows.size(); ++index) {
        const auto &row = rows.at(index);
        const QStringList texts{row.name, row.type, row.columnText, row.raw, row.value, row.status};
        for (int column = 0; column < texts.size(); ++column) {
            auto *item = m_resultModel->item(index, column);
            if (!item) {
                item = new QStandardItem;
                m_resultModel->setItem(index, column, item);
            }
            item->setText(texts.at(column));
            item->setToolTip(texts.at(column));
            item->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled);
            item->setData(QVariant(), Qt::ForegroundRole);
            if (column == 2 || column == 3) {
                QFont mono = AppFontPreferences::inputMonospaceFont();
                mono.setPixelSize(13);
                item->setFont(mono);
            }
        }
        auto *firstItem = m_resultModel->item(index, 0);
        firstItem->setData(row.kind, Qt::UserRole);
        firstItem->setData(row.field, Qt::UserRole + 1);
        const QColor color(rowColor(row.kind, row.field));
        QPixmap swatch(12, 12);
        swatch.fill(color);
        firstItem->setIcon(QIcon(swatch));
        m_resultModel->item(index, 3)->setBackground(color);
        m_resultModel->item(index, 3)->setForeground(QColor(QStringLiteral("#243740")));
        if (row.warning) {
            m_resultModel->item(index, 5)->setForeground(
                FluentQt::ThemeManager::instance()->effectiveTheme() == FluentQt::Theme::Dark ? QColor(255, 150, 126)
                                                                                              : QColor(180, 62, 35));
        }
    }

    QFont labelFont = font();
    labelFont.setPixelSize(12);
    QString html = QStringLiteral("<table cellspacing='3' cellpadding='5'><tr>");
    QString valueRow = QStringLiteral("<tr>");
    auto addCell = [&](const QString &label, const QString &token, const QString &bg) {
        html += QStringLiteral(
                    "<td align='center' bgcolor='%1' style=\"color:#243740;font-family:'%2';font-size:12px;\">%3</td>")
                    .arg(bg, labelFont.family().toHtmlEscaped(), label.toHtmlEscaped());
        valueRow += QStringLiteral("<td align='center' bgcolor='%1' style='color:#243740;'><b>%2</b></td>")
                        .arg(bg, token.toHtmlEscaped());
    };
    if (!m_protocolTemplate.textPrefix.isEmpty()) {
        addCell(AppI18n::text("前缀"), m_protocolTemplate.textPrefix, rowColor(QStringLiteral("header"), -1));
    }
    for (int col = 0; col < tokens.size(); ++col) {
        QString label = AppI18n::text("列 %1").arg(col);
        QString bg = QStringLiteral("#eeeeee");
        if (col == m_protocolTemplate.textAddressColumn) {
            label = QStringLiteral("%1 (%2)").arg(AppI18n::text("地址")).arg(col);
            bg = rowColor(QStringLiteral("address"), -1);
        } else {
            for (int f = 0; f < m_protocolTemplate.textFields.size(); ++f) {
                if (m_protocolTemplate.textFields.at(f).column == col) {
                    label = QStringLiteral("%1 (%2)").arg(m_protocolTemplate.textFields.at(f).name).arg(col);
                    bg = rowColor(QStringLiteral("field"), f);
                    break;
                }
            }
        }
        addCell(label, tokens.at(col).trimmed(), bg);
    }
    if (!m_protocolTemplate.textChecksumMode.isEmpty() &&
        m_protocolTemplate.textChecksumMode != QLatin1String("none") && !result.checksum.isEmpty()) {
        addCell(AppI18n::text("校验"), QStringLiteral("*") + QString::fromUtf8(result.checksum),
                rowColor(QStringLiteral("checksum"), -1));
    }
    html += QStringLiteral("</tr>") + valueRow + QStringLiteral("</tr></table>");
    m_structureView->setHtml(html);
    const int documentHeight = int(std::ceil(m_structureView->document()->size().height()));
    const int viewportMargins = m_structureView->height() - m_structureView->viewport()->height();
    m_structureView->setFixedHeight(qBound(88, documentHeight + viewportMargins, 240));
}
