#include "pinloom/widgets/AnchorLibraryWindow.h"
#include "pinloom/widgets/AnchorLocatorPreviewWidget.h"
#include "pinloom/widgets/PdfLocatorPreviewRenderer.h"
#include "pinloom/widgets/PinloomHostBridge.h"
#include "pinloom/core/AnchorLocator.h"
#include "pinloom/core/SumatraPdfCommand.h"
#include "pinloom/core/InMemoryLibraryRepository.h"
#include "pinloom/widgets/NativePdfReader.h"
#include "pinloom/widgets/SumatraPdfViewerAdapter.h"

#include <QApplication>
#include <QColor>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLockFile>
#include <QLocalSocket>
#include <QJsonDocument>
#include <QJsonArray>
#include <QDateTime>
#include <QScopeGuard>
#include <QPointer>
#include <QProcess>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>
#include <atomic>
#include <memory>
#include <vector>

using namespace Pinloom;

namespace {

bool writeFile(const QString &path, const QByteArray &contents = {})
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

// The test executable also acts as a deterministic renderer. Files control when
// a page may finish, so scheduling assertions do not depend on rendering speed.
int rendererHelper(const QStringList &arguments)
{
    const int outputIndex = arguments.indexOf(QStringLiteral("-o"));
    const int optionIndex = arguments.indexOf(QStringLiteral("-O"));
    if (outputIndex < 0 || optionIndex < 0 || arguments.size() < 4) return 90;
    const QString source = arguments.at(arguments.size() - 2);
    const int page = arguments.last().toInt();
    const int dpi = arguments.at(optionIndex + 1).section(QLatin1Char('='), 1).toInt();
    const QDir directory = QFileInfo(source).dir();
    const QString identity = QStringLiteral("%1-%2-%3")
                                 .arg(page).arg(dpi).arg(QCoreApplication::applicationPid());
    QLockFile active(directory.filePath(QStringLiteral("renderer.lock")));
    if (!active.tryLock(0)) {
        writeFile(directory.filePath(QStringLiteral("overlap-%1").arg(identity)));
        return 91;
    }
    if (!writeFile(directory.filePath(QStringLiteral("started-%1").arg(identity)))) return 92;
    if (page == 98) return 7;
    const QString release = directory.filePath(QStringLiteral("release-%1-%2").arg(page).arg(dpi));
    QElapsedTimer safetyDeadline;
    safetyDeadline.start();
    while (!QFileInfo::exists(release)
           && !QFileInfo::exists(directory.filePath(QStringLiteral("release-all")))) {
        if (safetyDeadline.elapsed() > 30000) return 93;
        QThread::msleep(5);
    }
    QImage image(dpi, 40 + page * 10, QImage::Format_RGB32);
    image.fill(QColor::fromHsv((page * 60) % 360, 200, 220));
    if (!image.save(arguments.at(outputIndex + 1))) return 94;
    if (!writeFile(directory.filePath(QStringLiteral("finished-%1").arg(identity)))) return 95;
    return 0;
}

struct PreviewFixture {
    QTemporaryDir directory;
    Resource resource;
    PdfLocatorPreviewRenderOptions renderOptions;

    ~PreviewFixture()
    {
        // A failing assertion must not leave the helper waiting for its gate.
        if (directory.isValid()) writeFile(directory.filePath(QStringLiteral("release-all")));
    }

    bool initialize(int pages = 3)
    {
        if (!directory.isValid()) return false;
        resource.id = QStringLiteral("preview-file");
        resource.title = QStringLiteral("Preview fixture");
        resource.kind = ResourceKind::Pdf;
        resource.location = directory.filePath(QStringLiteral("fixture.pdf"));
        if (!writeFile(resource.location, "%PDF-1.4\npreview fixture\n")) return false;
        for (int page = 1; page <= pages; ++page) {
            Anchor anchor;
            anchor.id = QStringLiteral("preview-anchor-%1").arg(page);
            anchor.name = QStringLiteral("Page %1").arg(page);
            anchor.targetFile = resource.location;
            anchor.locatorType = QStringLiteral("sumatrapdf.page");
            anchor.locatorJson = QStringLiteral("{\"page\":%1}").arg(page);
            resource.anchors.append(anchor);
        }
        renderOptions.rendererExecutablePath = QCoreApplication::applicationFilePath();
        renderOptions.cacheDirectory = directory.filePath(QStringLiteral("cache"));
        renderOptions.timeoutMilliseconds = 15000;
        return true;
    }

