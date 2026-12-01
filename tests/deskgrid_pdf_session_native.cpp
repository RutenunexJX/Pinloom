#include "pinloom/core/SqliteLibraryRepository.h"
#include "pinloom/core/AnchorLibraryManagement.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QPdfWriter>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QUuid>
#include <QWidget>
#include <qt_windows.h>
#include <winver.h>
#include <functional>
#include <stdexcept>

namespace {
QFile evidence;
void check(bool ok, const QString &detail) {
    if (!ok) throw std::runtime_error(detail.toStdString());
}
void logRecord(QString label, QJsonObject record = {}) {
    record.insert("check", label);
    evidence.write(QJsonDocument(record).toJson(QJsonDocument::Compact) + '\n');
    evidence.flush();
}
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QByteArray bytes(const QString &path) {
    QFile f(path);
    check(f.open(QIODevice::ReadOnly), f.errorString());
    return f.readAll();
}
bool waitUntil(const std::function<bool()> &done, int timeout = 8000) {
    QDeadlineTimer time(timeout);
    while (!done() && !time.hasExpired()) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(8);
    }
    return done();
}
DWORD owner(HWND window) {
    DWORD pid{};
    GetWindowThreadProcessId(window, &pid);
    return pid;
}
struct WindowMatch { DWORD pid; const wchar_t *className; HWND found{}; };
BOOL CALLBACK matchWindow(HWND window, LPARAM param) {
    auto &query = *reinterpret_cast<WindowMatch *>(param);
    wchar_t name[128]{};
    GetClassNameW(window, name, 128);
    if (owner(window) == query.pid && wcscmp(name, query.className) == 0 && IsWindowVisible(window)) {
        query.found = window;
        return FALSE;
    }
    return TRUE;
}
HWND topWindow(qint64 pid, const wchar_t *cls) {
    WindowMatch q{static_cast<DWORD>(pid), cls};
    EnumWindows(matchWindow, reinterpret_cast<LPARAM>(&q));
    return q.found;
}
BOOL CALLBACK findPageEdit(HWND hwnd, LPARAM field) {
    wchar_t name[32]{};
    GetClassNameW(hwnd, name, 32);
    if (wcscmp(name, L"Edit") || !(GetWindowLongPtrW(hwnd, GWL_STYLE) & ES_NUMBER)) return TRUE;
    *reinterpret_cast<HWND *>(field) = hwnd;
    return FALSE;
}
int toolbarPage(HWND frame) {
    HWND field{};
    EnumChildWindows(frame, findPageEdit, reinterpret_cast<LPARAM>(&field));
    wchar_t text[32]{};
    DWORD_PTR length{};
    if (!field || !SendMessageTimeoutW(field, WM_GETTEXT, 32, reinterpret_cast<LPARAM>(text),
                                       SMTO_ABORTIFHUNG, 2000, &length)) return 0;
    return QString::fromWCharArray(text).toInt();
}
void checkVersion(const QString &reader) {
    const auto path = QDir::toNativeSeparators(reader).toStdWString();
    const auto size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
    QByteArray data(size, 0);
    check(size && GetFileVersionInfoW(path.c_str(), 0, size, data.data()), "Missing VERSIONINFO");
    void *value{};
    UINT length{};
    check(VerQueryValueW(data.data(), L"\\StringFileInfo\\040904b0\\DeskGridSession", &value, &length)
        && QString::fromWCharArray(static_cast<wchar_t *>(value)) == "deskgrid.pinloom/v1", "Invalid version marker");
    logRecord("version", {{"reader", reader}, {"contract", "deskgrid.pinloom/v1"}});
}
void writePdf(const QString &file) {
    QPdfWriter writer(file);
    writer.setResolution(72);
    writer.setPageSize(QPageSize(QPageSize::A4));
    QPainter p(&writer);
    for (int page = 1; page <= 6; ++page) {
        if (page != 1) writer.newPage();
        p.setFont(QFont("Arial", 16));
        for (int line = 0; line < 12; ++line)
            p.drawText(45, 80 + 40 * line, QString("Pinloom page %1 line %2 the real PDF text").arg(page).arg(line));
    }
}
Pinloom::Anchor anchor(const QString &path, const QString &name, QJsonObject locator) {
    Pinloom::Anchor a;
    a.id = uuid(); a.name = name; a.targetFile = path;
    a.targetApp = "SumatraPDF"; a.locatorType = locator["type"].toString();
    a.locatorJson = QString::fromUtf8(QJsonDocument(locator).toJson(QJsonDocument::Compact));
    return a;
}
QJsonObject stamp(const QString &path) {
    QFileInfo f(path);
    return {{"identity", f.canonicalFilePath()}, {"size", QString::number(f.size())},
            {"modifiedMilliseconds", QString::number(f.lastModified().toMSecsSinceEpoch())}};
}

