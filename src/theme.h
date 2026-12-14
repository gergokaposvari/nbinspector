#pragma once

#include <QColor>
#include <QObject>
#include <QVariantMap>

class PortalFilePicker;

class Theme final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(QColor background READ background NOTIFY changed)
    Q_PROPERTY(QColor foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QVariantMap colors READ colors NOTIFY changed)
    Q_PROPERTY(bool light READ light NOTIFY changed)
    Q_PROPERTY(int radius READ radius CONSTANT)
    Q_PROPERTY(int textSize READ textSize CONSTANT)
    Q_PROPERTY(QString name READ name NOTIFY changed)
    Q_PROPERTY(bool overridden READ overridden NOTIFY changed)
    Q_PROPERTY(QString problem READ problem NOTIFY changed)
public:
    explicit Theme(const QString &settingsDirectory = {}, QObject *parent = nullptr);
    QColor accent() const { return color("accent"); }
    QColor background() const { return color("background"); }
    QColor foreground() const { return color("foreground"); }
    QColor accentForeground() const;
    QVariantMap colors() const { return m_colors; }
    bool light() const { return m_light; }
    int radius() const { return 11; }
    int textSize() const { return 14; }
    QString name() const;
    bool overridden() const { return m_overridden; }
    QString problem() const { return m_problem; }
    bool applyFile(const QString &path, bool persist);

    Q_INVOKABLE void chooseOverride();
    Q_INVOKABLE void reset();

signals:
    void changed();

private:
    QColor color(const QString &key) const { return m_colors.value(key).value<QColor>(); }
    bool fail(QString message);

    QString m_path, m_name, m_problem;
    QVariantMap m_colors;
    bool m_overridden = false;
    bool m_light = false;
    PortalFilePicker *m_picker = nullptr;
};
