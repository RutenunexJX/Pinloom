#include "pinloom/clip/ClipRepository.h"
#include "pinloom/core/SqliteLibraryRepository.h"
#include "pinloom/application/CommandService.h"
#include "pinloom/application/CommandTransport.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <future>

using namespace Pinloom;
class CliContractTest : public QObject {
    Q_OBJECT
    QString lastCode;
    QJsonObject call(const QString &library, const QString &method, const QJsonObject &params = {}, int expected = 0)
    {
        QProcess process;
        process.setWorkingDirectory(QFileInfo(library).absolutePath());
        process.start(QDir(QCoreApplication::applicationDirPath()).filePath("pinloom_cli.exe"),
                      {method, "--library", library, "--input", "-"});
        if (!process.waitForStarted(5000)) { QTest::qFail("CLI failed to start", __FILE__, __LINE__); return {}; }
        process.write(QJsonDocument(params).toJson(QJsonDocument::Compact));
        process.closeWriteChannel();
        if (!process.waitForFinished(15000)) { QTest::qFail("CLI timed out", __FILE__, __LINE__); return {}; }
        const auto stdoutBytes = process.readAllStandardOutput();
        QJsonParseError error;
        const auto doc = QJsonDocument::fromJson(stdoutBytes, &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject()) {
            QTest::qFail(qPrintable(QString::fromUtf8(stdoutBytes + process.readAllStandardError())), __FILE__, __LINE__); return {};
        }
        if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != expected
            || doc.object()["exitCode"].toInt() != expected)
            QTest::qFail(qPrintable(QString::fromUtf8(stdoutBytes)), __FILE__, __LINE__);
        lastCode = doc.object()["error"].toObject()["code"].toString();
        return doc.object()["result"].toObject();
    }
