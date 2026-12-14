#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "presentation.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

class TestPicker final : public FilePicker {
public:
    using FilePicker::FilePicker;
    void openNotebook(const QString &) override { emit openSelected(QUrl::fromLocalFile(path)); }
    void saveNotebook(const QString &) override { emit saveSelected(QUrl::fromLocalFile(path)); }
    QString path;
};

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

} // namespace

class NotebookInspectorTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void editsPreserveNotebookPayloads() {
        QTemporaryDir directory;
        const auto src = QFINDTESTDATA("demo.ipynb");
        const auto input = Notebook::read(src);
        QVERIFY2(input.error.isEmpty(), qPrintable(input.error));
        Notebook model;
        model.load(input.document);
        const auto first = model.at(0).key;
        const auto second = model.at(1).key;
        const auto editedText = QStringLiteral("# Revised\u00a0notes\nLast line");
        model.setSource(first, editedText);
        model.move(first, 1);
        QVERIFY(model.dirty());
        const auto copy = directory.filePath("copy.ipynb");
        QVERIFY(Notebook::write(copy, model.snapshot(), {}).error.isEmpty());
        const auto reopened = Notebook::read(copy);
        QVERIFY(reopened.error.isEmpty());
        QCOMPARE(reopened.document.root, input.document.root);
        QCOMPARE(reopened.document.cells.at(0).json, input.document.cells.at(1).json);
        QCOMPARE(reopened.document.cells.at(1).json.value("id"), QJsonValue("overview"));
        QCOMPARE(reopened.document.cells.at(1).json.value("attachments"), input.document.cells.first().json.value("attachments"));
        QCOMPARE(reopened.document.cells.at(1).source, editedText);

        model.undo();
        QCOMPARE(model.at(1).key, second);
        model.undo();
        QVERIFY(!model.dirty());
        model.setSource(first, editedText);
        model.setSource(first, input.document.cells.first().source);
        QVERIFY(!model.dirty());