    AnchorLibraryWindowOptions windowOptions()
    {
        AnchorLibraryWindowOptions options;
        options.filesProvider = [this] {
            AnchorLibraryFile file;
            file.resource = resource;
            for (const Anchor &anchor : resource.anchors) file.anchors.append({resource.id, anchor});
            return QList<AnchorLibraryFile>{file};
        };
        options.pdfPreviewOptionsProvider = [this] { return renderOptions; };
        return options;
    }

    int count(const QString &pattern) const
    {
        return QDir(directory.path()).entryList({pattern}, QDir::Files).size();
    }

    int started(int page = 0, int dpi = 0) const
    {
        return count(QStringLiteral("started-%1-%2-*")
                         .arg(page ? QString::number(page) : QStringLiteral("*"),
                              dpi ? QString::number(dpi) : QStringLiteral("*")));
    }

    bool release(int page, int dpi = 144) const
    {
        return writeFile(directory.filePath(QStringLiteral("release-%1-%2").arg(page).arg(dpi)));
    }

    bool rendererIdle() const
    {
        QLockFile lock(directory.filePath(QStringLiteral("renderer.lock")));
        return lock.tryLock(0);
    }
};

} // namespace

class PdfLocatorPreviewTest final : public QObject {
    Q_OBJECT

private slots:
    void legacyRegionMatchesNavigation_data();
    void legacyRegionMatchesNavigation();
    void duplicateRequestReusesRenderAndExpands();
    void selectionChangeDuringCaptureDiscardsOldPreview();
    void selectionKeepsOnlyLatestPendingPreview();
    void changedInputDoesNotReuseActiveRender_data();
    void changedInputDoesNotReuseActiveRender();
    void hiddenAndDestroyedWindowsCancelRendering();
    void rendererCancellationStopsWorkWithoutPublishingCache();
    void rendererReportsTimeoutAndProcessFailure_data();
    void rendererReportsTimeoutAndProcessFailure();
    void hostCoalescesCancelsAndStaysResponsive();
    void hostRejectsChangedAnchorAndBoundsQueue();
    void pairedRuntimeGeometryAndFreshness();
    void pairedReaderLegacyNavigation();
    void pairedReaderIsolatesProfileState();
};

static void connectPreview(QLocalSocket &socket, const QString &server, int page)
{
    socket.connectToServer(server);
    socket.waitForConnected(500);
    const QJsonObject request{{"protocol", "pinloom-host/v1"}, {"requestId", QString::number(page)},
        {"method", "resolve"}, {"params", QJsonObject{{"identity", QJsonObject{{"resourceId", "preview-file"},
        {"anchorId", QStringLiteral("preview-anchor-%1").arg(page)}}}}}};
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket.flush();
}

static PinloomHostBridgeCallbacks previewCallbacks(PreviewFixture &fixture)
{
    for (auto &anchor : fixture.resource.anchors) {
        anchor.locatorType = QStringLiteral("sumatrapdf.rect");
        auto json = QJsonDocument::fromJson(anchor.locatorJson.toUtf8()).object();
        json.insert(QStringLiteral("rect"), QJsonArray{0,0,20,20});
        anchor.locatorJson = QString::fromUtf8(QJsonDocument(json).toJson(QJsonDocument::Compact));
    }
    PinloomHostBridgeCallbacks callbacks;
    callbacks.resolve = [&fixture](const PinloomHostIdentity &identity) -> std::optional<PinloomHostDocument> {
        for (const auto &anchor : fixture.resource.anchors)
            if (anchor.id == identity.anchorId)
                return pinloomHostDocumentForResource(fixture.resource, anchor, {}, fixture.renderOptions, true);
        return {};
    };
    return callbacks;
}

void PdfLocatorPreviewTest::hostCoalescesCancelsAndStaysResponsive()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(3));
    auto callbacks = previewCallbacks(fixture);
    PinloomHostBridgeOptions options;
    options.serverName = QStringLiteral("pinloom-preview-async-%1").arg(QCoreApplication::applicationPid());
    auto server = std::make_unique<PinloomHostBridgeServer>(options, callbacks);
    QVERIFY(server->start());
    QLocalSocket a, b;
    connectPreview(a, options.serverName, 1);
    connectPreview(b, options.serverName, 1);
    QTRY_COMPARE(fixture.started(1), 1);
    QTest::qWait(100);
    QCOMPARE(fixture.started(), 1);
    QLocalSocket ping;
    ping.connectToServer(options.serverName); QVERIFY(ping.waitForConnected(500));
    ping.write("{\"protocol\":\"pinloom-host/v1\",\"method\":\"capabilities\"}\n"); ping.flush();
    QTRY_VERIFY(ping.bytesAvailable() > 0);
    QVERIFY(QJsonDocument::fromJson(ping.readAll()).object()["ok"].toBool());
    a.abort();
    QTest::qWait(100);
    QCOMPARE(fixture.started(), 1);
    QVERIFY(fixture.release(1));
    QTRY_VERIFY(b.bytesAvailable() > 0);
    const auto ready = QJsonDocument::fromJson(b.readAll()).object()["result"].toObject()["preview"].toObject();
    QCOMPARE(ready["state"].toString(), QStringLiteral("ready"));
    QVERIFY(!ready["sourceVersion"].toString().isEmpty());
    QLocalSocket c;
    connectPreview(c, options.serverName, 2);
    QTRY_COMPARE(fixture.started(2), 1);
    c.abort();
    QTRY_VERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.count(QStringLiteral("finished-2-*")), 0);
    QLocalSocket d;
    connectPreview(d, options.serverName, 3);
    QTRY_COMPARE(fixture.started(3), 1);
    server.reset();
    QTRY_VERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.count(QStringLiteral("finished-3-*")), 0);
}

