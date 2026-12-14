#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QIcon>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSaveFile>
#include <QTextStream>
#include <QTimer>
#include <QUrl>

#include "backend.h"
#include "theme.h"

namespace {
constexpr auto version = "0.1.0";

int command(const QStringList &args) {
    QTextStream out(stdout), err(stderr);
    if (args == QStringList{"--help"} || args == QStringList{"-h"}) {
        out << "Usage:\n  nbinspect [FILE.ipynb]\n  nbinspect open [--theme THEME.json] [FILE.ipynb]\n"
               "  nbinspect check [--json] FILE.ipynb\n  nbinspect skill install\n";
        return 0;
    }
    if (args == QStringList{"--version"}) {
        out << "nbinspect " << version << '\n';
        return 0;
    }
    if (args.value(0) == "check") {
        auto paths = args.mid(1);
        const bool json = paths.removeOne("--json");
        if (paths.size() != 1) {
            err << "Usage: nbinspect check [--json] FILE.ipynb\n";
            return 1;
        }
        const auto result = Notebook::read(paths.first());
        if (!result.error.isEmpty()) {
            err << result.error << '\n';
            if (json)
                out << QString::fromUtf8(QJsonDocument(QJsonObject{{"valid", false}, {"error", result.error}}).toJson(QJsonDocument::Compact)) << '\n';
            return 1;
        }
        const auto &document = result.document;
        if (json) {
            out << QString::fromUtf8(QJsonDocument(QJsonObject{
                {"valid", true}, {"cells", document.cells.size()}, {"nbformat", document.root.value("nbformat")},
                {"nbformat_minor", document.root.value("nbformat_minor")}}).toJson(QJsonDocument::Compact)) << '\n';
        } else {
            out << "Valid notebook: " << document.cells.size() << " cells\n";
        }
        return 0;
    }
    if (args == QStringList{"skill", "install"}) {
        const auto directory = QDir::home().filePath(".agents/skills/nbinspect");
        const auto path = directory + "/SKILL.md";
        if (QFile::exists(path)) {
            err << "Already exists: " << path << '\n';
            return 1;
        }
        QFile skill(":/agent-skill.md");
        QSaveFile file(path);
        file.setDirectWriteFallback(false);
        if (!QDir().mkpath(directory) || !skill.open(QIODevice::ReadOnly) || !file.open(QIODevice::WriteOnly)) {
            err << "Could not install skill at " << path << '\n';
            return 1;
        }
        const auto contents = skill.readAll();
        if (file.write(contents) != contents.size() || !file.commit()) {
            err << "Could not save skill: " << file.errorString() << '\n';
            return 1;
        }
        out << path << '\n';
        return 0;
    }
    err << "Unknown command. See nbinspect --help.\n";
    return 1;
}
}

int main(int argc, char *argv[]) {
    QStringList args;
    for (int i = 1; i < argc; ++i)
        args.append(QString::fromLocal8Bit(argv[i]));
    const auto first = args.value(0);
    if (first == "check" || first == "skill" || first.startsWith('-')) {
        QCoreApplication app(argc, argv);
        return command(args);
    }
    QString themeFile;
    if (first == "open") {
        args.removeFirst();
        if (args.value(0) == "--theme" && args.size() >= 2 && !args.at(1).startsWith('-')) {
            themeFile = args.at(1);
            args = args.mid(2);
        }
    }
    if (args.size() > 1 || args.value(0).startsWith('-')) {
        QTextStream(stderr) << "Usage: nbinspect open [--theme THEME.json] [FILE.ipynb]\n";
        return 1;
    }
    QLocale::setDefault(QLocale(QLocale::English, QLocale::UnitedStates));
    QGuiApplication app(argc, argv);
    app.setLayoutDirection(Qt::LeftToRight);
    app.setApplicationName("nbinspect");
    app.setApplicationVersion(version);

    // Matches the window to nbinspect.desktop, so the compositor (Wayland app_id)
    // and the launcher pick up the installed icon. The compiled-in copy covers
    // a run from build/, and needs qt6-svg's icon engine.
    app.setDesktopFileName("nbinspect");
    app.setWindowIcon(QIcon::fromTheme("nbinspect", QIcon(":/nbinspect.svg")));

    QQuickStyle::setStyle("Material");

    Theme theme;
    if (!themeFile.isEmpty())
        theme.applyFile(themeFile, false);
    Backend backend;

    QQmlApplicationEngine engine;
    QObject::connect(&backend, &Backend::quitApproved, &app, &QCoreApplication::quit);
    engine.rootContext()->setContextProperty("theme", &theme);
    engine.rootContext()->setContextProperty("backend", &backend);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;
    if (!args.isEmpty())
        backend.openPath(args.first());

    // `omarchy agent look app` runs the app offscreen with these set, to see
    // the window without a display: size it to OMARCHY_LOOK_SIZE when given,
    // press the keys in OMARCHY_LOOK_KEYS through the window's Shortcuts,
    // save it once it has settled, and quit.
    if (const QString shot = qEnvironmentVariable("OMARCHY_LOOK_SCREENSHOT"); !shot.isEmpty()) {
        const QStringList size = qEnvironmentVariable("OMARCHY_LOOK_SIZE").split('x');
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()); window && size.size() == 2)
            window->resize(size[0].toInt(), size[1].toInt());
        const QStringList keys = qEnvironmentVariable("OMARCHY_LOOK_KEYS").split(' ', Qt::SkipEmptyParts);
        for (int i = 0; i < keys.size(); ++i) {
            QTimer::singleShot(800 + i * 300, &app, [&engine, key = QKeySequence(keys[i])] {
                for (QObject *shortcut : engine.rootObjects().constFirst()->findChildren<QObject *>()) {
                    if (qstrcmp(shortcut->metaObject()->className(), "QQuickShortcut") == 0
                        && shortcut->property("enabled").toBool()
                        && QKeySequence(shortcut->property("sequence").toString()) == key) {
                        QMetaObject::invokeMethod(shortcut, "activated");
                        break;
                    }
                }
            });
        }
        const int delay = qEnvironmentVariableIsSet("OMARCHY_LOOK_DELAY_MS") ? qEnvironmentVariableIntValue("OMARCHY_LOOK_DELAY_MS") : 1500;
        QTimer::singleShot(800 + keys.size() * 300 + delay, &app, [&engine, shot] {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst()))
                window->grabWindow().save(shot);
            QCoreApplication::quit();
        });
    }

    return app.exec();
}
