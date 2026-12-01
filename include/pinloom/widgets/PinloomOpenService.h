#pragma once

#include "pinloom/core/ApplicationLaunchSettings.h"
#include "pinloom/core/ExcelCommand.h"
#include "pinloom/core/LibraryRepository.h"
#include "pinloom/core/PowerPointCommand.h"
#include "pinloom/core/VisioCommand.h"
#include "pinloom/core/WordCommand.h"
#include "pinloom/widgets/PdfViewerAdapter.h"
#include "pinloom/widgets/PinloomEntry.h"

#include <QObject>
#include <QPointer>
#include <functional>
#include <optional>

class QWidget;
class QProcess;

namespace Pinloom {

struct PinloomOpenServiceOptions {
    std::function<bool(const PinloomOpenTarget &)> hostOpenHandler;
    std::function<bool(const QString &clipId, QString *error)> clipInsertionHandler;
    ApplicationLaunchSettings applicationLaunchSettings;
    std::function<bool(const ExcelJumpCommand &, QString *error)> excelLaunchHandler;
    std::function<bool(const VisioJumpCommand &, QString *error)> visioLaunchHandler;
    std::function<bool(const WordJumpCommand &, QString *error)> wordLaunchHandler;
    std::function<bool(const PowerPointJumpCommand &, QString *error)> powerPointLaunchHandler;
    // Launch overrides report only acceptance. Native Office confirmation uses QProcess below.
    std::function<bool(const QString &comClass)> officeAvailabilityHandler;
    int officeTimeoutMilliseconds = 30000;
    PdfViewerAdapter *pdfViewerAdapter = nullptr;
    QString pdfPresentationCacheDirectory;
    std::function<bool(const QString &sourceFilePath,
                       int page,
                       const QString &reason)> pdfOriginalFallbackPrompt;
};

class PinloomOpenService final : public QObject {
    Q_OBJECT

public:
    PinloomOpenService(ILibraryRepository &repository,
                       PinloomOpenServiceOptions options,
                       QObject *parent = nullptr);

    bool open(const PinloomOpenTarget &target, QWidget *dialogParent = nullptr,
              bool asynchronousPreview = false);
    bool hasPendingPdfOpen() const { return activePdfOpenRequestId_ != 0; }
    bool hasPendingOpen() const { return hasPendingPdfOpen() || !activeOfficeProcess_.isNull(); }
    bool cancelOpen(const QString &resourceId, const QString &anchorId, const QString &operationId = {});
    QString statusText() const;
    bool hasPdfOriginalFallback() const;
    bool openPdfOriginalFallback();

signals:
    void navigationCompleted(const QString &resourceId, const QString &anchorId,
                             const QString &state, bool positionVerified, const QString &message,
                             const QString &operationId);
    void statusChanged(const QString &status);
    void pdfOriginalFallbackAvailable(const QString &sourceFilePath,
                                      int page,
                                      const QString &reason);

private:
    bool openExcel(const PinloomOpenTarget &target);
    bool openVisio(const PinloomOpenTarget &target);
    bool openWord(const PinloomOpenTarget &target);
    bool openPowerPoint(const PinloomOpenTarget &target);
    bool startOfficeOpen(const PinloomOpenTarget &target, const QString &application,
                         const QString &executable, const QStringList &arguments);
    void finishOfficeOpen(QProcess *process, const QString &state, const QString &message);
    void cancelOfficeOpen(const QString &message);
    bool openPdf(const PinloomOpenTarget &target,
                 QWidget *dialogParent);
    void handlePdfViewerOpen(const PinloomOpenTarget &target,
                             const PdfViewerOpenResult &result);
    void setStatus(const QString &status);
    void recordOpen(const PinloomOpenTarget &target);
    void completeNavigation(const PinloomOpenTarget &target, const QString &state,
                            bool positionVerified, const QString &message);

    ILibraryRepository &repository_;
    PinloomOpenServiceOptions options_;
    QString statusText_;
    QPointer<QProcess> activeOfficeProcess_;
    std::optional<PinloomOpenTarget> activeOfficeTarget_;
    quint64 activePdfOpenRequestId_ = 0;
    std::optional<PinloomOpenTarget> activePdfOpenTarget_;
    std::optional<PinloomOpenTarget> pdfOriginalFallbackTarget_;
    QString pdfOriginalFallbackReason_;
};

} // namespace Pinloom