void PdfLocatorPreviewTest::hostRejectsChangedAnchorAndBoundsQueue()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(6));
    auto callbacks = previewCallbacks(fixture);
    PinloomHostBridgeOptions options;
    options.serverName = QStringLiteral("pinloom-preview-bounds-%1").arg(QCoreApplication::applicationPid());
    PinloomHostBridgeServer server(options, callbacks);
    QVERIFY(server.start());
    QLocalSocket sockets[6];
    connectPreview(sockets[0], options.serverName, 1);
    QTRY_COMPARE(fixture.started(1), 1);
    for (int i = 1; i < 6; ++i) connectPreview(sockets[i], options.serverName, i + 1);
    QTRY_VERIFY(sockets[5].bytesAvailable() > 0);
    const auto busy = QJsonDocument::fromJson(sockets[5].readAll()).object()["result"].toObject()["preview"].toObject();
    QCOMPARE(busy["state"].toString(), QStringLiteral("unavailable"));
    QVERIFY(busy["error"].toString().contains(QStringLiteral("busy")));
    fixture.resource.anchors[0].locatorJson = QStringLiteral("{\"page\":1,\"rect\":[2,2,22,22]}");
    for (int i = 1; i < 5; ++i) sockets[i].abort();
    QVERIFY(fixture.release(1));
    QTRY_VERIFY(sockets[0].bytesAvailable() > 0);
    const auto changed = QJsonDocument::fromJson(sockets[0].readAll()).object()["result"].toObject()["preview"].toObject();
    QCOMPARE(changed["state"].toString(), QStringLiteral("unavailable"));
    QVERIFY(changed["filePath"].toString().isEmpty());
    QTRY_VERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.started(), 1);
}

void PdfLocatorPreviewTest::legacyRegionMatchesNavigation_data()
{
    QTest::addColumn<QByteArray>("geometry");
    QTest::addColumn<bool>("valid");
    QTest::newRow("rect") << QByteArray("\"rect\":[10,12,40,32]") << true;
    QTest::newRow("region") << QByteArray("\"region\":[10,12,30,20]") << true;
    QTest::newRow("viewrect") << QByteArray("\"viewrect\":[10,12,30,20]") << true;
    QTest::newRow("negative-width") << QByteArray("\"region\":[10,12,-30,20]") << false;
    QTest::newRow("inverted-rect") << QByteArray("\"rect\":[40,12,10,32]") << false;
    QTest::newRow("empty-region") << QByteArray("\"viewrect\":[10,12,0,20]") << false;
    QTest::newRow("nonfinite") << QByteArray("\"region\":[\"inf\",12,30,20]") << false;
    QTest::newRow("overflowing-region") << QByteArray("\"region\":[1e308,12,1e308,20]") << false;
}

void PdfLocatorPreviewTest::legacyRegionMatchesNavigation()
{
    QFETCH(QByteArray, geometry);
    QFETCH(bool, valid);
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(1));
    QVERIFY(writeFile(fixture.directory.filePath("release-all")));
    auto anchor = fixture.resource.anchors.first();
    anchor.locatorType = "sumatrapdf.rect";
    anchor.locatorJson = QString::fromUtf8("{\"page\":1," + geometry + '}');
    fixture.renderOptions.resolutionDpi = 72;
    fixture.renderOptions.contextPaddingPoints = 0;
    fixture.renderOptions.drawSelectionBorder = false;
    const auto preview = renderPdfLocatorPreview(fixture.resource, anchor, fixture.renderOptions);
    QCOMPARE(preview.success(), valid);
    const auto region = anchorLocatorRegion(anchor);
    QCOMPARE(region.has_value(), valid);
    if (valid) {
        QCOMPARE(*region, QRectF(10, 12, 30, 20));
        QCOMPARE(preview.locatorRectangle, *region);
        QCOMPARE(preview.image.size(), QSize(30, 20));
        const auto jump = buildSumatraPdfCommand(anchor, fixture.resource.location);
        QVERIFY2(jump.success(), qPrintable(jump.error));
    }
}

