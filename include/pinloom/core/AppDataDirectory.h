#pragma once

#include <QString>
#include <QLockFile>
#include <memory>

class QSettings;

namespace Pinloom {

struct AppDataDirectoryResult {
    QString directory;
    bool migrated = false;
    bool adoptedExisting = false;
    QString error;

    bool succeeded() const;
};

QString configuredAppDataDirectory(QSettings &settings, const QString &defaultDirectory);
class LibrarySessionLock {
public:
    explicit LibrarySessionLock(const QString &libraryPath);
    bool tryLock();
private:
    QString reservationPath_;
    QLockFile lock_;
    friend AppDataDirectoryResult prepareAppDataDirectory(QSettings &, const QString &, std::unique_ptr<LibrarySessionLock> *);
};

AppDataDirectoryResult prepareAppDataDirectory(QSettings &settings,
                                                const QString &defaultDirectory,
                                                std::unique_ptr<LibrarySessionLock> *activatedLock = nullptr);
bool stageAppDataDirectoryChange(QSettings &settings,
                                 const QString &activeDirectory,
                                 const QString &requestedDirectory,
                                 QString *error = nullptr);

} // namespace Pinloom