private slots:
    void secondProcessReturnsPrimaryActivationOutcome()
    {
        QTemporaryDir temp;
        const QString library = temp.filePath("isolated-library");
        call(library, "library.init");
        const auto app = QDir(QCoreApplication::applicationDirPath()).filePath("pinloom_app.exe");
        const QStringList arguments{"--library", library, "--hidden", "--no-global-hooks"};
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("QT_QPA_PLATFORM", "offscreen");
        QProcess primary;
        primary.setProcessEnvironment(environment);
        primary.setProcessChannelMode(QProcess::MergedChannels);
        primary.start(app, arguments);
        QVERIFY(primary.waitForStarted());
        const QJsonObject status{{"protocol","pinloom-cli/v1"},{"library",canonicalLibraryPath(library)},
            {"method","session.status"},{"baseDirectory",temp.path()},{"params",QJsonObject{}}};
        QTRY_VERIFY_WITH_TIMEOUT(primary.state() == QProcess::NotRunning || sendLibraryCommand(library, status, 250).connected, 10000);
        QVERIFY2(primary.state() != QProcess::NotRunning,
                 qPrintable(QStringLiteral("Primary exited %1: %2").arg(primary.exitCode()).arg(QString::fromLocal8Bit(primary.readAll()))));
        for (const auto &link : {QString(), QStringLiteral("pinloom://anchor/missing-id")}) {
            QProcess secondary;
            secondary.setProcessEnvironment(environment);
            auto args = arguments;
            if (!link.isEmpty()) args.append(link);
            secondary.start(app, args);
            QVERIFY(secondary.waitForFinished(10000));
            QCOMPARE(secondary.exitStatus(), QProcess::NormalExit);
            QCOMPARE(secondary.exitCode(), link.isEmpty() ? 0 : 5);
            qInfo() << "PL-16 primary PID" << primary.processId() << "secondary request"
                    << (link.isEmpty() ? QStringLiteral("resident") : link) << "exit" << secondary.exitCode();
        }
        call(library, "session.close");
        QVERIFY(primary.waitForFinished(10000) || primary.state() == QProcess::NotRunning);
        QCOMPARE(primary.exitCode(), 0);
    }

    void searchFiltersResultKindBeforeLimit()
    {
        QTemporaryDir temp;
        temp.setAutoRemove(!qEnvironmentVariableIsSet("PINLOOM_KEEP_TEST_EVIDENCE"));
        call(temp.path(), "library.init");
        {
            SqliteLibraryRepository repository;
            QVERIFY(repository.open(temp.filePath("pinloom.sqlite3")) && repository.initialize());
            for (int i = 0; i < 4; ++i) {
                Resource file;
                file.id = file.title = QStringLiteral("file-%1").arg(i);
                file.kind = ResourceKind::File;
                file.location = temp.filePath(file.id + ".txt");
                file.content = "needle";
                for (int j = 0; i == 0 && j < 6; ++j) {
                    Anchor anchor;
                    anchor.id = anchor.name = QStringLiteral("needle-%1").arg(j);
                    file.anchors.append(anchor);
                }
                QVERIFY2(repository.upsertResource(file), qPrintable(repository.lastError()));
            }
        }
        for (const auto &kind : {QStringLiteral("files"), QStringLiteral("anchors")}) {
            QJsonObject query{{"query","needle"},{"kind",kind},{"limit",1}};
            const auto one = call(temp.path(), "search", query);
            const auto hits = one["items"].toArray();
            QCOMPARE(hits.size(), 1);
            QVERIFY(one["truncated"].toBool());
            query["limit"] = kind == "files" ? 4 : 6;
            const auto all = call(temp.path(), "search", query);
            QCOMPARE(all["items"].toArray().size(), query["limit"].toInt());
            QCOMPARE(all["items"].toArray().first(), hits.first());
            QVERIFY(!all["truncated"].toBool());
            for (const auto &hit : all["items"].toArray())
                QCOMPARE(hit.toObject()["kind"].toString(), kind == "files" ? QStringLiteral("resource") : QStringLiteral("anchor"));
            query.remove("query");
            const auto withoutText = call(temp.path(), "search", query);
            QCOMPARE(withoutText["items"].toArray().size(), query["limit"].toInt());
            qInfo() << "PL-17" << temp.path() << kind << one << "complete count" << all["items"].toArray().size();
        }
    }

    void migrationSessionsProtectBothDirectories()
    {
        QTemporaryDir temp;
        temp.setAutoRemove(!qEnvironmentVariableIsSet("PINLOOM_KEEP_TEST_EVIDENCE"));
        const QString source = temp.filePath("source"), target = temp.filePath("target");
        QSettings settings(temp.filePath("settings.ini"), QSettings::IniFormat);
        call(source, "library.init");
        QVERIFY(stageAppDataDirectoryChange(settings, source, target));
        {
            LibrarySessionLock writer(source);
            QVERIFY(writer.tryLock());
            const auto blocked = prepareAppDataDirectory(settings, source);
            QVERIFY(blocked.error.contains("source library is busy"));
            QCOMPARE(configuredAppDataDirectory(settings, source), source);
        }
        QVERIFY(QDir().mkpath(target));
        {
            LibrarySessionLock other(target);
            QVERIFY(other.tryLock());
            QVERIFY(prepareAppDataDirectory(settings, source).error.contains("destination library is busy"));
        }
        const auto clip = call(source, "clip.create", {{"name","Before migration"},{"text","committed before retry"},{"ifVersion","absent"}});
        const auto id = clip["id"].toString();
        QVERIFY(!id.isEmpty());
        // Leave the real CLI waiting for stdin while the source fixture is built.
        QProcess concurrentWriter;
        concurrentWriter.start(QDir(QCoreApplication::applicationDirPath()).filePath("pinloom_cli.exe"),
                               {"clip.create", "--library", source, "--input", "-"});
        QVERIFY(concurrentWriter.waitForStarted());
        const QDir payload(QDir(source).filePath("test payload"));
        QVERIFY(QDir().mkpath(payload.path()));
        for (int i = 0; i < 384; ++i) {
            QFile file(payload.filePath(QString::number(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(8192,'x')), 8192);
        }
        std::unique_ptr<LibrarySessionLock> handedOff;
        auto migrating = std::async(std::launch::async, [=, &handedOff, ini=settings.fileName()] {
            QSettings local(ini, QSettings::IniFormat);
            return prepareAppDataDirectory(local, source, &handedOff);
        });
        bool observed = false;
        bool writerFinished = false;
        while (migrating.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
            if (QDir(temp.path()).entryList({".target.pinloom-migrating-*"}, QDir::Dirs | QDir::Hidden).isEmpty()) continue;
            LibrarySessionLock sourceWriter(source), targetWriter(target);
            observed = !sourceWriter.tryLock() && !targetWriter.tryLock();
            if (observed) {
                const QJsonObject write{{"name","During migration"},{"text","must not appear"},{"ifVersion","absent"}};
                concurrentWriter.write(QJsonDocument(write).toJson(QJsonDocument::Compact));
                concurrentWriter.closeWriteChannel();
                writerFinished = concurrentWriter.waitForFinished(5000);
                break;
            }
        }
        const auto migrated = migrating.get();
        QVERIFY2(migrated.migrated, qPrintable(migrated.error));
        QVERIFY(observed);
        QVERIFY(writerFinished);
        QCOMPARE(concurrentWriter.exitCode(), 5);
        const auto refusal = QJsonDocument::fromJson(concurrentWriter.readAllStandardOutput()).object()["error"].toObject();
        QCOMPARE(refusal["code"].toString(), QStringLiteral("session_busy"));
        QVERIFY(handedOff);
        LibrarySessionLock anotherWriter(target);
        QVERIFY(!anotherWriter.tryLock());
        handedOff.reset();
        for (const auto &path : {source, target}) {
            const auto stored = call(path, "clip.get", {{"id",id}});
            QCOMPARE(stored["text"].toString(), QStringLiteral("committed before retry"));
        }
        qInfo() << "PL-13 source/target locks both held during staging" << source << target << "committed Clip" << id
                << "concurrent source CLI write" << refusal["code"].toString();
    }

    void filtersSavedClipTagsBeforeTruncation()
    {
        QTemporaryDir temp;
        const auto library = temp.path();
        call(library, "library.init");
        const QJsonArray tags{"Keep", "Review"};
        for (int i = 0; i < 4; ++i) {
            const auto clipTags = i < 2 ? QJsonArray{"Keep"} : tags;
            call(library, "clip.create", {{"name", QString("needle %1").arg(i)}, {"text", "body"},
                {"tags", clipTags}, {"pinned", i < 2}, {"ifVersion", "absent"}});
        }
        QJsonObject query{{"query", "needle"}, {"kind", "clips"}, {"tags", QJsonArray{"keep", "review"}}, {"limit", 1}};
        const auto first = call(library, "search", query);
        QCOMPARE(first["items"].toArray().size(), 1);
        QVERIFY(first["truncated"].toBool());
        query.insert("limit", 2);
        const auto both = call(library, "search", query);
        QCOMPARE(both["items"].toArray().size(), 2);
        QCOMPARE(both["items"].toArray().first(), first["items"].toArray().first());
        QVERIFY(!both["truncated"].toBool());
        query.insert("query", "");
        QCOMPARE(call(library, "search", query)["items"].toArray().size(), 2);
    }
    void discoversNativeCaptureAndResolvesExplicitLibrary()
    {
        QTemporaryDir temp;
        const auto path = temp.filePath("selected-library");
        const auto resolved = call(path, "session.resolve");
        QCOMPARE(resolved["captureProtocol"].toString(), "pinloom-pdf-capture/v1");
        QCOMPARE(resolved["library"].toString(), canonicalLibraryPath(path));
        const auto captureFeatures = resolved["captureFeatures"].toArray();
        QVERIFY(captureFeatures.contains(QStringLiteral("rectangle")));
        QVERIFY(captureFeatures.contains(QStringLiteral("text-anchor")));
        QVERIFY(!QFileInfo::exists(path));
        const auto capabilities = call(path, "capabilities");
        QCOMPARE(call(path, "schema"), capabilities);
        const auto locatorTypes = capabilities["locatorTypes"].toArray();
        for (const auto type : {"manual", "file.line", "zeroslack.source", "url.fragment", "text.heading", "text.block",
                               "pdf.page", "pdf.region", "sumatrapdf.page", "sumatrapdf.rect", "sumatrapdf.search",
                               "sumatrapdf.text", "excel.range", "excel.name", "word.bookmark", "powerpoint.shape", "visio.shape"})
            QVERIFY2(locatorTypes.contains(QString::fromLatin1(type)), type);
        QVERIFY(!QFileInfo::exists(path));
        bool found = false;
        for (const auto &value : capabilities["methods"].toArray()) {
            const auto method = value.toObject();
            if (method["method"] == "capture.pdf") {
                QVERIFY(method["writes"].toBool()); QVERIFY(method["requiresGui"].toBool()); found = true;
            }
        }
        QVERIFY(found);
        QVERIFY(locatorTypes.contains(QStringLiteral("file.open")));
        for (const auto &value : capabilities["methods"].toArray())
            QVERIFY(!value.toObject()["method"].toString().startsWith("root."));
        call(path, "library.init");
        call(path, "root.list", {}, 2);
        call(path, "capture.status", {{"captureId", "00000000-0000-0000-0000-000000000001"}}, 3);
    }
    void savesAndEditsLocalClipsAcrossCliProcesses()
    {
        QTemporaryDir temp;
        const auto library = temp.filePath("library");
        call(library, "library.init");
        auto clip = call(library, "clip.create", {{"name", "Local fixture"}, {"text", "obsolete document token"}, {"ifVersion", "absent"}});
        QCOMPARE(clip["storage"].toString(), "local");
        const auto id = clip["id"];
        const QString body = QStringLiteral("  New first line\nsecond searchable body\n");
        auto edited = call(library, "clip.update", {{"id", id}, {"text", body}, {"ifVersion", clip["version"]}});
        QCOMPARE(edited["text"].toString(), body);
        QCOMPARE(call(library, "clip.get", {{"id", id}})["text"].toString(), body);
        const auto deleted = call(library, "clip.delete", {{"id", id}, {"ifVersion", edited["version"]}});
        QCOMPARE(deleted["state"].toString(), "trash");
        const auto restored = call(library, "clip.restore", {{"id", id}, {"ifVersion", deleted["version"]}});
        QCOMPARE(restored["state"].toString(), "saved");
        QCOMPARE(restored["storage"].toString(), "local");
        QCOMPARE(restored["text"].toString(), body);
    }
    void upgradesLegacyNotesFromEitherEntryPoint_data()
    {
        QTest::addColumn<bool>("guiFirst");
        QTest::newRow("offline CLI") << false;
        QTest::newRow("resident GUI") << true;
    }
    void upgradesLegacyNotesFromEitherEntryPoint()
    {
        QFETCH(bool, guiFirst);
        QTemporaryDir temp;
        const auto library = temp.filePath("selected-library");
        const auto vault = temp.filePath("old-vault");
        const auto archive = QDir(vault).filePath("Pinloom Clips");
        QVERIFY(QDir().mkpath(archive));
        QVERIFY(QDir().mkpath(library));
        QSettings settings(QDir(library).filePath("profile.ini"), QSettings::IniFormat);
        settings.setValue("obsidian/vaultPath", vault);
        settings.setValue("clip/automaticCaptureEnabled", false);
        settings.sync();
        QFile note(QDir(archive).filePath("renamed.md"));
        const QByteArray original = "---\npinloom_type: clip\npinloom_version: 2\n"
                                    "pinloom_id: persistent-id\nname: Original fixture\n---\nFirst\nsecond";
        QVERIFY(note.open(QIODevice::WriteOnly));
        QCOMPARE(note.write(original), original.size());
        note.close();
        QProcess gui;
        if (guiFirst) {
            gui.setProgram(QDir(QCoreApplication::applicationDirPath()).filePath("pinloom_app.exe"));
            gui.setArguments({"--library", library, "--hidden", "--no-global-hooks"});
            auto env = QProcessEnvironment::systemEnvironment();
            env.insert("QT_QPA_PLATFORM", "offscreen");
            gui.setProcessEnvironment(env);
            gui.start();
            QVERIFY(gui.waitForStarted());
            const QJsonObject probe{{"protocol", "pinloom-cli/v1"}, {"library", canonicalLibraryPath(library)},
                                    {"method", "session.status"}, {"baseDirectory", temp.path()}, {"params", QJsonObject{}}};
            QTRY_VERIFY_WITH_TIMEOUT(sendLibraryCommand(library, probe, 250).connected, 10000);
        } else {
            call(library, "library.init");
        }
        const QJsonObject key{{"id", "persistent-id"}};
        const auto migrated = call(library, "clip.get", key);
        QCOMPARE(migrated["text"].toString(), QStringLiteral("First\nsecond"));
        QCOMPARE(migrated["storage"].toString(), QStringLiteral("local"));
        const QString newBody = QStringLiteral("new first line\nchangedbodytoken\n");
        auto edit = key;
        edit.insert("text", newBody);
        edit.insert("ifVersion", migrated["version"]);
        QCOMPARE(call(library, "clip.update", edit)["text"].toString(), newBody);
        if (guiFirst) {
            const auto view = call(library, "view.open", {{"view", "clips"}, {"clipId", "persistent-id"}});
            QVERIFY(view["selectionFound"].toBool());
            call(library, "session.close");
            QVERIFY(gui.waitForFinished(10000) || gui.state() == QProcess::NotRunning);
            QCOMPARE(gui.exitCode(), 0);
        }
        QVERIFY(note.open(QIODevice::ReadOnly));
        QCOMPARE(note.readAll(), original);
        note.close();
        QCOMPARE(call(library, "clip.get", key)["text"].toString(), newBody);
        QCOMPARE(QDir(archive).entryList({"*.md"}, QDir::Files), QStringList{"renamed.md"});
    }
    void refusesOfflineAccessWhileAnotherProcessOwnsLibrary()
    {
        QTemporaryDir temp;
        call(temp.path(), "library.init");
        {
            LibrarySessionLock lock(temp.path());
            QVERIFY(lock.tryLock());
            call(temp.path(), "clip.create", {{"name", "Must not be written"}, {"text", "fixture"}, {"ifVersion", "absent"}}, 5);
        }
        QCOMPARE(call(temp.path(), "search")["items"].toArray().size(), 0);
    }
    void exportDoesNotRefreshDirtyViews()
    {
        QTemporaryDir temp;
        SqliteLibraryRepository library;
        SqliteClipRepository clips;
        const auto identity = temp.filePath("identity.sqlite3");
        QVERIFY(library.open(temp.filePath("pinloom.sqlite3"), identity)); QVERIFY(library.initialize());
        QVERIFY(clips.open(temp.filePath("pinloom_clip.sqlite3"), identity)); QVERIFY(clips.initialize());
        PersistentClipService persistent(clips);
        int refreshes = 0;
        CommandSessionCallbacks callbacks;
        callbacks.writeBlockReason = [] { return QStringLiteral("Pending user edit"); };
        callbacks.refreshViews = [&] { ++refreshes; };
        CommandService service(library, clips, persistent, temp.path(), callbacks);
        QJsonObject request{{"protocol", "pinloom-cli/v1"}, {"library", temp.path()}, {"baseDirectory", temp.path()},
                            {"method", "library.export"}, {"params", QJsonObject{{"path", "export.json"}}}};
        const auto response = service.execute(request);
        QVERIFY(response["ok"].toBool()); QVERIFY(response["persisted"].toBool());
        QVERIFY(!response["guiAdopted"].toBool()); QCOMPARE(refreshes, 0);
    }
    void existingLocatorValidation()
    {
        QTemporaryDir temp;
        const auto library = temp.filePath("library");
        call(library, "library.init");
        QFile file(temp.filePath("synthetic document.bin"));
        QVERIFY(file.open(QIODevice::WriteOnly)); file.write("Synthetic locator validation fixture"); file.close();
        const QList<QJsonObject> locators{
            {{"type", "pdf.page"}, {"page", 1}},
            {{"type", "sumatrapdf.rect"}, {"page", 1}, {"rect", QJsonArray{10, 10, 80, 80}}},
            {{"type", "excel.range"}, {"sheet", "Sheet1"}, {"range", "B2"}},
            {{"type", "excel.name"}, {"name", "SampleRange"}},
            {{"type", "word.bookmark"}, {"bookmark", "SampleBookmark"}},
            {{"type", "powerpoint.shape"}, {"slide", 1}, {"shapeId", 1}},
            {{"type", "visio.shape"}, {"page", "Page-1"}, {"shapeUniqueId", "{00000000-0000-0000-0000-000000000001}"}}
        };
        QString parentId, parentVersion = "absent";
        for (int index = 0; index < locators.size(); ++index) {
            QJsonObject create{{"name", QString("locator %1").arg(index)}, {"targetFile", file.fileName()},
                               {"locator", locators[index]}, {"ifVersion", parentVersion}};
            if (!parentId.isEmpty()) create.insert("resourceId", parentId);
            const auto anchor = call(library, "anchor.create", create);
            parentId = anchor["resourceId"].toString(); parentVersion = anchor["version"].toString();
            const QJsonObject key{{"resourceId", anchor["resourceId"]}, {"id", anchor["id"]}};
            QVERIFY(call(library, "anchor.validate", key)["valid"].toBool());
            auto invalid = key; invalid.insert("ifVersion", anchor["version"]);
            invalid.insert("locator", QJsonObject{{"type", locators[index]["type"]}});
            call(library, "anchor.update", invalid, 2);
            QCOMPARE(call(library, "anchor.get", key)["version"], anchor["version"]);
        }
    }
    void explicitHistoryPromotionAndPurge()
    {
        QTemporaryDir temp;
        const auto path = temp.path();
        call(path, "library.init");
        QString temporaryId;
        {
            SqliteClipRepository repository;
            QVERIFY(repository.open(QDir(path).filePath("pinloom_clip.sqlite3"), QDir(path).filePath("pinloom_identity.sqlite3")));
            QVERIFY(repository.initialize());
            const auto captured = repository.captureText("Synthetic fixture text, never a clipboard read");
            QVERIFY(captured.captured()); temporaryId = captured.clip->id;
        }
        const auto history = call(path, "history.list", {{"limit", 1}})["items"].toArray();
        QCOMPARE(history.size(), 1);
        const auto item = history[0].toObject();
        auto promoted = call(path, "history.promote", {{"id", temporaryId}, {"ifVersion", item["version"]}, {"name", "Retained fixture"}});
        QCOMPARE(promoted["id"].toString(), temporaryId);
        QCOMPARE(promoted["state"].toString(), "saved");
        QCOMPARE(call(path, "history.list")["items"].toArray().size(), 0);
        call(path, "clip.purge", {{"id", temporaryId}, {"ifVersion", promoted["version"]}}, 4);
        const auto deleted = call(path, "clip.delete", {{"id", temporaryId}, {"ifVersion", promoted["version"]}});
        call(path, "clip.purge", {{"id", temporaryId}, {"ifVersion", deleted["version"]}, {"dryRun", true}});
        QCOMPARE(call(path, "clip.get", {{"id", temporaryId}})["state"].toString(), "trash");
        call(path, "clip.purge", {{"id", temporaryId}, {"ifVersion", deleted["version"]}});
        call(path, "clip.get", {{"id", temporaryId}}, 3);
    }
    void sharedIdentityAndImportAtomicity()
    {
        QTemporaryDir temp;
        const auto path = temp.path();
        call(path, "library.init");
        const auto clip = call(path, "clip.create", {{"name", "reserved"}, {"text", "body"}, {"ifVersion", "absent"}});
        auto state = call(path, "session.status");
        QJsonObject resource{{"id", "bad-import"}, {"kind", "url"}, {"title", "reserved"},
                             {"location", "https://example.invalid"}, {"explicitlyRetained", true}, {"anchors", QJsonArray{}}};
        QFile archive(QDir(path).filePath("conflict.json"));
        QVERIFY(archive.open(QIODevice::WriteOnly));
        archive.write(QJsonDocument(QJsonObject{{"format", "pinloom-anchor-library"}, {"version", 1},
                       {"resources", QJsonArray{resource}}}).toJson());
        archive.close();
        call(path, "library.import", {{"path", archive.fileName()}, {"mode", "replace"}, {"ifVersion", state["version"]}}, 6);
        QCOMPARE(call(path, "session.status")["version"], state["version"]);
        QCOMPARE(call(path, "clip.get", {{"id", clip["id"]}})["text"].toString(), "body");
        call(path, "resource.get", {{"id", "bad-import"}}, 3);
        call(path, "clip.update", {{"id", clip["id"]}, {"text", "changed"}}, 2);
        call(path, "clip.update", {{"id", clip["id"]}, {"ifVersion", clip["version"]}, {"unexpected", true}}, 2);
        QCOMPARE(call(path, "clip.get", {{"id", clip["id"]}})["version"], clip["version"]);
    }
    void addsWholeFileMetadataWithoutRoots()
    {
        QTemporaryDir temp;
        QFile file(temp.filePath("no-extension"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("data");
        file.close();
        const auto lib = temp.filePath("separate-library");
        call(lib, "library.init");
        QJsonObject params{{"path", file.fileName()}, {"aliases", QJsonArray{"entry nickname"}},
            {"tags", QJsonArray{"bench"}}, {"anchorName", "Open original"}, {"ifVersion", "absent"}};
        auto dry = params;
        dry.insert("dryRun", true);
        const auto planned = call(lib, "inbox.add", dry);
        QCOMPARE(call(lib, "search", {{"query", "Open original"}})["items"].toArray().size(), 0);
        const auto saved = call(lib, "inbox.add", params);
        QCOMPARE(saved["id"], planned["resourceId"]);
        QCOMPARE(saved["anchors"].toArray().size(), 1);
        const auto anchor = saved["anchors"].toArray().first().toObject();
        QCOMPARE(anchor["locatorType"].toString(), QStringLiteral("file.open"));
        const auto resolved = call(lib, "entry.resolve", {{"resourceId", saved["id"]}, {"anchorId", anchor["id"]}});
        QCOMPARE(resolved["target"].toString(), file.fileName());
        QVERIFY(resolved["validation"].toObject()["valid"].toBool());
        for (const auto &query : {QJsonObject{{"query", "entry nickname"}}, QJsonObject{{"tags", QJsonArray{"bench"}}},
                                  QJsonObject{{"query", "Open original"}}}) {
            const auto items = call(lib, "search", query)["items"].toArray();
            QVERIFY(!items.isEmpty());
            QCOMPARE(items.first().toObject()["resourceId"], saved["id"]);
        }
        call(lib, "inbox.add", params, 4);
        params.insert("ifVersion", saved["version"]);
        params.insert("anchorName", "open ORIGINAL");
        const auto repeated = call(lib, "inbox.add", params);
        QCOMPARE(repeated["id"], saved["id"]);
        QCOMPARE(repeated["anchors"].toArray().size(), 1);
        QCOMPARE(repeated["anchors"].toArray().first().toObject()["id"], anchor["id"]);
        QVERIFY(file.remove());
        const auto missing = call(lib, "anchor.validate", {{"resourceId", saved["id"]}, {"id", anchor["id"]}});
        QVERIFY(!missing["valid"].toBool());
    }
    void explorerMarksReplaceMetadataAndPreserveResourceIdentity()
    {
        QTemporaryDir temp;
        const auto library = temp.filePath("library");
        call(library, "library.init");
        QFile file(temp.filePath(QString::fromUtf8("标记 & notes")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const QJsonObject path{{"path", file.fileName()}};
        QCOMPARE(call(library, "inbox.lookup", path)["exists"].toBool(), false);
        QJsonObject mark{{"path", file.fileName()}, {"name", "Example"}, {"aliases", QJsonArray{"old alias"}},
                         {"tags", QJsonArray{"old"}}, {"pinned", true}, {"ifVersion", "absent"}};
        const auto created = call(library, "inbox.mark", mark);
        QCOMPARE(call(library, "inbox.lookup", path)["resource"].toObject()["version"], created["version"]);
        mark["ifVersion"] = created["version"];
        mark["aliases"] = QJsonArray{"new alias"};
        mark["tags"] = QJsonArray{};
        mark["pinned"] = false;
        mark["anchorName"] = "file bookmark";
        auto dry = mark;
        dry["dryRun"] = true;
        call(library, "inbox.mark", dry);
        QCOMPARE(call(library, "inbox.lookup", path)["resource"].toObject()["version"], created["version"]);
        const auto updated = call(library, "inbox.mark", mark);
        QCOMPARE(updated["id"], created["id"]);
        QCOMPARE(updated["tags"].toArray().size(), 0);
        QCOMPARE(updated["aliases"].toArray(), QJsonArray{"new alias"});
        QVERIFY(!updated["pinned"].toBool());
        QCOMPARE(updated["anchors"].toArray().size(), 1);
        call(library, "inbox.mark", mark, 4);
        QCOMPARE(call(library, "inbox.lookup", path)["resource"].toObject()["version"], updated["version"]);
        const auto folder = temp.filePath("folder");
        QVERIFY(QDir().mkdir(folder));
        mark["path"] = folder;
        mark["name"] = "Example folder";
        mark["ifVersion"] = "absent";
        call(library, "inbox.mark", mark, 2);
        QVERIFY(!call(library, "inbox.lookup", {{"path", folder}})["exists"].toBool());
        mark.remove("anchorName");
        mark["aliases"] = QJsonArray{};
        const auto directory = call(library, "inbox.mark", mark);
        QCOMPARE(directory["kind"].toString(), "folder");
    }
    void inboxMoveCopyAndRelativePaths()
    {
        QTemporaryDir temp;
        const auto library = QDir(temp.path()).filePath(QString::fromUtf8("资料 库"));
        call(library, "library.init");
        QFile source(QDir(temp.path()).filePath(QString::fromUtf8("输入 空格.txt")));
        QVERIFY(source.open(QIODevice::WriteOnly)); source.write("explicit test bytes"); source.close();
        const auto destination = QDir(temp.path()).filePath("managed");
        const QJsonObject params{{"path", QFileInfo(source.fileName()).fileName()}, {"name", "Moved sample"},
                                {"mode", "move"}, {"destination", "managed"}, {"ifVersion", "absent"}};
        auto previewParams = params; previewParams.insert("dryRun", true);
        const auto preview = call(library, "inbox.add", previewParams);
        QVERIFY(QFileInfo::exists(source.fileName()));
        QVERIFY(!QFileInfo::exists(destination));
        const auto moved = call(library, "inbox.add", params);
        QCOMPARE(moved["id"], preview["resourceId"]);
        QVERIFY(!QFileInfo::exists(source.fileName()));
        QVERIFY(QFileInfo::exists(moved["location"].toString()));
        QFile second(QDir(temp.path()).filePath("second.txt"));
        QVERIFY(second.open(QIODevice::WriteOnly)); second.write("second bytes"); second.close();
        auto bad = params; bad.insert("path", "second.txt");
        call(library, "inbox.add", bad, 6);
        QVERIFY(QFileInfo::exists(second.fileName()));
        QVERIFY(!QFileInfo::exists(QDir(destination).filePath("second.txt")));
        QCOMPARE(call(library, "resource.get", {{"id", moved["id"]}})["version"], moved["version"]);
        const auto copied = call(library, "inbox.add", {{"path", "second.txt"}, {"mode", "copy"},
            {"destination", "managed"}, {"name", "Copied sample"}, {"anchorName", "Whole copied file"}, {"ifVersion", "absent"}});
        QVERIFY(QFileInfo::exists(second.fileName()));
        QVERIFY(QFileInfo::exists(copied["location"].toString()));
        QCOMPARE(copied["anchors"].toArray().size(), 1);
        const auto anchor = copied["anchors"].toArray().first().toObject();
        QCOMPARE(anchor["locatorType"].toString(), QStringLiteral("file.open"));
        QCOMPARE(anchor["targetFile"], copied["location"]);
        call(library, "inbox.add", {{"path","second.txt"},{"mode","copy"},{"destination","managed"},
            {"ifVersion",copied["version"]}}, 4);
        QCOMPARE(lastCode, QStringLiteral("destination_exists"));
        qInfo() << "PL-14 CLI existing destination" << lastCode;
    }
};
QTEST_GUILESS_MAIN(CliContractTest)
#include "cli_contract_test.moc"