void PdfLocatorPreviewTest::pairedRuntimeGeometryAndFreshness()
{
    const QString fixturePath = qEnvironmentVariable("PINLOOM_GEOMETRY_FIXTURE");
    if (fixturePath.isEmpty()) QSKIP("Set PINLOOM_GEOMETRY_FIXTURE for real paired runtime validation");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString pdf = directory.filePath(QStringLiteral("geometry.pdf"));
    QVERIFY(QFile::copy(QDir(fixturePath).filePath(QStringLiteral("geometry.pdf")), pdf));
    QFile cases(QDir(fixturePath).filePath(QStringLiteral("cases.json")));
    QVERIFY(cases.open(QIODevice::ReadOnly));
    const auto geometries = QJsonDocument::fromJson(cases.readAll()).array();
    QVERIFY(geometries.size() >= 6);
    Resource resource;
    resource.kind = ResourceKind::Pdf; resource.location = pdf;
    Anchor anchor;
    anchor.targetFile = pdf; anchor.locatorType = QStringLiteral("sumatrapdf.rect");
    PdfLocatorPreviewRenderOptions options;
    options.rendererExecutablePath = qEnvironmentVariable("PINLOOM_REAL_PREVIEW_RUNTIME");
    options.cacheDirectory = directory.filePath(QStringLiteral("cache"));
    options.contextPaddingPoints = 0; options.drawSelectionBorder = false;
    const QFileInfo info(pdf);
    for (const auto &value : geometries) {
        auto locator = value.toObject();
        locator.insert("type", "sumatrapdf.rect"); locator.insert("version", 3);
        locator.insert("unit", "pt"); locator.insert("coordinateSpace", "page-top-left");
        locator.insert("document", QJsonObject{{"size", QString::number(info.size())},
            {"modifiedMilliseconds", QString::number(info.lastModified().toMSecsSinceEpoch())}});
        anchor.locatorJson = QString::fromUtf8(QJsonDocument(locator).toJson(QJsonDocument::Compact));
        QElapsedTimer elapsed; elapsed.start();
        const auto cold = renderPdfLocatorPreview(resource, anchor, options);
        const auto coldMs = elapsed.elapsed();
        QVERIFY2(cold.success(), qPrintable(cold.error)); QVERIFY(cold.cropped); QVERIFY(!cold.fromCache);
        const QColor color = cold.image.pixelColor(cold.image.width()/2, cold.image.height()/2);
        QVERIFY2(color.green() > 130 && color.green() > color.red() + 60 && color.green() > color.blue() + 40, qPrintable(color.name()));
        elapsed.restart();
        const auto hot = renderPdfLocatorPreview(resource, anchor, options);
        const auto hotMs = elapsed.elapsed();
        QVERIFY2(hot.success(), qPrintable(hot.error)); QVERIFY(hot.fromCache);
        for (const auto *key : {"region", "viewrect"}) {
            auto legacy = locator;
            const auto rect = legacy.take("rect").toArray();
            legacy.insert("version", 2);
            legacy.insert(key, QJsonArray{rect[0], rect[1], rect[2].toDouble() - rect[0].toDouble(), rect[3].toDouble() - rect[1].toDouble()});
            Anchor old = anchor;
            old.locatorJson = QString::fromUtf8(QJsonDocument(legacy).toJson(QJsonDocument::Compact));
            const auto oldPreview = renderPdfLocatorPreview(resource, old, options);
            QVERIFY2(oldPreview.success(), qPrintable(oldPreview.error));
            QCOMPARE(oldPreview.locatorRectangle, cold.locatorRectangle);
            QCOMPARE(oldPreview.image, cold.image);
            QCOMPARE(anchorLocatorRegion(old), anchorLocatorRegion(anchor));
            QVERIFY(buildSumatraPdfCommand(old, resource.location).success());
        }
        qInfo() << "REAL_PREVIEW" << locator["page"].toInt() << cold.image.size() << "coldMs" << coldMs << "hotMs" << hotMs;
        const QString evidence = qEnvironmentVariable("PINLOOM_PREVIEW_EVIDENCE");
        if (!evidence.isEmpty()) { QDir().mkpath(evidence); QVERIFY(cold.image.save(QDir(evidence).filePath(QStringLiteral("region-%1.png").arg(cold.page)))); }
        // A changed locator must not reuse an image, even if the PDF is unchanged.
        locator.insert("rotation", (locator["rotation"].toInt() + 90) % 360);
        Anchor bad = anchor; bad.locatorJson = QString::fromUtf8(QJsonDocument(locator).toJson(QJsonDocument::Compact));
        const auto invalid = renderPdfLocatorPreview(resource, bad, options);
        QVERIFY(!invalid.success()); QVERIFY(invalid.error.contains(QStringLiteral("geometry changed")));
    }
    const QString cache = pdfLocatorPreviewCacheFilePath(resource, anchor, options);
    QVERIFY(writeFile(cache, "broken png"));
    const auto repaired = renderPdfLocatorPreview(resource, anchor, options);
    QVERIFY(repaired.success()); QVERIFY(!repaired.fromCache);
    QFile changed(pdf); QVERIFY(changed.open(QIODevice::Append)); changed.write("\n% changed\n"); changed.close();
    const auto stale = renderPdfLocatorPreview(resource, anchor, options);
    QVERIFY(!stale.success()); QVERIFY(stale.image.isNull()); QVERIFY(stale.error.contains(QStringLiteral("changed since capture")));
    QVERIFY(QFile::remove(pdf));
    const auto missing = renderPdfLocatorPreview(resource, anchor, options);
    QVERIFY(!missing.success()); QVERIFY(missing.image.isNull()); QVERIFY(missing.error.contains(QStringLiteral("missing")));
}

