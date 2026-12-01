#include "pinloom/clip/ClipInsertionService.h"
#include "pinloom/clip/ClipboardCaptureService.h"

#include "pinloom/clip/PersistentClipService.h"
#include <QClipboard>
#include <QProcess>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <string>
#include <QGuiApplication>
#include <QTest>
#include <cstdio>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

using namespace Pinloom;

class ClipboardPlatformTest : public QObject {
    Q_OBJECT
private slots:
    void pastesEditedSqliteBodyIntoNativeEdit();
    void restoresBurstAndHonorsOtherWriter();
    void checksRevisionInsideNativeLock();
    void suppressesCaptureOfOwnNativeWrites();
    void capturesAnotherProcessCopyAfterLockedWrite();
};

void ClipboardPlatformTest::pastesEditedSqliteBodyIntoNativeEdit()
{
    QTemporaryDir dir;
    SqliteClipRepository repository;
    QVERIFY(repository.open(dir.filePath("clips.sqlite3")));
    QVERIFY(repository.initialize());
    PersistentClipService saved(repository);
    Clip clip;
    clip.id = "native-insertion";
    clip.name = "Insert fixture";
    clip.text = "initial value";
    QVERIFY(saved.saveClip(clip));
    HWND edit = CreateWindowExW(0, L"EDIT", L"", WS_POPUP | ES_MULTILINE,
                                0, 0, 240, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    QVERIFY(edit);
    const auto close = qScopeGuard([edit] { DestroyWindow(edit); });
    QtClipboardTextAccessor clipboard;
    ClipInsertionService insertion(&clipboard, repository, [edit] {
        SendMessageW(edit, WM_PASTE, 0, 0);
        return true;
    });
    const auto targetText = [edit] {
        std::wstring text(GetWindowTextLengthW(edit) + 1, L'\0');
        const int length = GetWindowTextW(edit, text.data(), static_cast<int>(text.size()));
        return QString::fromWCharArray(text.data(), length).replace("\r\n", "\n");
    };
    QVERIFY(insertion.insertClip(clip.id).inserted());
    QCOMPARE(targetText(), clip.text);
    clip = *saved.findClip(clip.id);
    clip.text = QStringLiteral("第一行\n  second line\n");
    QVERIFY(saved.saveClip(clip));
    SendMessageW(edit, EM_SETSEL, 0, -1);
    QVERIFY(insertion.insertClip(clip.id).inserted());
    QCOMPARE(targetText(), clip.text);
    QVERIFY(saved.findClip(clip.id)->usedAt.isValid());
}

void ClipboardPlatformTest::restoresBurstAndHonorsOtherWriter()
{
    QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));
    QtClipboardTextAccessor clipboard;
    QVERIFY(clipboard.setText(QStringLiteral("private station original")));
    InMemoryClipRepository repository;
    QStringList pasted;
    ClipInsertionService service(&clipboard, repository, [&]() {
        pasted.append(QGuiApplication::clipboard()->text());
        return true;
    });
    ClipInsertionOptions options;
    options.clipboardRestoreDelayMs = 40;
    service.setOptions(options);
    Clip clip;
    clip.text = QStringLiteral("first 中文");
    QVERIFY(service.insertClip(clip).inserted());
    clip.text = QStringLiteral("second\nline");
    QVERIFY(service.insertClip(clip).inserted());
    clip.text = QStringLiteral("third");
    QVERIFY(service.insertClip(clip).inserted());
    QCOMPARE(pasted, (QStringList{QStringLiteral("first 中文"), QStringLiteral("second\nline"), clip.text}));
    QTRY_COMPARE(clipboard.text(), QStringLiteral("private station original"));

    QVERIFY(service.insertClip(clip).inserted());
    const quint64 ours = clipboard.revision();
    QGuiApplication::clipboard()->setText(clip.text); // Independent Qt writer, same text.
    QVERIFY(clipboard.revision() != ours);
    QTest::qWait(100);
    QCOMPARE(clipboard.text(), clip.text);

    QGuiApplication::clipboard()->setText(QStringLiteral("second origin"));
    {
        ClipInsertionService dying(&clipboard, repository, []() { return true; });
        QVERIFY(dying.insertClip(clip).inserted());
    }
    QCOMPARE(clipboard.text(), QStringLiteral("second origin"));
    service.setPasteInvoker([]() { return false; });
    QCOMPARE(service.insertClip(clip).status, ClipInsertionStatus::PasteFailed);
    QCOMPARE(clipboard.text(), QStringLiteral("second origin"));
    {
        ClipInsertionService ownedAccessorService(repository);
        ownedAccessorService.setPasteInvoker([]() { return true; });
        QVERIFY(ownedAccessorService.insertClip(clip).inserted());
    }
    QCOMPARE(clipboard.text(), QStringLiteral("second origin"));
}

