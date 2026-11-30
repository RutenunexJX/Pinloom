#include "pinloom/widgets/PinloomUiControls.h"
#include "pinloom/widgets/PinloomSettingsDialog.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QScrollArea>
#include <QScreen>
#include <QVBoxLayout>

namespace Pinloom {

namespace {

QStringList cleanedValues(const QStringList &values)
{
    QStringList cleaned;
    for (const QString &value : values) {
        const QString trimmed = value.trimmed();
        if (!trimmed.isEmpty() && !cleaned.contains(trimmed, Qt::CaseInsensitive)) {
            cleaned.append(trimmed);
        }
    }
    return cleaned;
}

QString clipPrivacyStatusText(bool automaticCapture,
                              bool sensitiveFilter,
                              const QStringList &excludedApps,
                              const QStringList &customMarkers)
{
    return QStringLiteral("Automatic clipboard history: %1; sensitive-pattern filter: %2; excluded apps: %3; custom markers: %4")
        .arg(automaticCapture ? QStringLiteral("on") : QStringLiteral("off"),
             sensitiveFilter ? QStringLiteral("on") : QStringLiteral("off"),
             QString::number(cleanedValues(excludedApps).size()),
             QString::number(cleanedValues(customMarkers).size()));
}

} // namespace

PinloomSettingsDialog::PinloomSettingsDialog(const PinloomAppSettings &settings, QWidget *parent)
    : Ui::Dialog(parent)
{
    setObjectName(QStringLiteral("pinloomSettingsDialog"));
    setProperty("pinloomRole", QStringLiteral("canvas"));
    setWindowTitle(tr("Pinloom Settings"));

    auto *root = new QVBoxLayout(this);
    auto *scroll = Ui::scrollArea(this);
    scroll->setObjectName(QStringLiteral("settingsScrollArea"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(scroll);
    content->setProperty("pinloomRole", QStringLiteral("canvas"));
    auto *sections = new QVBoxLayout(content);
    sections->setContentsMargins(0, 0, 0, 0);
    sections->setSpacing(12);
    const auto addSection = [content, sections](const QString &title, const QString &name) {
        auto *card = Ui::section(title, content);
        card->setObjectName(name);
        auto *form = new Ui::FormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        qobject_cast<QVBoxLayout *>(card->layout())->addLayout(form);
        sections->addWidget(card);
        return form;
    };
    auto *storageForm = addSection(tr("Storage and library"), QStringLiteral("settingsStorageSection"));
    auto *clipboardForm = addSection(tr("Clipboard and privacy"), QStringLiteral("settingsClipboardSection"));
    scroll->setWidget(content);
    root->addWidget(scroll, 1);

    auto *dataDirectoryRow = new QWidget(this);
    auto *dataDirectoryLayout = new QHBoxLayout(dataDirectoryRow);
    dataDirectoryLayout->setContentsMargins(0, 0, 0, 0);
    dataDirectoryEdit_ = Pinloom::Ui::lineEdit(settings.dataDirectory, dataDirectoryRow);
    dataDirectoryEdit_->setObjectName(QStringLiteral("dataDirectoryEdit"));
    dataDirectoryEdit_->setProperty("pinloomTextRole", QStringLiteral("technical"));
    auto *browseDataDirectoryButton = Pinloom::Ui::pushButton(tr("Browse"), dataDirectoryRow);
    browseDataDirectoryButton->setObjectName(QStringLiteral("browseDataDirectoryButton"));
    dataDirectoryLayout->addWidget(dataDirectoryEdit_, 1);
    dataDirectoryLayout->addWidget(browseDataDirectoryButton);
    dataDirectoryStatusLabel_ = Pinloom::Ui::label(
        tr("An empty directory receives a copy of the current data on the next Pinloom start. "
           "An existing Pinloom data directory is adopted without overwriting it. The old copy is retained. "
           "This is a local database directory. Do not let multiple computers open a live-synchronized copy."),
        this);
    dataDirectoryStatusLabel_->setObjectName(QStringLiteral("dataDirectoryStatusLabel"));
    dataDirectoryStatusLabel_->setProperty("pinloomNotice", QStringLiteral("warning"));
    dataDirectoryStatusLabel_->setWordWrap(true);


    clipMaxTemporaryClipsSpin_ = Pinloom::Ui::spinBox(this);
    clipMaxTemporaryClipsSpin_->setObjectName(QStringLiteral("clipMaxTemporaryClipsSpin"));
    clipMaxTemporaryClipsSpin_->setRange(0, 1000000);
    clipMaxTemporaryClipsSpin_->setValue(settings.clipMaxTemporaryClips);

    clipMaxTextBytesSpin_ = Pinloom::Ui::spinBox(this);
    clipMaxTextBytesSpin_->setObjectName(QStringLiteral("clipMaxTextBytesSpin"));
    clipMaxTextBytesSpin_->setRange(0, 100 * 1024 * 1024);
    clipMaxTextBytesSpin_->setValue(settings.clipMaxTextBytes);

    clipTemporaryTtlSecondsSpin_ = Pinloom::Ui::spinBox(this);
    clipTemporaryTtlSecondsSpin_->setObjectName(QStringLiteral("clipTemporaryTtlSecondsSpin"));
    clipTemporaryTtlSecondsSpin_->setRange(0, 365 * 24 * 60 * 60);
    clipTemporaryTtlSecondsSpin_->setValue(settings.clipTemporaryTtlSeconds);

    clipAutomaticCaptureCheck_ = Pinloom::Ui::checkBox(
        tr("Automatically keep temporary clipboard history"), this);
    clipAutomaticCaptureCheck_->setObjectName(QStringLiteral("clipAutomaticCaptureCheck"));
    clipAutomaticCaptureCheck_->setChecked(settings.clipAutomaticCaptureEnabled);

    clipExcludeSensitiveTextCheck_ = Pinloom::Ui::checkBox(tr("Filter common secret patterns"), this);
    clipExcludeSensitiveTextCheck_->setObjectName(QStringLiteral("clipExcludeSensitiveTextCheck"));
    clipExcludeSensitiveTextCheck_->setChecked(settings.clipExcludeSensitiveText);

    clipRestoreOriginalClipboardCheck_ = Pinloom::Ui::checkBox(tr("Restore original clipboard after inserting a Saved Clip"), this);
    clipRestoreOriginalClipboardCheck_->setObjectName(QStringLiteral("clipRestoreOriginalClipboardCheck"));
    clipRestoreOriginalClipboardCheck_->setChecked(settings.clipRestoreOriginalClipboardOnInsert);

    clipExcludedSourceAppsEdit_ = Pinloom::Ui::lineEdit(commaSeparatedText(settings.clipExcludedSourceApps), this);
    clipExcludedSourceAppsEdit_->setObjectName(QStringLiteral("clipExcludedSourceAppsEdit"));

    clipSensitiveTextMarkersEdit_ = Pinloom::Ui::lineEdit(commaSeparatedText(settings.clipSensitiveTextMarkers), this);
    clipSensitiveTextMarkersEdit_->setObjectName(QStringLiteral("clipSensitiveTextMarkersEdit"));
    clipPrivacyStatusLabel_ = Pinloom::Ui::label(
        clipPrivacyStatusText(settings.clipAutomaticCaptureEnabled,
                              settings.clipExcludeSensitiveText,
                              settings.clipExcludedSourceApps,
                              settings.clipSensitiveTextMarkers),
        this);
    clipPrivacyStatusLabel_->setObjectName(QStringLiteral("clipPrivacyStatusLabel"));
    clipPrivacyStatusLabel_->setProperty("pinloomNotice", QStringLiteral("info"));
    clipPrivacyStatusLabel_->setWordWrap(true);

    auto *buttons = new Pinloom::Ui::DialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->setObjectName(QStringLiteral("settingsButtons"));
    buttons->button(QDialogButtonBox::Ok)->setProperty(
        "pinloomControl", QStringLiteral("primary"));

    storageForm->addRow(tr("Data directory"), dataDirectoryRow);
    storageForm->addRow(tr("Data migration"), dataDirectoryStatusLabel_);
    clipboardForm->addRow(QString(), clipAutomaticCaptureCheck_);
    clipboardForm->addRow(QString(), clipExcludeSensitiveTextCheck_);
    clipboardForm->addRow(QString(), clipRestoreOriginalClipboardCheck_);
    clipboardForm->addRow(tr("Clip privacy"), clipPrivacyStatusLabel_);
    auto *advancedContent = new QWidget(content);
    advancedContent->setObjectName(QStringLiteral("settingsAdvancedContent"));
    auto *advancedForm = new Ui::FormLayout(advancedContent);
    advancedForm->setContentsMargins(12, 12, 12, 12);
    advancedForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    advancedForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
    advancedForm->addRow(tr("Clip history limit"), clipMaxTemporaryClipsSpin_);
    advancedForm->addRow(tr("Clip size limit (bytes)"), clipMaxTextBytesSpin_);
    advancedForm->addRow(tr("Clip history TTL (seconds)"), clipTemporaryTtlSecondsSpin_);
    advancedForm->addRow(tr("Clip app blacklist"), clipExcludedSourceAppsEdit_);
    advancedForm->addRow(tr("Sensitive markers"), clipSensitiveTextMarkersEdit_);
    auto *advancedToggle = Ui::pushButton(tr("Advanced clipboard limits and filters"), content);
    advancedToggle->setObjectName(QStringLiteral("settingsAdvancedToggle"));
    auto *advancedSection = Ui::collapsibleSection(advancedToggle, advancedContent, content);
    advancedSection->setObjectName(QStringLiteral("settingsAdvancedSection"));
    sections->addWidget(advancedSection);
    sections->addStretch();
    root->addWidget(buttons);
    const QSize available = screen()->availableGeometry().size() - QSize(48, 48);
    resize(QSize(800, 680).boundedTo(available));

    connect(browseDataDirectoryButton, &QPushButton::clicked, this, [this]() {
        const QString path = QFileDialog::getExistingDirectory(this,
                                                               tr("Pinloom Data Directory"),
                                                               dataDirectoryEdit_->text());
        if (!path.trimmed().isEmpty()) {
            dataDirectoryEdit_->setText(path.trimmed());
        }
    });
    const auto refreshClipPrivacyStatus = [this]() {
        clipPrivacyStatusLabel_->setText(
            clipPrivacyStatusText(clipAutomaticCaptureCheck_->isChecked(),
                                  clipExcludeSensitiveTextCheck_->isChecked(),
                                  commaSeparatedValues(clipExcludedSourceAppsEdit_->text()),
                                  commaSeparatedValues(clipSensitiveTextMarkersEdit_->text())));
    };
    connect(clipAutomaticCaptureCheck_, &QCheckBox::toggled, this, refreshClipPrivacyStatus);
    connect(clipExcludeSensitiveTextCheck_, &QCheckBox::toggled, this, refreshClipPrivacyStatus);
    connect(clipExcludedSourceAppsEdit_, &QLineEdit::textChanged, this, refreshClipPrivacyStatus);
    connect(clipSensitiveTextMarkersEdit_, &QLineEdit::textChanged, this, refreshClipPrivacyStatus);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

PinloomAppSettings PinloomSettingsDialog::settings() const
{
    PinloomAppSettings settings;
    settings.dataDirectory = dataDirectoryEdit_->text().trimmed();
    settings.clipMaxTemporaryClips = clipMaxTemporaryClipsSpin_->value();
    settings.clipMaxTextBytes = clipMaxTextBytesSpin_->value();
    settings.clipTemporaryTtlSeconds = clipTemporaryTtlSecondsSpin_->value();
    settings.clipAutomaticCaptureEnabled = clipAutomaticCaptureCheck_->isChecked();
    settings.clipExcludeSensitiveText = clipExcludeSensitiveTextCheck_->isChecked();
    settings.clipRestoreOriginalClipboardOnInsert = clipRestoreOriginalClipboardCheck_->isChecked();
    settings.clipExcludedSourceApps = commaSeparatedValues(clipExcludedSourceAppsEdit_->text());
    settings.clipSensitiveTextMarkers = commaSeparatedValues(clipSensitiveTextMarkersEdit_->text());
    return settings;
}

QStringList PinloomSettingsDialog::commaSeparatedValues(const QString &text) const
{
    return cleanedValues(text.split(QLatin1Char(','), Qt::SkipEmptyParts));
}

QString PinloomSettingsDialog::commaSeparatedText(const QStringList &values) const
{
    return cleanedValues(values).join(QStringLiteral(", "));
}

} // namespace Pinloom