void PdfLocatorPreviewTest::pairedReaderLegacyNavigation()
{
    const QString runtime = qEnvironmentVariable("PINLOOM_REAL_READER_RUNTIME");
    if (runtime.isEmpty()) QSKIP("Set PINLOOM_REAL_READER_RUNTIME for isolated reader navigation");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    // A private executable path and profile cannot reuse a user's reader window.
    const QString reader = directory.filePath("SumatraPDF.exe");
    const QString profile = directory.filePath("profile");
    const QString pdf = directory.filePath("geometry.pdf");
    QVERIFY(QFile::copy(runtime, reader));
    QVERIFY(QDir().mkpath(profile));
    const QDir fixture(qEnvironmentVariable("PINLOOM_GEOMETRY_FIXTURE"));
    QVERIFY(QFile::copy(fixture.filePath("geometry.pdf"), pdf));
    QFile cases(fixture.filePath("cases.json"));
    QVERIFY(cases.open(QIODevice::ReadOnly));
    const auto geometries = QJsonDocument::fromJson(cases.readAll()).array();
    QVERIFY(geometries.size() >= 6);

    std::vector<std::unique_ptr<QProcess>> children;
    const auto closeReaders = qScopeGuard([&] {
        for (auto &child : children) {
            if (child->state() == QProcess::NotRunning) continue;
            child->terminate();
            if (!child->waitForFinished(2000)) {
                child->kill(); // Only processes started by this fixture.
                child->waitForFinished(2000);
            }
        }
    });
    SumatraPdfCommand launched;
    SumatraPdfViewerAdapterOptions options;
    options.navigationTimeoutMilliseconds = 10000;
    options.navigationPollMilliseconds = 100;
    options.launchHandler = [&](const SumatraPdfCommand &command, QString *error) {
        launched = command;
        QStringList arguments = command.arguments;
        arguments.prepend(profile);
        arguments.prepend("-appdata");
        auto child = std::make_unique<QProcess>();
        child->start(reader, arguments);
        const bool started = child->waitForStarted(3000);
        if (!started && error) *error = child->errorString();
        children.push_back(std::move(child));
        return started;
    };
    options.navigationStateProvider = [&](int timeout) {
        return requestPairedPdfReaderState(reader, profile, launched.filePath, launched.page, timeout);
    };
    InMemoryLibraryRepository repository;
    SumatraPdfViewerAdapter adapter(repository, options);
    for (const auto &value : geometries) {
        for (const auto *key : {"rect", "region", "viewrect"}) {
            auto locator = value.toObject();
            const auto rect = locator["rect"].toArray();
            const QRectF expected(rect[0].toDouble(), rect[1].toDouble(),
                rect[2].toDouble() - rect[0].toDouble(), rect[3].toDouble() - rect[1].toDouble());
            if (QString::fromLatin1(key) != "rect") {
                locator.remove("rect");
                locator.insert(key, QJsonArray{expected.x(), expected.y(), expected.width(), expected.height()});
            }
            locator.insert("type", "sumatrapdf.rect");
            locator.insert("coordinateSpace", "page-top-left");
            PdfViewerOpenRequest request;
            request.anchor.targetFile = pdf;
            request.anchor.locatorType = "sumatrapdf.rect";
            request.anchor.locatorJson = QString::fromUtf8(QJsonDocument(locator).toJson(QJsonDocument::Compact));
            request.cacheDirectory = directory.filePath("copies");
            const auto command = buildSumatraPdfCommand(request.anchor, pdf);
            QVERIFY2(command.success(), qPrintable(command.error));
            QCOMPARE(command.command.highlightRect, expected);
            QCOMPARE(anchorLocatorRegion(request.anchor), std::optional<QRectF>(expected));
            std::optional<PdfViewerOpenResult> completed;
            PdfViewerOpenCallbacks callbacks;
            callbacks.completed = [&](const PdfViewerOpenResult &result) { completed = result; };
            const auto start = adapter.open(request, callbacks);
            QVERIFY2(start.accepted(), qPrintable(start.error));
            QTRY_VERIFY_WITH_TIMEOUT(completed.has_value(), 15000);
            QVERIFY2(completed->succeeded(), qPrintable(completed->message + " " + completed->diagnostics));
            const auto state = requestPairedPdfReaderState(reader, profile, launched.filePath, launched.page, 500);
            QVERIFY2(state.success(), qPrintable(state.error));
            QCOMPARE(state.page, locator["page"].toInt());
            qInfo() << "REAL_READER_LEGACY" << key << state.page << expected << completed->message;
        }
    }
}