class Guest {
public:
    QLocalServer server;
    QProcess process;
    QLocalSocket *peer{};
    HWND frame{};
    QString name;
    explicit Guest(QString label) : name(std::move(label)) {}
    void start(const QString &reader, const QString &file, const QJsonObject &locator = {}) {
        const auto endpoint = "Pinloom-test-" + uuid();
        server.setSocketOptions(QLocalServer::UserAccessOption);
        check(server.listen(endpoint), server.errorString());
        QStringList args{"--deskgrid-session", endpoint, file};
        if (!locator.isEmpty()) args << "--deskgrid-locator" << QString::fromUtf8(QJsonDocument(locator).toJson(QJsonDocument::Compact));
        process.start(reader, args);
        check(process.waitForStarted(5000), process.errorString());
        check(waitUntil([&]{ return server.hasPendingConnections(); }), name + " did not connect");
        peer = server.nextPendingConnection();
        ULONG pid{};
        check(GetNamedPipeClientProcessId(reinterpret_cast<HANDLE>(peer->socketDescriptor()), &pid)
              && pid == process.processId(), "Pipe client differs from launched PID");
        const auto hi = receive("hello");
        check(hi["pid"].toString().toLongLong() == pid && hi["contract"] == "deskgrid.pinloom/v1", "Wrong hello");
    }
    void send(QJsonObject op) {
        const auto data = QJsonDocument(op).toJson(QJsonDocument::Compact) + '\n';
        check(peer->write(data) == data.size(), name + " cannot send");
        peer->flush();
    }
    QJsonObject receive(const QString &expected) {
        check(waitUntil([&]{ return peer->canReadLine(); }, 15000), name + " timeout waiting for " + expected);
        const auto data = QJsonDocument::fromJson(peer->readLine()).object();
        logRecord(name, data);
        check(data["event"].toString() == expected, name + " expected " + expected + " got " +
              QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact)));
        return data;
    }
    QJsonObject op(const QString &cmd, const QString &event) { send({{"op",cmd}}); return receive(event); }
    void attach(HWND surface, bool invalid = false) {
        send({{"op","attach"},{"parent", QString::number(reinterpret_cast<quintptr>(surface))},
              {"parentPid",QString::number(invalid ? 0 : GetCurrentProcessId())}});
    }
    void ready(HWND surface) {
        attach(surface);
        frame = reinterpret_cast<HWND>(receive("ready")["hwnd"].toString().toULongLong());
        check(frame && owner(frame) == process.processId() && GetParent(frame) == surface && IsChild(surface, frame)
              && (GetWindowLongPtrW(frame, GWL_STYLE) & WS_CHILD), name + " did not supply its live child window");
    }
    void finished() { check(waitUntil([&]{ return process.state() == QProcess::NotRunning; }), name + " did not exit"); }
};
void command(HWND frame, WORD id) {
    DWORD_PTR result{};
    check(SendMessageTimeoutW(frame, WM_COMMAND, id, 0, SMTO_ABORTIFHUNG, 3000, &result),
          QString("Reader command %1 timed out").arg(id));
}
void selectText(Guest &g) {
    command(g.frame,295); // Fit page, single page
    command(g.frame,261); // First page
    const auto page = g.op("state","state")["pageBounds"].toArray();
    check(page.size()==4,"Missing page bounds");
    const auto canvas=FindWindowExW(g.frame,nullptr,L"SUMATRA_PDF_CANVAS",nullptr);
    const auto point=[&](double x,double y) {
        return MAKELPARAM(qRound(page[0].toDouble()+x*page[2].toDouble()/595.0),
                          qRound(page[1].toDouble()+y*page[3].toDouble()/842.0));
    };
    // The PDF generator draws the first baselines at 80 and 120 pt, plus its 10 pt margins.
    SendMessageW(canvas,WM_LBUTTONDOWN,MK_LBUTTON,point(62,84));
    SendMessageW(canvas,WM_MOUSEMOVE,MK_LBUTTON,point(140,86));
    SendMessageW(canvas,WM_MOUSEMOVE,MK_LBUTTON,point(202,124));
    SendMessageW(canvas,WM_LBUTTONUP,0,point(202,124));
    check(g.op("state","state")["textSelected"].toBool(),"A real PDF text drag did not select glyphs");
}
void sameView(const QJsonObject &a, const QJsonObject &b) {
    for (const char *key : {"page","scrollPage","zoom","x","y"})
        check(qAbs(a[key].toDouble()-b[key].toDouble()) < 1.5, QString("Lost reading position %1: %2 vs %3")
            .arg(key).arg(a[key].toDouble()).arg(b[key].toDouble()));
}
void expectError(const QString &reader, const QString &pdf, const QJsonObject &locator, HWND surface, const QString &part) {
    Guest g("error " + part);
    g.start(reader, pdf, locator);
    g.attach(surface);
    check(g.receive("error")["message"].toString().contains(part, Qt::CaseInsensitive), "Unexpected diagnostic");
    g.finished();
}
int pageOf(HWND frame, const QString &file) {
    auto data = QJsonDocument(QJsonObject{{"protocol","pinloom-reader/v1"},{"method","page-state"},{"file",file}}).toJson(QJsonDocument::Compact);
    COPYDATASTRUCT copy{0x504c4f4d, static_cast<DWORD>(data.size()), data.data()};
    DWORD_PTR p{};
    SendMessageTimeoutW(frame, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&copy), SMTO_BLOCK, 2000, &p);
    return static_cast<int>(p);
}