void ClipboardPlatformTest::checksRevisionInsideNativeLock()
{
    QtClipboardTextAccessor clipboard;
    QVERIFY(clipboard.setText(QStringLiteral("owned")));
    const quint64 owned = clipboard.revision();
    QVERIFY(clipboard.setText(QStringLiteral("external")));
    const auto rejected = clipboard.setTextIfUnchanged(QStringLiteral("stale restore"), owned);
    QCOMPARE(rejected.status, ClipboardTextWriteResult::Changed);
    QCOMPARE(clipboard.text(), QStringLiteral("external"));
    const auto written = clipboard.setTextIfUnchanged(QStringLiteral("new owned"), clipboard.revision());
    QCOMPARE(written.status, ClipboardTextWriteResult::Written);
    QCOMPARE(written.revision, clipboard.revision());
    QCOMPARE(clipboard.text(), QStringLiteral("new owned"));
    const auto restored = clipboard.setTextIfUnchanged(QStringLiteral("restored"), written.revision);
    QCOMPARE(restored.status, ClipboardTextWriteResult::Written);
    QCOMPARE(clipboard.text(), QStringLiteral("restored"));
}

void ClipboardPlatformTest::suppressesCaptureOfOwnNativeWrites()
{
    QtClipboardTextAccessor clipboard;
    QVERIFY(clipboard.setText(QStringLiteral("before capture")));
    QTest::qWait(30);
    InMemoryClipRepository repository;
    ClipboardCaptureService capture(repository);
    QVERIFY(capture.start());
    ClipInsertionService service(&clipboard, repository, []() { return true; });
    capture.setChangeSuppressionPredicate([&]() { return service.ownsCurrentClipboardWrite(); });
    ClipInsertionOptions options;
    options.clipboardRestoreDelayMs = 40;
    service.setOptions(options);
    Clip clip;
    for (int i = 0; i < 3; ++i) {
        clip.text = QStringLiteral("own %1").arg(i);
        QVERIFY(service.insertClip(clip).inserted());
    }
    QTRY_COMPARE(clipboard.text(), QStringLiteral("before capture"));
    QTest::qWait(40);
    QCOMPARE(repository.temporaryClips().size(), 0);
    QVERIFY(clipboard.setText(QStringLiteral("user copied text")));
    QTRY_COMPARE(repository.temporaryClips().size(), 1);
    QCOMPARE(repository.temporaryClips().first().text, QStringLiteral("user copied text"));
}

static QString userObjectName(HANDLE handle)
{
    wchar_t name[256]{};
    DWORD bytes = 0;
    return GetUserObjectInformationW(handle, UOI_NAME, name, sizeof(name), &bytes)
        ? QString::fromWCharArray(name) : QString();
}

static int copyFromExternalEdit()
{
    if (!userObjectName(GetProcessWindowStation()).startsWith("PinloomClipboardTest-")
        || userObjectName(GetThreadDesktop(GetCurrentThreadId())) != "PinloomClipboardTest") return 1;
    HWND edit = CreateWindowExW(0, L"EDIT", L"copied from external edit", 0, 0, 0, 0, 0,
                                HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!edit || !OpenClipboard(edit)) return 2;
    std::puts("locked");
    std::fflush(stdout);
    const int command = std::getchar();
    CloseClipboard();
    if (command != 'c') return 3;
    SendMessageW(edit, EM_SETSEL, 0, -1);
    SendMessageW(edit, WM_COPY, 0, 0);
    std::puts("copied");
    std::fflush(stdout);
    std::getchar(); // Keep the clipboard owner alive until the parent checks its notifications.
    DestroyWindow(edit);
    return 0;
}

