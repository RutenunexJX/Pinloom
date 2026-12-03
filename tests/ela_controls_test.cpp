#include "pinloom/widgets/PinloomUiControls.h"
#include "pinloom/core/InMemoryLibraryRepository.h"
#include "pinloom/widgets/PinloomVisualTheme.h"
#include "pinloom/widgets/AnchorCaptureDialog.h"
#include "pinloom/widgets/AnchorLibraryWindow.h"
#include "pinloom/widgets/AnchorLocatorPreviewWidget.h"
#include "pinloom/widgets/ClipCaptureDialog.h"
#include "pinloom/widgets/ClipLibraryWindow.h"
#include "pinloom/widgets/ClipTrayPresenter.h"
#include "pinloom/widgets/ManualPdfAnchorDialog.h"
#include "pinloom/widgets/PinloomCommandPanel.h"
#include "pinloom/widgets/PinloomMainWindow.h"
#include "pinloom/widgets/PinloomSettingsDialog.h"

#include <QAccessible>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QLabel>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFontInfo>
#include <QFontDatabase>
#include <QHelpEvent>
#include <QPlainTextEdit>
#include <QPainter>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QRawFont>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyle>
#include "pinloom/widgets/PinloomItemViews.h"
#include <QTest>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QVBoxLayout>

using namespace Pinloom;