void test(const QString &reader, const QString &directory, bool relinkOnly) {
    check(QGuiApplication::platformName() == "windows", "Run with QT_QPA_PLATFORM=windows");
    checkVersion(reader);
    const QDir dir(directory);
    const auto source = dir.filePath("captured six pages.pdf");
    const auto file = dir.filePath("six pages ü.pdf");
    writePdf(source);
    check(QFile::copy(source,file), "Cannot copy the captured PDF");
    {
        QFile moved(file);
        check(moved.open(QIODevice::ReadWrite) && moved.setFileTime(QFileInfo(source).lastModified().addSecs(120),
            QFileDevice::FileModificationTime), "Cannot set a distinct replacement timestamp");
    }
    const auto original = QCryptographicHash::hash(bytes(file), QCryptographicHash::Sha256);
    const auto library = dir.filePath("test library");
    Pinloom::SqliteLibraryRepository db;
    check(db.open(QDir(library).filePath("pinloom.sqlite3")) && db.initialize(), db.lastError());
    Pinloom::Resource resource;
    resource.id = uuid(); resource.title = "Fixture"; resource.location = source; resource.kind = Pinloom::ResourceKind::Pdf;
    const QJsonArray region{40,80,250,120};
    auto rect = anchor(source, "region", {{"type","sumatrapdf.rect"},{"version",3},{"page",2},{"rect",region},
        {"unit","pt"},{"coordinateSpace","page-top-left"},{"document",stamp(source)}});
    auto page = anchor(source, "page", {{"type","pdf.page"},{"page",5},{"zoom",110}});
    resource.anchors = {rect,page};
    check(db.upsertResource(resource), db.lastError());
    const auto linked = Pinloom::AnchorLibraryManagementService(db).relinkResources({resource.id}, file);
    check(linked.success, linked.message);
    resource = db.findResource(resource.id).value();
    check(resource.location == file && QFileInfo(file).lastModified() != QFileInfo(source).lastModified(), "PDF relink was not persisted");
    logRecord("pdf-relinked", {{"source",stamp(source)},{"replacement",stamp(file)},{"anchorId",rect.id}});
    auto locator = [&](const Pinloom::Anchor &a){return QJsonObject{{"library",library},{"anchorId",a.id}};};
    QWidget window;
    window.setWindowTitle("Pinloom PDF node verification");
    window.resize(820, 640);
    window.show();
    HWND surface = reinterpret_cast<HWND>(window.winId());
    if (relinkOnly) {
        for (const QString &run : {QStringLiteral("open"), QStringLiteral("reopen")}) {
            Guest guest(run);
            guest.start(reader, file, locator(rect));
            guest.ready(surface);
            const auto view = guest.op("activate", "activated");
            check(toolbarPage(guest.frame) == 2 && view["selectionPage"] == 2
                  && view["selectionCount"].toInt() == 1 && view["rect"].toArray() == region,
                  run + " did not restore the relinked PDF rectangle on page 2");
            guest.op("release", "released");
            guest.finished();
        }
        logRecord("complete", {{"pdf", file}, {"anchorId", rect.id}, {"page", 2}, {"rect", region}});
        return;
    }
    QWidget second(nullptr, Qt::FramelessWindowHint);
    second.resize(100, 30); // The DeskGrid stack keeps its native surface hidden until ready.
    HWND other = reinterpret_cast<HWND>(second.winId());

    QProcess ordinary;
    ordinary.start(reader, {"-appdata",dir.filePath("independent-profile"),file});
    check(ordinary.waitForStarted(5000), ordinary.errorString());
    HWND independent{};
    check(waitUntil([&]{ independent=topWindow(ordinary.processId(), L"SUMATRA_PDF_FRAME"); return independent && pageOf(independent,file)>0; }), "Independent PDF did not open");
    command(independent, 259); // CmdGoToNextPage
    const int ordinaryPage = pageOf(independent,file);

    Guest a("rectangle"), b("page");
    a.start(reader,file,locator(rect)); a.ready(surface);
    auto av = a.op("activate","activated");
    check(av["selectionCount"].toInt()==1 && av["selectionPage"]==2 && av["rect"].toArray()==region, "Rectangle did not select exact coordinates");
    b.start(reader,file,locator(page)); b.ready(other);
    second.showFullScreen();
    QCoreApplication::processEvents();
    b.send({{"op","layout"}});
    auto bv = b.op("activate","activated");
    check(toolbarPage(b.frame)==5 && bv["page"]==5 && bv["zoom"].toInt()==110,
          "First fullscreen activation did not show page 5 at 110% in the native reader");
    QWidget lateSurface;
    lateSurface.resize(100, 30);
    Guest late("activation before the surface is visible");
    late.start(reader, file, locator(page));
    late.ready(reinterpret_cast<HWND>(lateSurface.winId()));
    late.send({{"op","activate"}});
    late.op("state","state");
    lateSurface.showFullScreen();
    QCoreApplication::processEvents();
    late.send({{"op","layout"}});
    const auto lateView = late.receive("activated");
    check(toolbarPage(late.frame)==5 && lateView["page"]==5 && lateView["zoom"].toInt()==110,
          "An early activation lost the anchor before the first visible layout");
    late.op("close","closed");
    late.finished();
    lateSurface.hide();
    check(a.process.processId()!=b.process.processId() && a.process.processId()!=ordinary.processId(), "Processes were reused");
    RECT actual{}, wanted{};
    window.resize(760,510); QCoreApplication::processEvents(); a.send({{"op","layout"}});
    check(waitUntil([&]{ GetClientRect(surface,&wanted); GetWindowRect(a.frame,&actual);
        return actual.right-actual.left==wanted.right && actual.bottom-actual.top==wanted.bottom; }), "Child did not resize");
    command(a.frame,292); // CmdZoomIn on the actual reader
    HWND canvas=FindWindowExW(a.frame,nullptr,L"SUMATRA_PDF_CANVAS",nullptr);
    check(canvas, "Missing live PDF canvas");
    POINT pt{150,160}; ClientToScreen(canvas,&pt);
    for (int i=0;i<14;++i) SendMessageW(canvas,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),MAKELPARAM(pt.x,pt.y));
    auto changed=a.op("state","state");
    check(changed["zoom"]!=av["zoom"] && (changed["y"]!=av["y"] || changed["scrollPage"]!=av["scrollPage"]), "Native scroll/zoom did not move the view");
    auto savedA=a.op("suspend","suspended");
    const auto pageCanvas = FindWindowExW(b.frame, nullptr, L"SUMATRA_PDF_CANVAS", nullptr);
    check(pageCanvas, "Missing page node canvas");
    SendMessageW(pageCanvas, WM_VSCROLL, SB_PAGEDOWN, 0);
    auto savedB=b.op("suspend","suspended");
    check(savedB["scrollPage"]!=bv["scrollPage"] || savedB["y"]!=bv["y"],
          "The page node did not scroll before suspend");
    check(!IsWindowVisible(a.frame) && !IsWindowVisible(b.frame), "Suspended reader still visible");
    second.hide();
    b.send({{"op","activate"}});
    b.op("state","state");
    second.showFullScreen();
    QCoreApplication::processEvents();
    b.send({{"op","layout"}});
    sameView(savedB,b.receive("activated"));
    check(toolbarPage(b.frame)==savedB["page"].toInt(), "The reopened page node lost its displayed page");
    sameView(savedA,a.op("activate","activated"));
    check(pageOf(independent,file)==ordinaryPage && !GetParent(independent), "An independent reader was redirected");
    logRecord("two node and independent window identities",{{"first",a.process.processId()},{"second",b.process.processId()},{"ordinary",ordinary.processId()},{"ordinaryPage",ordinaryPage}});

    b.op("release","released"); b.finished();
    Guest plain("file only"); plain.start(reader,file); plain.ready(other); plain.op("activate","activated");
    plain.op("close","closed"); plain.finished();

    Guest wrong("invalid parent"); wrong.start(reader,file); wrong.attach(other,true);
    wrong.receive("error"); wrong.finished();
    Guest cancel("cancel before attach"); cancel.start(reader,file); cancel.op("release","released"); cancel.finished();
    Guest earlyClose("close before attach"); earlyClose.start(reader,file); earlyClose.op("close","closed"); earlyClose.finished();
    expectError(reader,file,{{"anchorId",rect.id}},other,"absolute library");
    expectError(reader, file, {{"library",library},{"anchorId","missing"}},other,"missing");
    expectError(reader, file, {{"library",library},{"anchorId",rect.id},{"resourceId","wrong"}},other,"missing");
    expectError(reader, dir.filePath("missing.pdf"), {},other,"readable PDF");
    const auto otherFile=dir.filePath("different.pdf"); check(QFile::copy(file,otherFile),"Cannot create fixture copy");
    expectError(reader,otherFile,locator(rect),other,"different PDF");
    auto invalid=anchor(file,"out of range",{{"type","pdf.page"},{"page",880}});
    resource.anchors.append(invalid); check(db.upsertResource(resource),db.lastError());
    expectError(reader,file,locator(invalid),other,"no longer matches");
    auto fractional=anchor(file,"invalid fractional page",{{"type","pdf.page"},{"page",1.25}});
    resource.anchors.append(fractional); check(db.upsertResource(resource),db.lastError());
    expectError(reader,file,locator(fractional),other,"invalid page number");
    Guest obsolete("anchor removed while suspended");
    obsolete.start(reader,file,locator(page)); obsolete.ready(other);
    obsolete.op("activate","activated"); obsolete.op("suspend","suspended");
    check(db.softDeleteAnchor(resource.id,page),db.lastError());
    obsolete.send({{"op","activate"}});
    check(obsolete.receive("error")["message"].toString().contains("recycle bin"),"Removed anchor reported as live");
    obsolete.receive("released"); obsolete.finished();
    check(db.restoreAnchor(resource.id,page),db.lastError());
    Guest retry("retry restored anchor");
    auto fullLocator=locator(page); fullLocator.insert("resourceId",resource.id);
    retry.start(reader,file,fullLocator); retry.ready(other);
    check(retry.op("activate","activated")["page"]==5,"Retry did not resolve the restored anchor");
    retry.op("close","closed"); retry.finished();

    // Commands from the pinned paired reader's Commands.h exercise its real menu handlers.
    selectText(a);
    PostMessageW(a.frame,WM_COMMAND,712,0); // Opens a real capture card, which calls back into the host window.
    HWND card{};
    check(waitUntil([&]{ card=topWindow(a.process.processId(),L"PinloomCaptureCard"); return card!=nullptr; }), "Text capture card did not open");
    const HWND edit=GetDlgItem(card,1204);
    const wchar_t *draftName=L"Unsaved DeskGrid text draft";
    SendMessageW(edit,WM_SETTEXT,0,reinterpret_cast<LPARAM>(draftName));
    a.op("close","closeCanceled");
    a.op("suspend","suspended");
    check(!IsWindowVisible(card),"Draft dialog was not suspended");
    a.op("activate","activated");
    wchar_t text[100]{};
    SendMessageW(edit,WM_GETTEXT,100,reinterpret_cast<LPARAM>(text));
    check(IsWindowVisible(card) && wcscmp(text,draftName)==0,"Draft was lost on resume");
    QJsonObject draft;
    check(waitUntil([&]{
        QDirIterator it(library,{"*.json"},QDir::Files,QDirIterator::Subdirectories);
        while (it.hasNext()) {
            QFile f(it.next()); if (!f.open(QIODevice::ReadOnly)) continue;
            auto obj=QJsonDocument::fromJson(f.readAll()).object();
            if (obj["name"]=="Unsaved DeskGrid text draft") { draft=obj; return true; }
        }
        return false;
    }),"Unsaved draft was not persisted");
    auto exact=QJsonDocument::fromJson(draft["locator"].toString().toUtf8()).object();
    exact["document"]=stamp(file); exact["provenance"]=QJsonObject{{"adapter","sumatra-pinloom/v1"}};
    auto textAnchor=anchor(file,"captured text",exact);
    resource.anchors.append(textAnchor); check(db.upsertResource(resource),db.lastError());
    Guest textNode("exact native text"); textNode.start(reader,file,locator(textAnchor)); textNode.ready(other);
    auto textState=textNode.op("activate","activated");
    check(textState["selectionCount"].toInt()>1 && textState["rect"]==exact["rect"],"Exact native text was not selected");
    textNode.op("suspend","suspended"); textNode.peer->abort(); textNode.finished();
    exact["text"]="changed selected text";
    auto stale=anchor(file,"invalid range",exact); resource.anchors.append(stale); check(db.upsertResource(resource),db.lastError());
    expectError(reader,file,locator(stale),other,"no longer matches");
    a.op("release","released");
    check(IsWindow(a.frame) && !GetParent(a.frame) && IsWindowVisible(card),"Released capture did not retain the same frame and card");
    SendMessageW(edit,WM_GETTEXT,100,reinterpret_cast<LPARAM>(text));
    check(wcscmp(text,draftName)==0,"Released draft changed");
    PostMessageW(card,WM_COMMAND,IDCANCEL,0);
    check(waitUntil([&]{return !IsWindow(card);}),"Draft did not cancel");
    PostMessageW(a.frame,WM_CLOSE,0,0); a.finished();

    Guest annotations("unsaved annotations"); annotations.start(reader,file,locator(rect)); annotations.ready(other);
    annotations.op("activate","activated"); selectText(annotations); command(annotations.frame,345);
    const auto dirty=annotations.op("state","state");
    check(dirty["dirty"].toBool(),"Native highlight was not created");
    annotations.send({{"op","close"}});
    HWND dialog{};
    check(waitUntil([&]{dialog=topWindow(annotations.process.processId(),L"#32770");return dialog!=nullptr;}),"Missing native annotation save prompt");
    PostMessageW(dialog,WM_USER+102,IDCANCEL,0); // TDM_CLICK_BUTTON
    annotations.receive("closeCanceled");
    check(annotations.op("suspend","suspended")["dirty"].toBool(), "Cancelled close lost edits");
    check(annotations.op("activate","activated")["dirty"].toBool(),"Resume lost the annotation");
    annotations.peer->abort();
    check(waitUntil([&]{return IsWindow(annotations.frame) && !GetParent(annotations.frame) && IsWindowVisible(annotations.frame);}),"Disconnect lost the unsaved reader");
    check(QCryptographicHash::hash(bytes(file),QCryptographicHash::Sha256)==original,"Cancel or release wrote the PDF");
    command(annotations.frame,270); // CmdSaveAnnotations
    check(waitUntil([&]{return QCryptographicHash::hash(bytes(file),QCryptographicHash::Sha256)!=original;}),"Retained annotations could not be saved");
    PostMessageW(annotations.frame,WM_CLOSE,0,0); annotations.finished();
    expectError(reader,file,locator(rect),other,"changed");
    check(!QFileInfo::exists(QDir(library).filePath("pinloom_clip.sqlite3")), "PDF reading created or migrated a Saved Clip database");
    PostMessageW(independent,WM_CLOSE,0,0);
    check(waitUntil([&]{return ordinary.state()==QProcess::NotRunning;}),"Independent window did not close");
    logRecord("complete",{{"pdf",file},{"fixturePdfPages",6},{"library",library},
        {"originalSha256",QString::fromLatin1(original.toHex())},
        {"savedSha256",QString::fromLatin1(QCryptographicHash::hash(bytes(file),QCryptographicHash::Sha256).toHex())}});
}
}

int main(int argc, char **argv) {
    QApplication app(argc,argv);
    const auto args = app.arguments();
    const bool relinkOnly = args.size() == 4 && args[3] == "--relink-only";
    if (args.size() != 3 && !relinkOnly) {
        qCritical("Usage: pinloom_deskgrid_pdf_native_test <paired-reader.exe> <evidence-directory> [--relink-only]");
        return 2;
    }
    QDir().mkpath(app.arguments()[2]);
    QTemporaryDir run(QDir(app.arguments()[2]).filePath("run-XXXXXX")); run.setAutoRemove(false);
    evidence.setFileName(QDir(run.path()).filePath("events.jsonl"));
    if (!run.isValid() || !evidence.open(QIODevice::WriteOnly)) return 2;
    qInfo().noquote()<<evidence.fileName();
    try { test(QFileInfo(args[1]).absoluteFilePath(),run.path(),relinkOnly); }
    catch (const std::exception &e) { logRecord("FAILED",{{"reason",e.what()}}); qCritical("%s",e.what()); return 1; }
    return 0;
}
