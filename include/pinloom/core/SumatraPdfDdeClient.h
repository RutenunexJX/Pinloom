#pragma once

#include "pinloom/core/AnchorCapture.h"

#include <QString>

namespace Pinloom {

struct SumatraPdfDdeRequestResult {
    QString text;
    QString error;

    bool success() const;
};

struct SumatraPdfDdeFileState {
    QString path;
    int page = -1;
    int pageCount = -1;
    double zoom = -1.0;
    QString view;
    QString version;
    QString rawText;
    QString error;
    bool searchTextNotFound = false;

    bool success() const;
};

struct SumatraPdfDdeMousePosition {
    int page = -1;
    double x = 0.0;
    double y = 0.0;
    double yPdf = 0.0;
    bool hasYPdf = false;
    QString rawText;
    QString error;

    bool success() const;
};

struct SumatraPdfDdeRegion {
    int page = -1;
    PdfCaptureRect rect;
    QString error;

    bool success() const;
};

SumatraPdfDdeRequestResult requestSumatraPdfDdeCommand(
    const QString &command,
    int timeoutMilliseconds = 3000);
// The raw DDE entry point is only for the disposable probe process. DdeConnect
// has no caller-supplied timeout; application code must use the bounded wrapper.
SumatraPdfDdeRequestResult executeSumatraPdfDdeCommandInProbe(
    const QString &command, int timeoutMilliseconds);
SumatraPdfDdeRequestResult runSumatraPdfDdeProbe(
    const QString &program, const QString &command, int timeoutMilliseconds);
SumatraPdfDdeFileState parseSumatraPdfDdeFileState(const QString &text);
SumatraPdfDdeMousePosition parseSumatraPdfDdeMousePosition(const QString &text);
SumatraPdfDdeRegion sumatraPdfDdeRegionFromMousePositions(
    const SumatraPdfDdeMousePosition &start,
    const SumatraPdfDdeMousePosition &end);
SumatraPdfDdeFileState requestSumatraPdfDdeFileState(int timeoutMilliseconds = 3000);
SumatraPdfDdeMousePosition requestSumatraPdfDdeMousePosition(int timeoutMilliseconds = 3000);

} // namespace Pinloom
