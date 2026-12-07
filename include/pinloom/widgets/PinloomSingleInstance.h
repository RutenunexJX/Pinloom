#pragma once

#include <QObject>
#include <QString>
#include <functional>

class QLocalServer;
class QLocalSocket;

namespace Pinloom {

enum class PinloomSingleInstanceRole {
    Primary,
    Secondary,
    Error
};

struct PinloomSingleInstanceStartResult {
    PinloomSingleInstanceRole role = PinloomSingleInstanceRole::Error;
    QString error;
    bool activationSent = false;

    bool isPrimary() const;
    bool isSecondary() const;
    bool succeeded() const;
};

struct PinloomSingleInstanceOptions {
    QString serverName;
    int activationTimeoutMs = 300;
    QString activationMessage = QStringLiteral("activate");
};

class PinloomSingleInstanceGuard final : public QObject {
    Q_OBJECT

public:
    using ActivationCompletion = std::function<void(const QString &error)>;
    using ActivationHandler = std::function<void(const QString &message, ActivationCompletion)>;
    explicit PinloomSingleInstanceGuard(PinloomSingleInstanceOptions options, QObject *parent = nullptr);
    ~PinloomSingleInstanceGuard() override;

    PinloomSingleInstanceStartResult start();
    bool isPrimary() const;
    QString serverName() const;
    QString lastError() const;

    void setActivationHandler(ActivationHandler handler);

private:
    PinloomSingleInstanceStartResult listenAsPrimary();
    PinloomSingleInstanceStartResult notifyExistingInstance(bool &listenerMissing) const;
    void handleIncomingActivation();
    void finishIncomingActivation(QLocalSocket *socket, bool expired);

    PinloomSingleInstanceOptions options_;
    QLocalServer *server_ = nullptr;
    QString lastError_;
    bool primary_ = false;
    ActivationHandler activationHandler_;
};

QString defaultPinloomSingleInstanceServerName();
bool sendPinloomSingleInstanceMessage(const QString &serverName,
                                      const QString &message,
                                      int timeoutMs = 300,
                                      QString *error = nullptr, bool *listenerMissing = nullptr);

} // namespace Pinloom