class ElaControlsTest : public QObject {
    Q_OBJECT
private:
    PinloomVisualScheme scheme_ = PinloomVisualScheme::Light;
    void snapshot(QWidget &widget, const QString &name) {
        const auto directory = qEnvironmentVariable("PINLOOM_PREVIEW_DIR");
        if (directory.isEmpty()) return;
        QVERIFY(QDir().mkpath(directory));
        QVERIFY(widget.grab().save(directory + '/' + name + ".png"));
    }
private slots:
    void initTestCase() {
        QVERIFY(Ui::usesEla());
#ifdef Q_OS_WIN
        // Offscreen has no Windows system-font mapping for "Sans Serif".
        if (QGuiApplication::platformName() == QStringLiteral("offscreen")) {
            QVERIFY(QFontDatabase::families().contains(QStringLiteral("Segoe UI")));
            qApp->setFont(QFont(QStringLiteral("Segoe UI"), 9));
        }
#endif
        scheme_ = qEnvironmentVariable("PINLOOM_TEST_THEME") == "dark"
            ? PinloomVisualScheme::Dark : PinloomVisualScheme::Light;
        const auto originalFont = qApp->font();
        const auto resolvedFont = QFontInfo(originalFont).family();
        QVERIFY2(!resolvedFont.isEmpty(), "Offscreen previews require QT_QPA_FONTDIR with real text fonts");
        applyPinloomVisualTheme(*qApp, scheme_);
        QCOMPARE(QFontInfo(qApp->font()).family(), resolvedFont);
        QCOMPARE(qApp->font(), originalFont);
        QCOMPARE(qApp->property("pinloomControlBackend").toString(), QStringLiteral("ela"));
        QVERIFY(qApp->style()->objectName() != QStringLiteral("PinloomSuiteUi"));
    }
    void realControlTypesAndKeyboard() {
        QDialog dialog;
        auto *form = new QFormLayout(&dialog);
        auto *edit = Ui::lineEdit(QStringLiteral("Original"), &dialog);
        edit->setAccessibleName(QStringLiteral("Name"));
        auto *check = Ui::checkBox(QStringLiteral("&Pinned"), &dialog);
        auto *choice = Ui::comboBox(&dialog);
        choice->addItems({"Saved", "History", "Trash"});
        auto *spin = Ui::spinBox(&dialog);
        auto *decimal = Ui::doubleSpinBox(&dialog);
        auto *button = Ui::pushButton(QStringLiteral("&Run"), &dialog);
        auto *tool = Ui::toolButton(&dialog);
        tool->setText(QStringLiteral("Tools"));
        const QList<QPair<QWidget *, const char *>> controls = {
            {edit, "ElaLineEdit"}, {check, "ElaCheckBox"}, {choice, "ElaComboBox"},
            {spin, "ElaSpinBox"}, {decimal, "ElaDoubleSpinBox"},
            {button, "ElaPushButton"}, {tool, "ElaToolButton"}};
        for (const auto &entry : controls) {
            QVERIFY(entry.first->inherits(entry.second));
            QVERIFY(entry.first->property("pinloomElaControl").toBool());
            QCOMPARE(entry.first->font(), qApp->font());
            QVERIFY(entry.first->focusPolicy() != Qt::NoFocus);
            form->addRow(entry.first);
        }
        dialog.show();
        dialog.activateWindow();
        edit->setFocus();
        QTRY_VERIFY(edit->hasFocus());
        QTest::keyClick(edit, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(edit, "Updated");
        QCOMPARE(edit->text(), QStringLiteral("Updated"));
        auto *accessible = QAccessible::queryAccessibleInterface(edit);
        QVERIFY(accessible);
        QCOMPARE(accessible->text(QAccessible::Name), QStringLiteral("Name"));
        QTest::keyClick(edit, Qt::Key_Tab);
        QTRY_VERIFY(check->hasFocus());
        QSignalSpy toggles(check, &QCheckBox::toggled);
        QTest::keyClick(check, Qt::Key_Space);
        QVERIFY(check->isChecked());
        QCOMPARE(toggles.size(), 1);
        spin->setValue(4);
        QTest::keyClick(spin, Qt::Key_Up);
        QCOMPARE(spin->value(), 5);
        QSignalSpy clicks(button, &QPushButton::clicked);
        QTest::keyClick(button, Qt::Key_Space);
        QCOMPARE(clicks.size(), 1);
        snapshot(dialog, "controls");
    }
    void managedToolTipsStayBoundedDynamicAndPrivate() {
        for (int repeat = 0; repeat < 6; ++repeat) {
            auto host = std::make_unique<QWidget>();
            auto *layout = new QVBoxLayout(host.get());
            auto *button = Ui::pushButton(QStringLiteral("Inspect"), host.get());
            layout->addWidget(button);
            button->setToolTip(QStringLiteral("First hint"));
            button->setAccessibleName(QStringLiteral("Inspect metadata"));
            host->show();
            host->activateWindow();
            button->setFocus();
            QTRY_VERIFY(button->hasFocus());
            const auto bounds = button->screen()->availableGeometry();
            QHelpEvent help(QEvent::ToolTip, button->rect().center(), bounds.bottomRight());
            QApplication::sendEvent(button, &help);
            QPointer<QWidget> tip = host->findChild<QWidget *>("pinloomToolTip");
            QVERIFY(tip && tip->inherits("ElaToolTip") && tip->isVisible());
            QVERIFY(bounds.contains(tip->geometry()));
            QVERIFY(button->hasFocus());
            QCOMPARE(button->toolTip(), QStringLiteral("First hint"));
            QCOMPARE(tip->accessibleDescription(), button->toolTip());
            button->setToolTip(QStringLiteral("<literal> updated hint and long/path/").repeated(180));
            QVERIFY(tip->isVisible());
            QCOMPARE(tip->accessibleDescription(), button->toolTip());
            QVERIFY(bounds.contains(tip->geometry()));
            QVERIFY(tip->width() <= 544);
            auto *body = tip->findChild<QLabel *>(QString(), Qt::FindDirectChildrenOnly);
            QVERIFY(body);
            for (auto *text : tip->findChildren<QLabel *>())
                if (text->isVisible()) QCOMPARE(text->textFormat(), Qt::PlainText);
            applyPinloomVisualTheme(*qApp, repeat % 2 ? PinloomVisualScheme::Light : PinloomVisualScheme::Dark);
            QVERIFY(button->hasFocus());
            if (!repeat) {
                applyPinloomVisualTheme(*qApp, scheme_);
                snapshot(*tip, "tooltip");
            }
            button->setToolTip({});
            QVERIFY(!tip->isVisible());
            button->setToolTip(QStringLiteral("Brief hint"));
            button->setToolTipDuration(1);
            QApplication::sendEvent(button, &help);
            QTRY_VERIFY(!tip->isVisible());
            button->setToolTipDuration(-1);
            QApplication::sendEvent(button, &help);
            QVERIFY(tip->isVisible());
            QTest::keyClick(button, Qt::Key_Escape);
            QVERIFY(!tip->isVisible());
            QApplication::sendEvent(button, &help);
            host.reset();
            QVERIFY(tip.isNull());
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        applyPinloomVisualTheme(*qApp, scheme_);
        QWidget host;
        auto *layout = new QVBoxLayout(&host);
        auto *table = new Ui::Table(2, 1, &host);
        auto *item = new Ui::TableItem(QStringLiteral("Metadata only"));
        item->setToolTip(QStringLiteral("Explicit location"));
        table->setItem(0, 0, item);
        auto *nextItem = new Ui::TableItem(QStringLiteral("Next metadata"));
        table->setItem(1, 0, nextItem);
        layout->addWidget(table);
        host.show();
        QCoreApplication::processEvents();
        const auto point = table->visualItemRect(item).center();
        QHelpEvent help(QEvent::ToolTip, point, table->viewport()->mapToGlobal(point));
        QApplication::sendEvent(table->viewport(), &help);
        auto *tip = host.findChild<QWidget *>("pinloomToolTip");
        QVERIFY(tip && tip->isVisible());
        QCOMPARE(tip->accessibleDescription(), item->toolTip());
        item->setToolTip(QStringLiteral("Changed location"));
        QCOMPARE(tip->accessibleDescription(), item->toolTip());
        const auto nextPoint = table->visualItemRect(nextItem).center();
        QMouseEvent move(QEvent::MouseMove, nextPoint, table->viewport()->mapToGlobal(nextPoint),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(table->viewport(), &move);
        QVERIFY(!tip->isVisible());
        QApplication::sendEvent(table->viewport(), &help);
        QVERIFY(tip->isVisible());
        table->verticalScrollBar()->setRange(0, 10);
        table->verticalScrollBar()->setValue(1);
        QVERIFY(!tip->isVisible());
        QApplication::sendEvent(table->viewport(), &help);
        table->clearContents();
        QVERIFY(!tip->isVisible());

        QMessageBox safety(QMessageBox::Warning, QStringLiteral("Safety"),
                           QStringLiteral("Native confirmation"), QMessageBox::Cancel, &host);
        safety.show();
        auto *cancel = safety.button(QMessageBox::Cancel);
        cancel->setToolTip(QStringLiteral("Native safety hint"));
        QHelpEvent nativeHelp(QEvent::ToolTip, cancel->rect().center(), cancel->mapToGlobal(cancel->rect().center()));
        QApplication::sendEvent(cancel, &nativeHelp);
        QVERIFY(!safety.findChild<QWidget *>("pinloomToolTip"));
        QToolTip::hideText();
        safety.close();

        Clip clip;
        clip.id = "tooltip-privacy";
        clip.state = ClipState::Saved;
        clip.name = "Named clip";
        clip.text = QStringLiteral("Private body must stay on the right").repeated(50);
        ClipLibraryWindowOptions options;
        options.clipsProvider = [clip] { return QList<Clip>{clip}; };
        ClipLibraryWindow library(options);
        library.setScope(ClipLibraryScope::Saved);
        library.show();
        QVERIFY(library.selectClipAt(0));
        auto *clips = library.findChild<Ui::Table *>("clipLibraryTable");
        QVERIFY(clips);
        for (int column = 0; column < clips->columnCount(); ++column) {
            const auto index = clips->model()->index(0, column);
            const auto point = clips->visualRect(index).center();
            QHelpEvent event(QEvent::ToolTip, point, clips->viewport()->mapToGlobal(point));
            QApplication::sendEvent(clips->viewport(), &event);
            auto *clipTip = library.findChild<QWidget *>("pinloomToolTip");
            QVERIFY(!clipTip || !clipTip->isVisible()
                    || !clipTip->accessibleDescription().contains(QStringLiteral("Private body")));
        }
        QCOMPARE(library.findChild<QPlainTextEdit *>()->toPlainText(), clip.text);
    }
    void standardButtonsAndModalPrompts() {
        QDialog dialog;
        auto *layout = new QFormLayout(&dialog);
        auto *edit = Ui::lineEdit(&dialog);
        auto *buttons = new Ui::DialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
        layout->addRow(edit);
        layout->addRow(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        auto *save = buttons->button(QDialogButtonBox::Save);
        QVERIFY(save->inherits("ElaPushButton"));
        QCOMPARE(buttons->standardButton(save), QDialogButtonBox::Save);
        QCOMPARE(buttons->standardButtons(), QDialogButtonBox::Save | QDialogButtonBox::Cancel);
        QCOMPARE(buttons->buttonRole(save), QDialogButtonBox::AcceptRole);
        QSignalSpy accepted(&dialog, &QDialog::accepted);
        dialog.show();
        dialog.activateWindow();
        edit->setFocus();
        QTest::keyClick(edit, Qt::Key_Return);
        QCOMPARE(accepted.size(), 1);
        QSignalSpy rejected(&dialog, &QDialog::rejected);
        dialog.show();
        QTest::keyClick(&dialog, Qt::Key_Escape);
        QCOMPARE(rejected.size(), 1);
        auto *extra = buttons->addButton(QDialogButtonBox::Apply);
        QVERIFY(extra->inherits("ElaPushButton"));
        QCOMPARE(buttons->standardButton(extra), QDialogButtonBox::Apply);
        buttons->removeButton(extra);
        delete extra;
        QVERIFY(!buttons->button(QDialogButtonBox::Apply));

        QTimer::singleShot(0, [] {
            auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(modal);
            auto *input = modal->findChild<QLineEdit *>();
            QVERIFY(input && input->inherits("ElaLineEdit"));
            input->setText(QStringLiteral("Renamed"));
            QTest::keyClick(input, Qt::Key_Return);
        });
        bool ok = false;
        QCOMPARE(Ui::getText(nullptr, "Rename", "Name", QLineEdit::Normal, "Old", &ok), QStringLiteral("Renamed"));
        QVERIFY(ok);
        QTimer::singleShot(0, [] {
            QTest::keyClick(QApplication::activeModalWidget(), Qt::Key_Escape);
        });
        QCOMPARE(Ui::getInt(nullptr, "Line", "Line", 7, 1, 99, 1, &ok), 7);
        QVERIFY(!ok);
    }
    void popupSelectionEscapeAndTeardown() {
        for (int repeat = 0; repeat < 12; ++repeat) {
            auto host = std::make_unique<QWidget>();
            auto *layout = new QFormLayout(host.get());
            auto *choice = Ui::comboBox(host.get());
            choice->addItems({"Saved", "History", "Trash"});
            layout->addRow(choice);
            layout->addRow(Ui::lineEdit(host.get()));
            layout->addRow(Ui::checkBox("Pinned", host.get()));
            layout->addRow(Ui::spinBox(host.get()));
            layout->addRow(Ui::toolButton(host.get()));
            host->show();
            choice->showPopup();
            QTRY_VERIFY(choice->view()->isVisible());
            QTest::keyClick(choice->view(), Qt::Key_Down);
            QTest::keyClick(choice->view(), Qt::Key_Return);
            QCOMPARE(choice->currentIndex(), 1);
            QVERIFY(!choice->view()->isVisible());
            choice->showPopup();
            QTest::keyClick(choice->view(), Qt::Key_Escape);
            QVERIFY(!choice->view()->isVisible());
            auto *popup = Ui::menu(host.get());
            QVERIFY(popup->inherits("ElaMenu"));
            popup->addAction("Inspect");
            popup->popup(QPoint(10, 10));
            QTest::keyClick(popup, Qt::Key_Escape);
            QVERIFY(!popup->isVisible());
            choice->showPopup();
            applyPinloomVisualTheme(*qApp, repeat % 2 ? PinloomVisualScheme::Dark : PinloomVisualScheme::Light);
            // Also destroys a visible popup and all local styles.
            host.reset();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QVERIFY(!QApplication::activePopupWidget());
        }
        applyPinloomVisualTheme(*qApp, scheme_);
    }
    void captureDialogPreviewsAndStableGeometry() {
        AnchorCaptureDraft draft;
        draft.targetApp = QStringLiteral("PDF");
        draft.targetUri = QStringLiteral("isolated-fixture.pdf");
        draft.locatorType = QStringLiteral("pdf.page");
        draft.locatorJson = QStringLiteral("{\"page\":3}");
        draft.suggestedName = QStringLiteral("Review anchor");
        draft.provenance = QStringLiteral("isolated UI fixture");
        AnchorCaptureDialog anchor(draft);
        anchor.show();
        QCoreApplication::processEvents();
        auto *name = anchor.findChild<QLineEdit *>("anchorCaptureNameEdit");
        QVERIFY(name && name->inherits("ElaLineEdit"));
        const auto originalGeometry = anchor.geometry();
        for (auto mode : {PinloomVisualScheme::Light, PinloomVisualScheme::Dark, scheme_}) {
            applyPinloomVisualTheme(*qApp, mode);
            QCoreApplication::processEvents();
            QCOMPARE(anchor.geometry(), originalGeometry);
            QCOMPARE(anchor.findChild<QLineEdit *>("anchorCaptureNameEdit"), name);
        }
        snapshot(anchor, "anchor-capture");
        anchor.close();

        ClipCaptureDialog clip(QStringLiteral("Exact selected text\nSecond line"),
                               QStringLiteral("Saved selection"), {QStringLiteral("review")});
        clip.show();
        QCoreApplication::processEvents();
        QVERIFY(clip.findChild<QLineEdit *>("clipCaptureNameEdit")->inherits("ElaLineEdit"));
        QVERIFY(clip.findChild<QPlainTextEdit *>("clipCapturePreview")->inherits("ElaPlainTextEdit"));
        QCOMPARE(clip.findChild<QPlainTextEdit *>("clipCapturePreview")->toPlainText(),
                 QStringLiteral("Exact selected text\nSecond line"));
        snapshot(clip, "clip-capture");
        clip.findChild<QToolButton *>("clipCaptureTagsButton")->click();
        auto *picker = clip.findChild<QFrame *>("clipCaptureTagPicker");
        QVERIFY(picker);
        QVERIFY(picker->property("pinloomPopupSurface").toBool());
        QVERIFY(picker->testAttribute(Qt::WA_TranslucentBackground));
        auto *tags = picker->findChild<Ui::List *>("clipCaptureTagList");
        QVERIFY(tags && tags->inherits("ElaListView"));
        QVERIFY(qobject_cast<QStandardItemModel *>(tags->model()));
        tags->setCurrentRow(0);
        tags->setFocus();
        QTest::keyClick(tags, Qt::Key_Space);
        QVERIFY(clip.metadata().tags.contains(QStringLiteral("review")));
        const auto renderedTags = tags->viewport()->grab().toImage();
        const auto tagRect = tags->visualItemRect(tags->item(0));
        const qreal ratio = renderedTags.devicePixelRatio();
        const auto background = tags->item(0)->background().color();
        int readableTextPixels = 0;
        for (int y = (tagRect.top() + 4) * ratio; y < (tagRect.bottom() - 4) * ratio; ++y)
            for (int x = (tagRect.left() + 26) * ratio; x < (tagRect.left() + 60) * ratio; ++x)
                if (pinloomContrastRatio(renderedTags.pixelColor(x, y), background) >= 4.5) ++readableTextPixels;
        QVERIFY2(readableTextPixels > 5, "Tag text must contrast with its retained tag-color background in both themes");
        snapshot(*picker, "tag-picker");
        picker->close();
    }
    void extendedControlGeometryAndTeardown() {
        for (int repeat = 0; repeat < 8; ++repeat) {
            auto main = std::make_unique<PinloomMainWindow>();
            auto *edit = Ui::plainTextEdit(QStringLiteral("Complete preview\n").repeated(300), main.get());
            edit->setAccessibleName(QStringLiteral("Complete preview"));
            edit->setReadOnly(true);
            main->setCentralWidget(edit);
            main->resize(460, 300);
            auto *bar = main->menuBar();
            auto *status = main->statusBar();
            QVERIFY(bar->inherits("ElaMenuBar"));
            QVERIFY(status->inherits("ElaStatusBar"));
            auto font = qApp->font();
            font.setPointSize(9 + repeat * 2);
            bar->setFont(font);
            status->setFont(font);
            main->show();
            main->activateWindow();
            edit->setFocus();
            QCoreApplication::processEvents();
            QVERIFY(edit->hasFocus());
            const auto originalSize = main->size();
            const auto originalBarSize = bar->size();
            const auto originalStatusSize = status->size();
            for (auto mode : {PinloomVisualScheme::Light, PinloomVisualScheme::Dark, scheme_}) {
                applyPinloomVisualTheme(*qApp, mode);
                QCoreApplication::processEvents();
                QCOMPARE(main->size(), originalSize);
                QCOMPARE(bar->size(), originalBarSize);
                QCOMPARE(status->size(), originalStatusSize);
                QCOMPARE(edit->palette().color(QPalette::Text), pinloomVisualTokens(mode).text);
                QVERIFY(bar->height() >= bar->fontMetrics().height());
                QVERIFY(status->height() >= status->fontMetrics().height());
                QVERIFY(main->rect().contains(bar->geometry()));
                QVERIFY(main->rect().contains(status->geometry()));
            }
            QVERIFY(edit->verticalScrollBar()->inherits("ElaScrollBar"));
            QVERIFY(edit->verticalScrollBar()->maximum() > 0);
            QVERIFY(edit->verticalScrollBar()->isVisible());
            if (repeat == 0) snapshot(*main, "extended-controls");
            edit->selectAll();
            QContextMenuEvent context(QContextMenuEvent::Keyboard, QPoint(12, 12), edit->mapToGlobal(QPoint(12, 12)));
            QApplication::sendEvent(edit, &context);
            auto *popup = QApplication::activePopupWidget();
            QVERIFY(popup && popup->inherits("ElaMenu"));
            // Destroy the editor's standard actions, Ela popup, bars and styles together.
            main.reset();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            QVERIFY(!QApplication::activePopupWidget());
        }
    }
    void realSurfaces() {
        QVERIFY(QRawFont::fromFont(QFont(QStringLiteral("Font Awesome 6 Free"), 12)).supportsCharacter(0xf002));
        PinloomCommandPanel command;
        command.show();
        QVERIFY(!command.findChild<QToolButton *>("commandNavigationButton"));
        auto *commandEdit = command.findChild<QLineEdit *>("commandSearchEdit");
        QVERIFY(commandEdit && commandEdit->inherits("ElaLineEdit"));
        snapshot(command, "command");
        QTest::keyClicks(commandEdit, QStringLiteral("anchor "));
        QCOMPARE(command.commandText(), QStringLiteral("anchor "));
        QCOMPARE(command.theme(), PinloomCommandTheme::Anchor);

        Clip clip;
        clip.id = "fixture";
        clip.state = ClipState::Saved;
        clip.name = "Isolated preview clip";
        clip.text = QStringLiteral("Full content stays in the preview.\n").repeated(80);
        clip.pinned = true;
        clip.tags = {"preview"};
        ClipLibraryWindowOptions options;
        options.clipsProvider = [clip] { return QList<Clip>{clip}; };
        ClipLibraryWindow library(options);
        library.setScope(ClipLibraryScope::Saved);
        library.resize(880, 520);
        library.show();
        QVERIFY(library.selectClipAt(0));
        auto *preview = library.findChild<QPlainTextEdit *>();
        QVERIFY(preview);
        QVERIFY(preview->inherits("ElaPlainTextEdit"));
        QCOMPARE(preview->toPlainText(), clip.text);
        QCOMPARE(preview->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QTRY_COMPARE(preview->horizontalScrollBar()->maximum(), 0);
        auto *table = library.findChild<Pinloom::Ui::Table *>("clipLibraryTable");
        QVERIFY(table && table->inherits("ElaTableView"));
        QVERIFY(qobject_cast<QStandardItemModel *>(table->model()));
        for (int column = 0; column < table->columnCount(); ++column)
            QVERIFY(table->horizontalHeaderItem(column)->text() != QStringLiteral("Content"));
        snapshot(library, "clips");

        PinloomSettingsDialog settings(PinloomAppSettings{});
        auto *path = settings.findChild<QLineEdit *>("dataDirectoryEdit");
        QVERIFY(path && path->inherits("ElaLineEdit"));
        settings.resize(640, 440);
        settings.show();
        QCoreApplication::processEvents();
        auto *settingsButtons = settings.findChild<Ui::DialogButtonBox *>("settingsButtons");
        QVERIFY(settingsButtons);
        QVERIFY(settings.rect().contains(settingsButtons->geometry()));
        auto *settingsScroll = settings.findChild<QScrollArea *>("settingsScrollArea");
        QVERIFY(settingsScroll && settingsScroll->widgetResizable());
        QVERIFY(settingsScroll->inherits("ElaScrollArea"));
        QVERIFY(settingsScroll->verticalScrollBar()->inherits("ElaScrollBar"));
        settingsScroll->ensureWidgetVisible(path);
        QVERIFY(settingsScroll->viewport()->rect().intersects(QRect(path->mapTo(settingsScroll->viewport(), QPoint()), path->size())));
        snapshot(settings, "settings");
        for (auto *label : settings.findChildren<QLabel *>())
            if (label->wordWrap()) QVERIFY(label->height() >= label->heightForWidth(label->width()));
        for (auto *spin : settings.findChildren<QSpinBox *>()) {
            const auto *editor = spin->findChild<QLineEdit *>();
            QVERIFY(editor);
            QVERIFY(editor->width() >= editor->fontMetrics().horizontalAdvance(spin->text()) + 6);
        }
        settingsScroll->ensureWidgetVisible(settings.findChild<QCheckBox *>("clipRestoreOriginalClipboardCheck"));
        QCoreApplication::processEvents();
        snapshot(settings, "settings-clipboard");
        auto *advancedToggle = settings.findChild<QPushButton *>("settingsAdvancedToggle");
        QVERIFY(advancedToggle);
        advancedToggle->click();
        auto *advancedContent = settings.findChild<QWidget *>("settingsAdvancedContent");
        QTRY_VERIFY(advancedContent && advancedContent->isVisible());
        QCoreApplication::processEvents();
        settingsScroll->verticalScrollBar()->setValue(settingsScroll->verticalScrollBar()->maximum());
        QCoreApplication::processEvents();
        QVERIFY(advancedContent && advancedContent->isVisible());
        QVERIFY(settingsScroll->viewport()->rect().intersects(
            QRect(advancedContent->mapTo(settingsScroll->viewport(), QPoint()), advancedContent->size())));
        snapshot(settings, "settings-advanced");

        AnchorLibraryWindow anchors({});
        QVERIFY(anchors.findChild<QScrollArea *>("anchorLibraryInspectorScroll")->inherits("ElaScrollArea"));
        ManualPdfAnchorDialog manual;
        manual.show();
        manual.findChild<QPushButton *>("manualPdfAnchorAdvancedToggleButton")->click();
        QCoreApplication::processEvents();
        auto *manualSection = manual.findChild<QWidget *>("manualPdfAnchorAdvancedSection");
        auto *zoom = manual.findChild<QDoubleSpinBox *>("manualPdfAnchorZoomSpin");
        auto *manualScroll = manual.findChild<QScrollArea *>("manualPdfAnchorScrollArea");
        QVERIFY(manualSection && zoom && manualScroll);
        QTRY_VERIFY(zoom->isVisible());
        QTRY_VERIFY(manualSection->rect().contains(QRect(zoom->mapTo(manualSection, QPoint()), zoom->size())));
        manualScroll->ensureWidgetVisible(zoom);
        QCoreApplication::processEvents();
        QVERIFY(manualScroll->viewport()->rect().contains(QRect(zoom->mapTo(manualScroll->viewport(), QPoint()), zoom->size())));
        snapshot(manual, "manual-advanced");
        manual.close();
        for (auto *surface : {static_cast<QWidget *>(&anchors), static_cast<QWidget *>(&manual)}) {
            QVERIFY(!surface->findChildren<QLineEdit *>().isEmpty());
            for (auto *input : surface->findChildren<QLineEdit *>()) {
                // Spin/combo embedded editors are owned by Ela's parent control.
                if (!qobject_cast<QAbstractSpinBox *>(input->parentWidget()))
                    QVERIFY(input->inherits("ElaLineEdit"));
            }
        }
        anchors.resize(1100, 620);
        anchors.show();
        snapshot(anchors, "anchors");
        QVERIFY(!anchors.findChild<QWidget *>(QStringLiteral("pinloomNoticeBar")));
        auto *notice = Ui::showNotice(&anchors, QStringLiteral("Metadata saved. Existing files and IDs are unchanged."));
        QVERIFY(notice && notice->inherits("ElaMessageBar"));
        QCoreApplication::processEvents();
        QVERIFY(anchors.rect().contains(notice->geometry()));
        snapshot(anchors, "notification");

        PinloomMainWindow main;
        QSignalSpy hidden(&main, &PinloomMainWindow::hiddenToTray);
        main.show();
        main.close();
        QVERIFY(!main.isVisible());
        QCOMPARE(hidden.size(), 1);
        QtSystemTrayIconBackend tray;
        tray.setActions({{"pause", "Pause", true, false, true}});
        // Never show a native tray icon in an isolated preview.
        QSignalSpy trayAction(&tray, &ClipTrayBackend::actionTriggered);
        for (auto *widget : QApplication::topLevelWidgets())
            if (widget->objectName() == "clipTrayMenu") {
                QVERIFY(widget->inherits("ElaMenu"));
                qobject_cast<QMenu *>(widget)->actions().first()->trigger();
            }
        QCOMPARE(trayAction.size(), 1);
        QCOMPARE(trayAction.first().first().toString(), QStringLiteral("pause"));
    }
    void anchorLibraryElaPageKeepsActionsAndFitsCompactLayout() {
        InMemoryLibraryRepository repository;
        Resource resource;
        resource.id = QStringLiteral("ela-library-fixture");
        resource.title = QStringLiteral("Clock specification");
        resource.aliases = {QStringLiteral("clock-reference")};
        const QString longTag = QStringLiteral("specification-") + QString(180, QLatin1Char('x'));
        resource.tags = {QStringLiteral("hardware"), QStringLiteral("review"), longTag};
        resource.kind = ResourceKind::Pdf;
        resource.location = QStringLiteral("E:/Reference/Clocking/clock-specification.pdf");
        Anchor anchor;
        anchor.id = QStringLiteral("ela-library-anchor");
        anchor.name = QStringLiteral("PLL jitter budget");
        anchor.aliases = {QStringLiteral("jitter-limits")};
        anchor.tags = {QStringLiteral("clock"), QStringLiteral("timing"), QStringLiteral("requirements")};
        anchor.targetFile = resource.location;
        anchor.targetApp = QStringLiteral("SumatraPDF");
        anchor.locatorType = QStringLiteral("sumatrapdf.page");
        anchor.locatorJson = QStringLiteral("{\"page\":12}");
        Anchor timing = anchor;
        timing.id = QStringLiteral("ela-library-timing");
        timing.name = QStringLiteral("Timing constraints");
        timing.aliases = {QStringLiteral("setup-hold")};
        timing.tags = {QStringLiteral("timing")};
        timing.locatorJson = QStringLiteral("{\"page\":18}");
        resource.anchors = {anchor, timing};
        QVERIFY(repository.upsertResource(resource));
        Resource board;
        board.id = QStringLiteral("ela-board-fixture");
        board.title = QStringLiteral("Board integration guide");
        board.tags = {QStringLiteral("integration")};
        board.kind = ResourceKind::Pdf;
        board.location = QStringLiteral("E:/Reference/") + QString(220, QLatin1Char('x')) + QStringLiteral("/board.pdf");
        Anchor ports = anchor;
        ports.id = QStringLiteral("ela-library-ports");
        ports.name = QStringLiteral("Clock inputs");
        ports.aliases.clear();
        ports.tags = {QStringLiteral("interfaces")};
        ports.targetFile = board.location;
        ports.locatorJson = QStringLiteral("{\"page\":4}");
        board.anchors = {ports};
        QVERIFY(repository.upsertResource(board));
        AnchorLibraryManagementService management(repository);
        AnchorLibraryWindowOptions options;
        options.repository = &repository;
        options.managementService = &management;
        options.filesProvider = [&] {
            QList<AnchorLibraryFile> files;
            for (const auto &id : {resource.id, board.id}) {
                AnchorLibraryFile file;
                file.resource = repository.findResource(id).value();
                for (const auto &entry : file.resource.anchors) file.anchors.append({id, entry});
                files.append(file);
            }
            return files;
        };
        int opens = 0;
        options.anchorJumpHandler = [&](const auto &, const auto &, QString *) { ++opens; return true; };
        QString previewedId;
        options.locatorPreviewHandler = [&](const auto &, const AnchorLibraryAnchor &entry, QString *) {
            previewedId = entry.anchor.id;
            QPixmap image(280, 180);
            image.fill(pinloomVisualTokens(activePinloomVisualScheme()).hoverSurface);
            QPainter painter(&image);
            painter.setPen(pinloomVisualTokens(activePinloomVisualScheme()).text);
            painter.drawText(image.rect(), Qt::AlignCenter, entry.anchor.name);
            return image;
        };
        AnchorLibraryWindow window(options);
        window.resize(1100, 700);
        window.show();
        window.activateWindow();
        QCoreApplication::processEvents();
        auto *locator = window.findChild<AnchorLocatorPreviewWidget *>();
        auto *previewTitle = window.findChild<QLabel *>("anchorLibraryInspectorTitle");
        auto *previewLocation = window.findChild<QLabel *>("anchorLibraryInspectorLocation");
        QVERIFY(locator && previewTitle && previewLocation);
        QVERIFY(window.selectIdentity(board.id, ports.id));
        QTRY_COMPARE(previewedId, ports.id);
        QCOMPARE(previewTitle->text(), ports.name);
        QVERIFY(!previewLocation->wordWrap());
        QCOMPARE(previewLocation->toolTip(), previewLocation->text());
        QVERIFY(previewLocation->text().contains(QStringLiteral("board.pdf")));
        QVERIFY(window.selectIdentity(resource.id, timing.id));
        QTRY_COMPARE(previewedId, timing.id);
        QCOMPARE(previewTitle->text(), timing.name);
        QVERIFY(window.selectIdentity(resource.id, anchor.id));
        QTRY_VERIFY(locator->hasScreenshot());
        QCOMPARE(previewTitle->text(), anchor.name);
        QVERIFY(!window.findChild<QWidget *>("pinloomNoticeBar"));
        const auto iconFont = QRawFont::fromFont(QFont(QStringLiteral("Font Awesome 6 Free"), 12));
        for (const auto *name : {"anchorLibraryRefreshButton", "anchorLibraryTrashButton", "anchorLibraryRestoreButton",
                                 "anchorLibraryRelinkButton", "anchorLibraryUndoButton", "anchorLibrarySaveButton",
                                 "anchorLibraryColumnsButton", "anchorLibraryOpenButton", "anchorLibraryPreviewButton"}) {
            auto *button = window.findChild<QToolButton *>(QString::fromLatin1(name));
            QVERIFY(button && button->inherits("ElaToolButton"));
            QVERIFY2(iconFont.supportsCharacter(button->property("ElaIconType").value<QChar>().unicode()), name);
        }
        const QList<QPair<QString, const char *>> types = {
            {"anchorLibraryElaPage", "ElaScrollPage"},
            {"anchorLibraryFilesCard", "ElaScrollPageArea"},
            {"anchorLibraryAnchorsCard", "ElaScrollPageArea"},
            {"anchorLibraryPreviewCard", "ElaScrollPageArea"},
            {"anchorLibraryActionBar", "ElaToolBar"},
            {"anchorLibraryStatusBar", "ElaStatusBar"},
            {"anchorLibraryFileTable", "ElaTableView"},
            {"anchorLibraryAnchorTable", "ElaTableView"},
            {"anchorLibraryInspectorTitle", "ElaText"}};
        for (const auto &type : types) {
            auto *widget = window.findChild<QWidget *>(type.first);
            QVERIFY2(widget, qPrintable(type.first));
            QVERIFY2(widget->inherits(type.second), qPrintable(type.first));
        }
        auto *files = window.findChild<Ui::Table *>("anchorLibraryFileTable");
        auto *anchors = window.findChild<Ui::Table *>("anchorLibraryAnchorTable");
        auto *details = window.findChild<QToolButton *>("anchorLibraryColumnsButton");
        auto *toggle = window.findChild<QPushButton *>("anchorLibraryFilterToggle");
        auto *filters = window.findChild<QWidget *>("anchorLibraryFilterContent");
        auto *query = window.findChild<QLineEdit *>("anchorLibraryFilterEdit");
        QVERIFY(files && anchors && details && toggle && filters && query);
        QVERIFY(files->isColumnHidden(2));
        QVERIFY(anchors->isColumnHidden(4));
        QVERIFY(!filters->isVisible());
        QCOMPARE(window.visibleFileCount(), 2);
        QCOMPARE(window.visibleAnchorCount(), 2);
        const auto bounds = [&window](QWidget *w) {
            return QRect(w->mapTo(&window, QPoint()), w->size());
        };
        QVERIFY(bounds(files).right() < bounds(anchors).left());
        QVERIFY(bounds(anchors).bottom() < bounds(locator).top());
        auto *open = window.findChild<QToolButton *>("anchorLibraryOpenButton");
        auto *enlarge = window.findChild<QToolButton *>("anchorLibraryPreviewButton");
        QVERIFY(bounds(open).bottom() < bounds(locator).top());
        QVERIFY(bounds(enlarge).contains(QPoint(bounds(enlarge).center().x(), bounds(open).center().y())));
        snapshot(window, "anchor-library-wide");
        details->click();
        QVERIFY(!files->isColumnHidden(2));
        QVERIFY(!anchors->isColumnHidden(4));
        QVERIFY(window.selectIdentity(board.id, ports.id));
        QCOMPARE(files->item(files->currentRow(), 2)->text(), QDir::toNativeSeparators(board.location));
        QVERIFY(window.selectIdentity(resource.id, anchor.id));
        details->click();
        toggle->click();
        QTRY_VERIFY(filters->isVisible());
        auto *fileTags = window.findChild<QComboBox *>("anchorLibraryTagFilterCombo");
        fileTags->setCurrentIndex(fileTags->findData(longTag));
        window.resize(800, 480);
        QCoreApplication::processEvents();
        QCOMPARE(window.size(), QSize(800, 480));
        auto *save = window.findChild<QToolButton *>("anchorLibrarySaveButton");
        auto *directory = window.findChild<QLineEdit *>("anchorLibraryDirectoryFilterEdit");
        QVERIFY(save && directory);
        for (auto *control : QList<QWidget *>{query, directory, open, enlarge, save}) {
            QVERIFY(control->isVisible());
            QVERIFY2(window.rect().contains(bounds(control)), qPrintable(control->objectName()));
        }
        QVERIFY(bounds(directory).bottom() < bounds(anchors).top());
        QVERIFY(bounds(anchors).bottom() < bounds(open).top());
        QVERIFY(bounds(enlarge).bottom() < bounds(save).top());
        QTRY_VERIFY(bounds(previewTitle).right() < bounds(locator).left());
        QTRY_VERIFY(locator->visibleRegion().boundingRect().height() >= 48);
        snapshot(window, "anchor-library-small-filters");
        QCOMPARE(window.visibleFileCount(), 1);
        QCOMPARE(fileTags->toolTip(), QStringLiteral("File tag · %1").arg(longTag));
        window.resize(1100, 700);
        fileTags->setCurrentIndex(fileTags->findData(QStringLiteral("hardware")));
        QVERIFY(toggle->text().contains(QStringLiteral("1 active")));
        snapshot(window, "anchor-library-filters");
        toggle->click();
        QTRY_VERIFY(!filters->isVisible());
        QCOMPARE(fileTags->currentData().toString(), QStringLiteral("hardware"));
        QCOMPARE(window.visibleFileCount(), 1);
        window.resize(920, 600);
        QCoreApplication::processEvents();
        QCOMPARE(window.width(), 920);
        QVERIFY(bounds(files).right() < bounds(anchors).left());
        QVERIFY(bounds(anchors).bottom() < bounds(locator).top());
        for (auto *table : {files, anchors}) {
            int lastColumn = table->columnCount() - 1;
            while (lastColumn > 0 && table->isColumnHidden(lastColumn)) --lastColumn;
            const auto first = table->model()->index(0, 0);
            const auto last = table->model()->index(0, lastColumn);
            QVERIFY(table->viewport()->rect().intersects(table->visualRect(first)));
            table->scrollTo(last);
            QTRY_VERIFY(table->viewport()->rect().intersects(table->visualRect(last)));
            table->scrollTo(first);
        }
        QVERIFY(anchors->rowHeight(0) <= qMax(40, anchors->fontMetrics().height() + 18));
        anchors->setFocus();
        QTest::keyClick(anchors, Qt::Key_F, Qt::ControlModifier);
        QTRY_VERIFY(query->hasFocus());
        auto *trash = window.findChild<QToolButton *>("anchorLibraryTrashButton");
        auto *refresh = window.findChild<QToolButton *>("anchorLibraryRefreshButton");
        QVERIFY(trash && refresh);
        QTest::keyClick(query, Qt::Key_Tab);
        QTRY_VERIFY(toggle->hasFocus());
        QTest::keyClick(toggle, Qt::Key_Tab);
        QTRY_VERIFY(trash->hasFocus());
        QTest::keyClick(trash, Qt::Key_Tab);
        QTRY_VERIFY(refresh->hasFocus());
        snapshot(window, "anchor-library-compact");
        anchors->setFocus();
        QTest::keyClick(anchors, Qt::Key_Return);
        QCOMPARE(opens, 1);
        QVERIFY(open->isEnabled());
        auto *accessible = QAccessible::queryAccessibleInterface(open);
        QVERIFY(accessible && !accessible->text(QAccessible::Name).isEmpty());
        if (auto *notice = window.findChild<QWidget *>("pinloomNoticeBar")) notice->close();
        window.setFilterText(QStringLiteral("unmatched fixture query"));
        QCOMPARE(window.visibleFileCount(), 0);
        QVERIFY(window.findChild<QLabel *>("anchorLibraryFileEmptyState")->isVisible());
        QVERIFY(!window.findChild<QWidget *>("anchorLibraryPreviewCard")->isVisible());
        QVERIFY(!window.findChild<QWidget *>("anchorLibraryAnchorsCard")->isVisible());
        QTRY_VERIFY(bounds(window.findChild<QWidget *>("anchorLibraryFilesCard")).width() > window.width() * 0.9);
        QVERIFY(!open->isEnabled());
        QVERIFY(!locator->isVisible());
        snapshot(window, "anchor-library-empty");
        window.setFilterText({});
        QCOMPARE(window.visibleAnchorCount(), 2);
        QVERIFY(window.findChild<QWidget *>("anchorLibraryPreviewCard")->isVisible());
        QVERIFY(open->isEnabled());
        enlarge->click();
        QTRY_VERIFY(window.findChild<QDialog *>("anchorLocatorExpandedPreview"));
        auto *preview = window.findChild<QDialog *>("anchorLocatorExpandedPreview");
        QVERIFY(preview->findChild<QScrollArea *>("anchorLocatorExpandedPreviewScroll")->inherits("ElaScrollArea"));
        QVERIFY(preview->findChild<QLabel *>("anchorLocatorExpandedPreviewImage")->inherits("ElaText"));
        preview->close();
        QVERIFY(!save->isEnabled());
        files->item(files->currentRow(), 1)->setText(QStringLiteral("pending file alias"));
        anchors->item(anchors->currentRow(), 1)->setText(QStringLiteral("pending anchor alias"));
        window.setFilterText(QStringLiteral("no matching entry"));
        QCOMPARE(window.visibleFileCount(), 0);
        QVERIFY(save->isEnabled());
        QCOMPARE(save->text(), QStringLiteral("Save changes (2)"));
        save->click();
        QCOMPARE(repository.findResource(resource.id)->aliases, QStringList{"pending file alias"});
        QVERIFY(!save->isEnabled());
    }
    void commandPanelOmitsPdfCaptureActions() {
        PinloomMainWindow host;
        host.setLauncherMode(true);
        auto *panel = new PinloomCommandPanel({}, &host);
        host.setCentralWidget(panel);
        showCommandPanelForHotkey(host, *panel);
        for (const auto *name : {"commandRectangleAnchorButton", "commandTextAnchorButton", "commandPdfTextClipButton", "commandQuickActionRow"})
            QVERIFY(!panel->findChild<QWidget *>(QString::fromLatin1(name)));
        QVERIFY(!panel->findChild<QLabel *>(QStringLiteral("commandVersionLabel")));
        snapshot(host, "command-without-pdf-capture-actions");
    }
};

QTEST_MAIN(ElaControlsTest)
#include "ela_controls_test.moc"