void ClipboardPlatformTest::capturesAnotherProcessCopyAfterLockedWrite()
{
    QtClipboardTextAccessor clipboard;
    QVERIFY(clipboard.setText("original"));
    QTest::qWait(30);
    InMemoryClipRepository repository;
    ClipboardCaptureService capture(repository);
    QVERIFY(capture.start());
    ClipInsertionService insertion(&clipboard, repository, [] { return true; });
    capture.setChangeSuppressionPredicate([&] { return insertion.ownsCurrentClipboardWrite(); });
    auto options = insertion.options();
    options.restoreOriginalClipboardOnSuccess = false;
    insertion.setOptions(options);
    QSignalSpy captured(&capture, &ClipboardCaptureService::captured);

    std::wstring desktop = (userObjectName(GetProcessWindowStation()) + "\\PinloomClipboardTest").toStdWString();
    QProcess external;
    external.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments *args) {
        args->startupInfo->lpDesktop = desktop.data();
    });
    external.start(QCoreApplication::applicationFilePath(), {"--external-copy"});
    QVERIFY(external.waitForStarted());
    QTRY_VERIFY(external.canReadLine());
    QCOMPARE(external.readLine().trimmed(), QByteArrayLiteral("locked"));
    Clip clip;
    clip.text = "owned insert";
    const quint64 before = clipboard.revision();
    QCOMPARE(insertion.insertClip(clip).status, ClipInsertionStatus::ClipboardWriteFailed);
    QCOMPARE(clipboard.revision(), before);
    QCOMPARE(captured.count(), 0);
    QCOMPARE(external.write("c", 1), 1);
    QTRY_VERIFY(external.canReadLine());
    QCOMPARE(external.readLine().trimmed(), QByteArrayLiteral("copied"));
    QTRY_COMPARE(captured.count(), 1);
    QCOMPARE(repository.temporaryClips().constFirst().text, QStringLiteral("copied from external edit"));
    QVERIFY(insertion.insertClip(clip).inserted());
    QTest::qWait(80);
    QCOMPARE(captured.count(), 1);
    QCOMPARE(repository.temporaryClips().size(), 1);
    capture.stop();
    external.closeWriteChannel();
    QVERIFY(external.waitForFinished());
    QCOMPARE(external.exitCode(), 0);
}

int main(int argc, char **argv)
{
    if (!qEnvironmentVariableIsSet("PINLOOM_TEST_ISOLATED_WINDOWS_CLIPBOARD")) {
        std::puts("SKIP: enable PINLOOM_TEST_ISOLATED_WINDOWS_CLIPBOARD under the shared GUI lock");
        return 77;
    }
    if (argc == 2 && QByteArray(argv[1]) == "--external-copy") return copyFromExternalEdit();
    // Window stations have separate clipboards. Never read, write or snapshot WinSta0.
    // Refuse the test if isolation fails, before constructing QGuiApplication.
    HWINSTA originalStation = GetProcessWindowStation();
    HDESK originalDesktop = GetThreadDesktop(GetCurrentThreadId());
    const std::wstring stationName = L"PinloomClipboardTest-" + std::to_wstring(GetCurrentProcessId());
    HWINSTA station = CreateWindowStationW(stationName.c_str(), 0, WINSTA_ALL_ACCESS, nullptr);
    if (!station || !SetProcessWindowStation(station)) {
        std::fprintf(stderr, "Window station isolation failed: %lu\n", GetLastError());
        if (station) CloseWindowStation(station);
        return 1;
    }
    HDESK desktop = CreateDesktopW(L"PinloomClipboardTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop || !SetThreadDesktop(desktop)) {
        std::fprintf(stderr, "Desktop isolation failed: %lu\n", GetLastError());
        SetProcessWindowStation(originalStation);
        if (desktop) CloseDesktop(desktop);
        CloseWindowStation(station);
        return 1;
    }
    qputenv("QT_QPA_PLATFORM", "windows");
    int result;
    {
        QGuiApplication app(argc, argv);
        ClipboardPlatformTest test;
        result = QTest::qExec(&test, argc, argv);
    }
    SetThreadDesktop(originalDesktop);
    SetProcessWindowStation(originalStation);
    CloseDesktop(desktop);
    CloseWindowStation(station);
    return result;
}

#include "clipboard_platform_test.moc"
