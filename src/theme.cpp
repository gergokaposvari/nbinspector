#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <cmath>

#include "portalfilepicker.h"

namespace {
constexpr qsizetype maxThemeSize = 32 * 1024;

// A partial override inherits a full, contrast-matched palette, even when it changes the mode.
const QVariantMap &palette(bool light) {
    static const QVariantMap dark{
        {"background", QColor("#11111b")}, {"surface", QColor("#1b1c2b")}, {"toolbar", QColor("#171824")},
        {"editor", QColor("#151622")}, {"output", QColor("#12131f")}, {"foreground", QColor("#ededf7")},
        {"muted", QColor("#a7aac4")}, {"border", QColor("#36384f")}, {"accent", QColor("#b9a6ff")},
        {"accentSoft", QColor("#302849")}, {"selection", QColor("#423560")}, {"red", QColor("#ff8b9e")},
        {"green", QColor("#7adcc2")}, {"cyan", QColor("#86d8ff")}, {"amber", QColor("#ffc884")},
        {"syntaxKeyword", QColor("#c8a9ff")}, {"syntaxDefinition", QColor("#8ddfff")},
        {"syntaxDecorator", QColor("#ffb4a7")}, {"syntaxBuiltin", QColor("#9cc7ff")},
        {"syntaxString", QColor("#9de6c6")}, {"syntaxNumber", QColor("#ffc58b")},
        {"syntaxComment", QColor("#8e93b0")}, {"syntaxOperator", QColor("#e8b3fb")},
    };
    static const QVariantMap daylight{
        {"background", QColor("#f2f1f9")}, {"surface", QColor("#ffffff")}, {"toolbar", QColor("#eceaf6")},
        {"editor", QColor("#f8f7fd")}, {"output", QColor("#f0eef9")}, {"foreground", QColor("#252239")},
        {"muted", QColor("#605d77")}, {"border", QColor("#c9c4dc")}, {"accent", QColor("#6040b0")},
        {"accentSoft", QColor("#e9e1fa")}, {"selection", QColor("#dacbf6")}, {"red", QColor("#a0294d")},
        {"green", QColor("#166a57")}, {"cyan", QColor("#005e7b")}, {"amber", QColor("#804717")},
        {"syntaxKeyword", QColor("#642bab")}, {"syntaxDefinition", QColor("#005f7d")},
        {"syntaxDecorator", QColor("#a13e37")}, {"syntaxBuiltin", QColor("#234d9c")},
        {"syntaxString", QColor("#086645")}, {"syntaxNumber", QColor("#894815")},
        {"syntaxComment", QColor("#646781")}, {"syntaxOperator", QColor("#7b3795")},
    };
    return light ? daylight : dark;
}

double luminance(const QColor &color) {
    const auto linear = [](double value) { return value <= .04045 ? value / 12.92 : std::pow((value + .055) / 1.055, 2.4); };
    return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
}
}

Theme::Theme(const QString &settingsDirectory, QObject *parent)
    : QObject(parent),
      m_path(QDir(settingsDirectory.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
                                             : settingsDirectory).filePath("theme.json")),
      m_colors(palette(false)) {
    if (QFileInfo::exists(m_path))
        applyFile(m_path, false);
}

QString Theme::name() const {
    return !m_overridden ? QStringLiteral("Midnight Iris") : m_name.isEmpty() ? tr("Custom Theme") : m_name;
}

QColor Theme::accentForeground() const {
    return luminance(accent()) > .179 ? QColor(Qt::black) : QColor(Qt::white);
}

bool Theme::fail(QString message) {
    m_problem = std::move(message);
    emit changed();
    return false;
}

bool Theme::applyFile(const QString &path, bool persist) {
    if (!QFileInfo(path).isFile())
        return fail(tr("Select a regular JSON theme file."));
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return fail(tr("Could not read the theme: %1").arg(input.errorString()));
    const QByteArray bytes = input.read(maxThemeSize + 1);
    if (input.error() != QFileDevice::NoError)
        return fail(tr("Could not read the theme: %1").arg(input.errorString()));
    if (bytes.size() > maxThemeSize)
        return fail(tr("Theme files must be at most 32 KB."));
    input.close();

    const auto theme = QJsonDocument::fromJson(bytes).object();
    const auto values = theme.value("colors").toObject();
    if (values.isEmpty())
        return fail(tr("A theme must be a JSON object with a non-empty colors object."));
    static const QRegularExpression hexColor("^#[0-9a-fA-F]{6}$");
    QVariantMap overrides;
    for (auto it = values.begin(); it != values.end(); ++it) {
        if (!palette(false).contains(it.key()) || !hexColor.match(it.value().toString()).hasMatch())
            return fail(tr("Invalid theme color: %1. Use a known color name and #RRGGBB.").arg(it.key()));
        overrides.insert(it.key(), QColor(it.value().toString()));
    }
    const bool light = overrides.contains("background") && luminance(overrides.value("background").value<QColor>()) > .37;
    auto next = palette(light);
    for (auto it = overrides.cbegin(); it != overrides.cend(); ++it)
        next.insert(it.key(), it.value());

    if (persist) {
        if (!QDir().mkpath(QFileInfo(m_path).absolutePath()))
            return fail(tr("Could not create the app theme settings directory."));
        QSaveFile file(m_path);
        file.setDirectWriteFallback(false);
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
            return fail(tr("Could not save the theme: %1").arg(file.errorString()));
    }

    m_colors = std::move(next);
    m_name = theme.value("name").toString().trimmed().left(80);
    m_problem.clear();
    m_overridden = true;
    m_light = light;
    emit changed();
    return true;
}

void Theme::chooseOverride() {
    if (!m_picker) {
        m_picker = new PortalFilePicker(this);
        connect(m_picker, &PortalFilePicker::themeSelected, this, [this](const QUrl &url) { applyFile(url.toLocalFile(), true); });
        connect(m_picker, &FilePicker::failed, this, &Theme::fail);
    }
    m_picker->openTheme();
}

void Theme::reset() {
    QFile file(m_path);
    if (file.exists() && !file.remove()) {
        fail(tr("Could not reset the theme: %1").arg(file.errorString()));
        return;
    }
    m_colors = palette(false);
    m_name.clear();
    m_problem.clear();
    m_overridden = false;
    m_light = false;
    emit changed();
}