void PdfLocatorPreviewTest::pairedReaderIsolatesProfileState()
{
    const QString runtime = qEnvironmentVariable("PINLOOM_REAL_READER_RUNTIME");
    const QString fixture = qEnvironmentVariable("PINLOOM_GEOMETRY_FIXTURE");
    if (runtime.isEmpty() || fixture.isEmpty()) QSKIP("Set the paired reader and geometry fixture for native window tests");
    QTemporaryDir directory;
    const QString reader = directory.filePath("SumatraPDF.exe");
    const QString pdf = directory.filePath("shared.pdf");
    QVERIFY(QFile::copy(runtime, reader));
    QVERIFY(QFile::copy(QDir(fixture).filePath("geometry.pdf"), pdf));
    const QString a = directory.filePath("library A/reader-profile");
    const QString b = directory.filePath("library B/reader-profile");
    QVERIFY(QDir().mkpath(a) && QDir().mkpath(b));
    QProcess first, second;
    const auto closeReaders = qScopeGuard([&] {
        for (auto *child : {&first, &second}) {
            if (child->state() == QProcess::NotRunning) continue;
            child->terminate();
            if (!child->waitForFinished(2000)) { child->kill(); child->waitForFinished(2000); }
        }
    });
    auto page = [&](const QString &profile) {
        return requestPairedPdfReaderState(reader, profile, pdf, 0, 300).page;
    };
    first.start(reader, {"-appdata", a, "-page", "1", pdf});
    QVERIFY(first.waitForStarted());
    QTRY_COMPARE_WITH_TIMEOUT(page(a), 1, 10000);
    QVERIFY(page(b) <= 0);
    QVERIFY(page({}) <= 0);
    second.start(reader, {"-appdata", b, "-page", "2", pdf});
    QVERIFY(second.waitForStarted());
    QTRY_COMPARE_WITH_TIMEOUT(page(b), 2, 10000);
    QCOMPARE(page(a), 1);
}

void PdfLocatorPreviewTest::duplicateRequestReusesRenderAndExpands()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(2));
    AnchorLibraryWindow window(fixture.windowOptions());
    window.show();
    QTRY_COMPARE(fixture.started(1), 1);
    QVERIFY(window.previewSelectedAnchor());
    QVERIFY(window.previewSelectedAnchor());
    QVERIFY(fixture.release(1));
    auto *preview = window.findChild<AnchorLocatorPreviewWidget *>();
    QVERIFY(preview);
    QTRY_VERIFY(preview->hasScreenshot());
    const QPointer<QDialog> expanded = window.findChild<QDialog *>(QStringLiteral("anchorLocatorExpandedPreview"));
    QVERIFY(expanded);
    QVERIFY(expanded->isVisible());
    fixture.resource.anchors[0].name = QStringLiteral("Renamed page");
    window.refreshLibrary();
    QVERIFY(expanded && expanded->isVisible());
    QVERIFY(expanded->windowTitle().contains(QStringLiteral("Renamed page")));
    QVERIFY(window.previewSelectedAnchor());
    QCOMPARE(window.findChild<QDialog *>(QStringLiteral("anchorLocatorExpandedPreview")), expanded.data());
    QCOMPARE(fixture.started(1), 1);
    QCOMPARE(fixture.count(QStringLiteral("overlap-*")), 0);
    QCOMPARE(fixture.count(QStringLiteral("finished-*")), 1);
    QVERIFY(window.selectIdentity(fixture.resource.id, fixture.resource.anchors[1].id));
    QVERIFY(!expanded || !expanded->isVisible());
    QVERIFY(!preview->hasScreenshot());
}