        model.clearOutputs(second);
        QVERIFY(model.outputs(second).isEmpty());
        model.undo();
        QCOMPARE(model.outputs(second), input.document.cells.at(1).json.value("outputs").toArray());
    }

    void externalEditIsNotOverwritten() {
        QTemporaryDir directory;
        const auto target = directory.filePath("notebook.ipynb");
        QVERIFY(QFile::copy(QFINDTESTDATA("demo.ipynb"), target));
        const auto parsed = Notebook::read(target);
        QVERIFY(parsed.error.isEmpty());
        const QByteArray external = "{\"saved_by\":\"another editor\"}";
        QVERIFY(write(target, external));
        QVERIFY(!Notebook::write(target, parsed.document, parsed.document.fingerprint).error.isEmpty());
        QFile file(target);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), external);
        QVERIFY(!Notebook::read(target).error.isEmpty());
        QVERIFY(!Notebook::write(directory.filePath("missing/other.ipynb"), parsed.document, {}).error.isEmpty());
    }

    void richOutputsCannotLoadExternalContent() {
        const QJsonObject data{{"text/html", "<table onclick='bad()'><tr><td><img src='http://example.test/a'>Ridge</td></tr></table>"}};
        const auto output = Presentation::outputs({QJsonObject{{"output_type", "display_data"}, {"data", data}}});
        const auto table = output.first().toMap().value("text").toString();
        QVERIFY(table.contains("<td>Ridge</td>"));
        QVERIFY(!table.contains("example.test"));
        QVERIFY(!table.contains("onclick"));
        const auto markdown = Presentation::markdown("## Ridge\n\n![Plot](https://example.test/leak) <img src='https://example.test/raw'>");
        QVERIFY(markdown.contains("Ridge"));
        QVERIFY(!markdown.contains("<img", Qt::CaseInsensitive));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeFollowsShellTextSize() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("theme"));
        QVERIFY(write(dir.filePath("theme/shell.toml"), "[font]\nbase-size = 15\n"));
        Theme theme(dir.path());
        QCOMPARE(theme.textSize(), 15);
        QVERIFY(write(dir.filePath("shell.toml"), "[other]\nbase-size = 30\n[font] # override\nbase-size = 18\n"));
        QTRY_COMPARE(theme.textSize(), 18);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        TestPicker picker;
        picker.path = dir.filePath("draft.ipynb");
        auto demo = Notebook::read(QFINDTESTDATA("demo.ipynb")).document;
        QImage plot(16, 16, QImage::Format_RGB32);
        plot.fill(Qt::green);
        QByteArray png;
        QBuffer buffer(&png);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(plot.save(&buffer, "PNG"));
        auto plots = demo.cells[1].json.value("outputs").toArray();
        const QJsonObject data{{"image/png", QString::fromLatin1(png.toBase64())}};
        plots.append(QJsonObject{{"output_type", "display_data"}, {"data", data}, {"metadata", QJsonObject{}}});
        demo.cells[1].json.insert("outputs", plots);
        QVERIFY(Notebook::write(picker.path, demo, {}).error.isEmpty());
        Backend backend(nullptr, &picker);

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        QTest::keyClick(window, Qt::Key_O, Qt::ControlModifier);
        QTRY_COMPARE(backend.cellTotal(), 3);
        auto *view = item(window->contentItem(), "notebookCells");
        QVERIFY(view);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>());
        QTRY_VERIFY(item(window->contentItem(), "imageOutput"));
        QTRY_COMPARE(item(window->contentItem(), "imageOutput")->property("status").toInt(), 1);
        QVERIFY(!backend.kernelActive());
        QVERIFY(!backend.trusted());
        QTest::keyClick(window, Qt::Key_F2);
        auto *editor = item(window->contentItem(), "cellEditor");
        QVERIFY(editor);
        QTRY_VERIFY(editor->hasActiveFocus());
        QTest::keyClick(window, Qt::Key_End);
        QTest::keyClick(window, Qt::Key_X);
        QVERIFY(backend.dirty());
        auto *model = backend.cells();
        const auto originalKey = model->index(0, 0).data(Notebook::Key).toString();
        const auto edited = model->index(0, 0).data(Notebook::Source).toString();
        QVERIFY(edited.startsWith("# Trail sensor reportx"));
        backend.moveCell(originalKey, 1);
        QTRY_COMPARE(backend.selected(), 1);
        QTRY_COMPARE(window->property("editingKey").toString(), originalKey);
        QTRY_COMPARE(editor->property("text").toString(), edited);

        QTest::keyClick(window, Qt::Key_W, Qt::ControlModifier);
        auto *discard = window->findChild<QObject *>("discardDialog");
        QVERIFY(discard);
        QTRY_VERIFY(discard->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!discard->property("visible").toBool());
        QVERIFY(backend.opened());
        QVERIFY(backend.dirty());

        QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
        QTRY_VERIFY(!backend.dirty());
        const auto saved = Notebook::read(picker.path);
        QVERIFY(saved.error.isEmpty());
        QCOMPARE(saved.document.cells.at(1).source, edited);
        backend.setSelected(0);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>()
                    && view->property("currentItem").value<QQuickItem *>()->property("cellKind") == QStringLiteral("code"));
        QTest::keyClick(window, Qt::Key_Return, Qt::ControlModifier);
        auto *trust = window->findChild<QObject *>("trustDialog");
        QVERIFY(trust);
        QTRY_VERIFY(trust->property("opened").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!trust->property("visible").toBool());
        QVERIFY(!backend.kernelActive());

        auto *help = window->findChild<QObject *>("help");
        QVERIFY(help);
        QTest::keyClick(window, Qt::Key_F1);
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }

    void largeNotebookKeepsOnlyNearbyCellsAlive() {
        QTemporaryDir dir;
        auto fixture = Notebook::blank();
        const QString source(180, 'x');
        const QJsonArray outputs{QJsonObject{{"output_type", "stream"}, {"name", "stdout"}, {"text", QString(6000, 'y')}}};
        for (int i = 0; i < 1200; ++i) {
            const auto key = QString::number(i);
            fixture.cells.append({key, QJsonObject{{"id", key}, {"cell_type", "code"}, {"source", source},
                                                  {"metadata", QJsonObject{}}, {"outputs", outputs},
                                                  {"execution_count", QJsonValue::Null}}, source});
        }
        const auto path = dir.filePath("large.ipynb");
        QVERIFY(Notebook::write(path, fixture, {}).error.isEmpty());
        Translator translator(dir.filePath("language"));
        Theme theme(dir.path());
        Backend backend;
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        QElapsedTimer elapsed;
        elapsed.start();
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        qInfo() << "Offscreen window exposure:" << elapsed.restart() << "ms";
        backend.openPath(path);
        QTRY_COMPARE(backend.cellTotal(), 1200);
        auto *view = item(window->contentItem(), "notebookCells");
        QVERIFY(view);
        backend.setSelected(1199);
        QTRY_VERIFY(view->property("currentItem").value<QQuickItem *>()
                    && view->property("currentItem").value<QQuickItem *>()->property("index").toInt() == 1199);
        auto *content = view->property("contentItem").value<QQuickItem *>();
        QVERIFY(content);
        int delegates = 0;
        for (const auto *child : content->childItems())
            delegates += child->objectName() == "notebookCell";
        QVERIFY(delegates > 0);
        QVERIFY(delegates < 24);
        qInfo() << "Open and jump to last cell:" << elapsed.elapsed() << "ms;" << delegates << "cell delegates of" << backend.cellTotal();
    }
};

QTEST_MAIN(NotebookInspectorTests)
#include "nbinspect_tests.moc"
