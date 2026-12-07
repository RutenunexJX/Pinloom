#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <atomic>
#include <memory>
#include <mutex>

QT_BEGIN_NAMESPACE
class QSaveFile;
QT_END_NAMESPACE

namespace Pinloom {

enum class PdfAnchorCoordinateSpace {
    PageTopLeft,
    PdfUserSpace,
};

struct PdfSourceFingerprint {
    QString normalizedPath;
    qint64 size = -1;
    qint64 modifiedMilliseconds = -1;
    QByteArray sha256;
    QString error;

    bool success() const;
};

struct PdfPageGeometry {
    QRectF mediaBox;
    QRectF cropBox;
    int rotation = 0;
    double userUnit = 1.0;

    bool isValid() const;
};

struct PdfPageGeometryResult {
    PdfPageGeometry geometry;
    QString error;

    bool success() const;
};

class PdfAnnotatedCopyCancellation {
public:
    void cancel();
    bool isCanceled() const;
    bool commitIfActive(QSaveFile &output);

private:
    std::atomic_bool canceled_{false};
    std::mutex commitMutex_;
};

struct PdfAnnotatedCopyRequest {
    QString sourceFilePath;
    QString cacheDirectory;
    QString anchorId;
    QString locatorJson;
    int pageNumber = -1;
    QRectF anchorRect;
    PdfAnchorCoordinateSpace coordinateSpace = PdfAnchorCoordinateSpace::PageTopLeft;
    std::shared_ptr<PdfAnnotatedCopyCancellation> cancellation;
};

struct PdfAnnotatedCopyResult {
    QString sourceFilePath;
    QString outputFilePath;
    QByteArray cacheKey;
    PdfSourceFingerprint sourceFingerprint;
    PdfPageGeometry pageGeometry;
    QRectF annotationRect;
    bool cacheHit = false;
    QString error;

    bool success() const;
};

QString defaultPdfAnchorPresentationCacheDirectory();
QString verifyPdfLocatorDocument(const QString &file, QJsonObject &document, const std::atomic_bool *canceled = nullptr);
PdfPageGeometryResult inspectPdfPageGeometry(const QString &sourceFilePath,
                                             int pageNumber);
PdfSourceFingerprint fingerprintPdfSource(const QString &sourceFilePath,
                                          const PdfAnnotatedCopyCancellation *cancellation = nullptr,
                                          const std::atomic_bool *cancelFlag = nullptr);
QByteArray pdfAnchorPresentationCacheKey(const PdfAnnotatedCopyRequest &request,
                                         const PdfSourceFingerprint &fingerprint);
QString pdfAnchorPresentationCacheFilePath(const PdfAnnotatedCopyRequest &request,
                                           const PdfSourceFingerprint &fingerprint);
PdfAnnotatedCopyResult preparePdfAnnotatedCopy(const PdfAnnotatedCopyRequest &request);

} // namespace Pinloom