void PdfLocatorPreviewTest::selectionChangeDuringCaptureDiscardsOldPreview()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(2));
    fixture.resource.kind = ResourceKind::File;
    fixture.resource.location = fixture.directory.filePath(QStringLiteral("document.txt"));
    for (Anchor &anchor : fixture.resource.anchors) {
        anchor.targetFile = fixture.resource.location;
        anchor.locatorType = QStringLiteral("text.line");
    }
    auto options = fixture.windowOptions();
    AnchorLibraryWindow *activeWindow = nullptr;
    bool selectionChanged = false;
    options.locatorPreviewHandler = [&](const AnchorLibraryFile &, const AnchorLibraryAnchor &, QString *) {
        activeWindow->refreshLibrary();
        selectionChanged = activeWindow->selectIdentity(fixture.resource.id, fixture.resource.anchors[1].id);
        QPixmap image(24, 24);
        image.fill(Qt::green);
        return image;
    };
    AnchorLibraryWindow window(options);
    activeWindow = &window;
    window.show();
    QVERIFY(window.selectIdentity(fixture.resource.id, fixture.resource.anchors[0].id));
    QVERIFY(!window.previewSelectedAnchor());
    QVERIFY(selectionChanged);
    const auto *preview = window.findChild<AnchorLocatorPreviewWidget *>();
    QVERIFY(preview);
    QVERIFY(!preview->hasScreenshot());
    QVERIFY(!window.findChild<QDialog *>(QStringLiteral("anchorLocatorExpandedPreview")));
}

void PdfLocatorPreviewTest::selectionKeepsOnlyLatestPendingPreview()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize());
    AnchorLibraryWindow window(fixture.windowOptions());
    window.show();
    QTRY_COMPARE(fixture.started(1), 1);
    // Stay in one GUI turn: B must be replaced before the active A completion
    // can dispatch pending work, even if A's worker has already noticed cancel.
    QVERIFY(window.selectAnchorAt(1));
    QVERIFY(window.previewSelectedAnchor());
    QVERIFY(window.selectAnchorAt(2));
    QVERIFY(window.previewSelectedAnchor());
    QTRY_COMPARE(fixture.started(3), 1);
    QCOMPARE(fixture.started(2), 0);
    QCOMPARE(fixture.count(QStringLiteral("overlap-*")), 0);
    QVERIFY(fixture.release(3));
    auto *preview = window.findChild<AnchorLocatorPreviewWidget *>();
    QVERIFY(preview);
    QTRY_VERIFY(preview->hasScreenshot());
    QVERIFY(window.statusText().contains(QStringLiteral("page 3")));
    QCOMPARE(fixture.count(QStringLiteral("finished-1-*")), 0);
    QVERIFY(!QFileInfo::exists(pdfLocatorPreviewCacheFilePath(
        fixture.resource, fixture.resource.anchors.first(), fixture.renderOptions)));
    QVERIFY(fixture.release(1));
    QCoreApplication::processEvents();
    QVERIFY(window.statusText().contains(QStringLiteral("page 3")));
    QCOMPARE(fixture.started(), 2);
}

void PdfLocatorPreviewTest::changedInputDoesNotReuseActiveRender_data()
{
    QTest::addColumn<bool>("changeSource");
    QTest::newRow("render-options") << false;
    QTest::newRow("source-version") << true;
}

void PdfLocatorPreviewTest::changedInputDoesNotReuseActiveRender()
{
    QFETCH(bool, changeSource);
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(1));
    AnchorLibraryWindow window(fixture.windowOptions());
    window.show();
    QTRY_COMPARE(fixture.started(1), 1);
    if (changeSource) {
        QFile source(fixture.resource.location);
        QVERIFY(source.open(QIODevice::Append));
        QVERIFY(source.write("new version\n") > 0); // Size changes even on coarse timestamp filesystems.
        source.close();
    } else {
        fixture.renderOptions.resolutionDpi = 216;
    }
    QVERIFY(window.previewSelectedAnchor());
    QTRY_COMPARE(fixture.started(1), 2);
    if (!changeSource) QCOMPARE(fixture.started(1, 216), 1);
    QCOMPARE(fixture.count(QStringLiteral("overlap-*")), 0);
    QVERIFY(fixture.release(1, fixture.renderOptions.resolutionDpi));
    auto *preview = window.findChild<AnchorLocatorPreviewWidget *>();
    QVERIFY(preview);
    QTRY_VERIFY(preview->hasScreenshot());
    QCOMPARE(fixture.count(QStringLiteral("finished-*")), 1);
    const QImage cached(pdfLocatorPreviewCacheFilePath(
        fixture.resource, fixture.resource.anchors.first(), fixture.renderOptions));
    QCOMPARE(cached.width(), fixture.renderOptions.resolutionDpi);
}

