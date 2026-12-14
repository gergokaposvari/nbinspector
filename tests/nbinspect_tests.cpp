#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>
#include <QtTest>

#include "backend.h"
#include "filepicker.h"
#include "presentation.h"
#include "theme.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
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

QColor tokenColor(QQuickItem *item, int line, int column) {
    auto *quickDocument = item ? item->property("textDocument").value<QQuickTextDocument *>() : nullptr;
    if (!quickDocument)
        return {};
    const auto block = quickDocument->textDocument()->findBlockByNumber(line);
    if (!block.isValid())
        return {};
    for (const auto &span : block.layout()->formats())
        if (column >= span.start && column < span.start + span.length)
            return span.format.foreground().color();
    return {};
}

class TestPicker final : public FilePicker {
public:
    using FilePicker::FilePicker;
    void openNotebook(const QString &) override { emit openSelected(QUrl::fromLocalFile(path)); }
    void saveNotebook(const QString &) override { emit saveSelected(QUrl::fromLocalFile(path)); }
    QString path;
};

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

    void themeOverridePersistsOnlyWhenChosen() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir("theme"));
        QVERIFY(write(dir.filePath("theme/colors.toml"), "mode = \"light\"\naccent = \"#000000\"\n"));
        Theme theme(dir.path());
        QCOMPARE(theme.name(), QString("Midnight Iris"));
        QVERIFY(!theme.overridden());
        QVERIFY(!theme.light());

        const auto candidate = dir.filePath("palette.json");
        QVERIFY(write(candidate, R"({"name":"Paper","colors":{"background":"#faf7f0","accent":"#285045"}})"));
        QVERIFY(theme.applyFile(candidate, false));
        QCOMPARE(theme.background(), QColor("#faf7f0"));
        QCOMPARE(theme.accentForeground(), QColor(Qt::white));
        QVERIFY(theme.light());
        QVERIFY(Theme(dir.path()).background() != theme.background());
        QVERIFY(!QFile::exists(dir.filePath("theme.json")));

        QVERIFY(theme.applyFile(candidate, true));
        QVERIFY(write(candidate, R"({"colors":{"syntaxKeyword":"not-a-color"}})"));
        QVERIFY(!theme.applyFile(candidate, true));
        QVERIFY(!theme.problem().isEmpty());
        QCOMPARE(theme.name(), QString("Paper"));

        Theme reloaded(dir.path());
        QCOMPARE(reloaded.background(), theme.background());
        QCOMPARE(reloaded.accent(), QColor("#285045"));
        reloaded.reset();
        QVERIFY(!reloaded.overridden());
        QVERIFY(!QFile::exists(dir.filePath("theme.json")));
        QCOMPARE(Theme(dir.path()).name(), QString("Midnight Iris"));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        QTemporaryDir dir;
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
        QTRY_COMPARE(tokenColor(item(window->contentItem(), "pythonPreview"), 0, 0),
                     theme.colors().value("syntaxKeyword").value<QColor>());
        auto *preview = item(window->contentItem(), "pythonPreview");
        QCOMPARE(tokenColor(preview, 3, 4), theme.colors().value("syntaxString").value<QColor>());
        QCOMPARE(tokenColor(preview, 4, 25), theme.colors().value("syntaxNumber").value<QColor>());
        const auto candidate = dir.filePath("palette.json");
        QVERIFY(write(candidate, R"({"colors":{"background":"#faf7f0","syntaxKeyword":"#5A315F"}})"));
        QVERIFY(theme.applyFile(candidate, false));
        QTRY_COMPARE(window->color(), QColor("#faf7f0"));
        QTRY_COMPARE(tokenColor(item(window->contentItem(), "pythonPreview"), 0, 0), QColor("#5A315F"));
        theme.reset();
        QVERIFY(!backend.kernelActive());
        QVERIFY(!backend.trusted());
        view->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(backend.selected(), 1);
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_COMPARE(backend.selected(), 0);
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
        QTest::keyClick(window, Qt::Key_F2);
        QTRY_VERIFY(editor->hasActiveFocus());
        QTRY_COMPARE(tokenColor(editor, 0, 0), theme.colors().value("syntaxKeyword").value<QColor>());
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
        Theme theme(dir.path());
        Backend backend;
        QQmlApplicationEngine engine;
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
