#pragma once

#include <QVariantMap>
#include "filepicker.h"

class QDBusPendingCallWatcher;

class PortalFilePicker final : public FilePicker {
    Q_OBJECT
public:
    explicit PortalFilePicker(QObject *parent = nullptr);
    ~PortalFilePicker() override;
    void openNotebook(const QString &folder) override;
    void saveNotebook(const QString &suggestedPath) override;
    void openTheme();

signals:
    void themeSelected(const QUrl &url);

private slots:
    void handleResponse(uint response, const QVariantMap &results);

private:
    enum class Action { None, Open, Save, Theme };
    void requestFile(const QString &method, const QString &title, QVariantMap options, Action action);
    bool connectToRequestPath(const QString &path);
    void disconnectFromRequestPath();
    void clearPending();
    void closePendingRequest();

    QString m_pendingPath;
    Action m_pendingAction = Action::None;
    int m_pendingGeneration = 0;
    QDBusPendingCallWatcher *m_pendingWatcher = nullptr;
};
