#pragma once

#include <QObject>
#include <QJsonArray>
#include <QVariantList>

class QQuickTextDocument;

class Presentation final : public QObject {
    Q_OBJECT
public:
    static QVariantList outputs(const QJsonArray &outputs);
    static QString markdown(const QString &source);
    static void highlightPython(QQuickTextDocument *document, bool enabled, const QVariantMap &colors);
};