void PdfLocatorPreviewTest::hiddenAndDestroyedWindowsCancelRendering()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(1));
    auto window = std::make_unique<AnchorLibraryWindow>(fixture.windowOptions());
    window->show();
    QTRY_COMPARE(fixture.started(1), 1);
    window->hide();
    QTRY_VERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.count(QStringLiteral("finished-*")), 0);
    window->refreshLibrary();
    // Let the documented 120 ms debounce run, if a hidden refresh scheduled it.
    QTest::qWait(180);
    QCOMPARE(fixture.started(1), 1);
    window->show();
    QTRY_COMPARE(fixture.started(1), 2);
    window.reset();
    QTRY_VERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.count(QStringLiteral("finished-*")), 0);
    QCOMPARE(fixture.count(QStringLiteral("overlap-*")), 0);
}

void PdfLocatorPreviewTest::rendererCancellationStopsWorkWithoutPublishingCache()
{
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(1));
    const auto cancellation = std::make_shared<std::atomic_bool>(true);
    const auto cancelledBeforeStart = renderPdfLocatorPreview(
        fixture.resource, fixture.resource.anchors.first(), fixture.renderOptions, cancellation);
    QVERIFY(cancelledBeforeStart.cancelled);
    QVERIFY(!cancelledBeforeStart.success());
    QCOMPARE(fixture.started(), 0);
    cancellation->store(false);
    auto future = QtConcurrent::run([&] {
        return renderPdfLocatorPreview(fixture.resource, fixture.resource.anchors.first(),
                                       fixture.renderOptions, cancellation);
    });
    const auto cleanup = qScopeGuard([&] {
        cancellation->store(true);
        future.waitForFinished();
    });
    QTRY_COMPARE(fixture.started(), 1);
    cancellation->store(true);
    QTRY_VERIFY(future.isFinished());
    const auto result = future.result();
    QVERIFY(result.cancelled);
    QVERIFY(!result.success());
    QVERIFY(result.image.isNull());
    QVERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.count(QStringLiteral("finished-*")), 0);
    QVERIFY(!QFileInfo::exists(pdfLocatorPreviewCacheFilePath(
        fixture.resource, fixture.resource.anchors.first(), fixture.renderOptions)));
}

void PdfLocatorPreviewTest::rendererReportsTimeoutAndProcessFailure_data()
{
    QTest::addColumn<bool>("processFailure");
    QTest::newRow("timeout") << false;
    QTest::newRow("process-failure") << true;
}

void PdfLocatorPreviewTest::rendererReportsTimeoutAndProcessFailure()
{
    QFETCH(bool, processFailure);
    PreviewFixture fixture;
    QVERIFY(fixture.initialize(1));
    fixture.renderOptions.timeoutMilliseconds = 1000;
    Anchor anchor = fixture.resource.anchors.first();
    if (processFailure) anchor.locatorJson = QStringLiteral("{\"page\":98}");
    auto future = QtConcurrent::run([&] {
        return renderPdfLocatorPreview(fixture.resource, anchor, fixture.renderOptions);
    });
    const auto cleanup = qScopeGuard([&] {
        writeFile(fixture.directory.filePath(QStringLiteral("release-all")));
        future.waitForFinished();
    });
    QTRY_VERIFY_WITH_TIMEOUT(future.isFinished(), 10000);
    const auto result = future.result();
    QVERIFY(!result.success());
    QVERIFY(!result.cancelled);
    QVERIFY(result.image.isNull());
    QVERIFY2(result.error.contains(processFailure ? QStringLiteral("exit code 7")
                                                 : QStringLiteral("timed out")),
             qPrintable(result.error));
    QVERIFY(fixture.rendererIdle());
    QCOMPARE(fixture.started(), 1);
    QCOMPARE(fixture.count(QStringLiteral("finished-*")), 0);
}

int main(int argc, char **argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "convert") {
        QCoreApplication application(argc, argv);
        return rendererHelper(application.arguments());
    }
    QApplication application(argc, argv);
    PdfLocatorPreviewTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "pdf_locator_preview_test.moc"
