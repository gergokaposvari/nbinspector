#pragma once

#include <QObject>
#include <QUrl>

class FilePicker : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    virtual void openNotebook(const QString &folder) = 0;
    virtual void saveNotebook(const QString &suggestedPath) = 0;

signals:
    void openSelected(const QUrl &url);
    void saveSelected(const QUrl &url);
    void cancelled();
    void failed(const QString &message);
};
