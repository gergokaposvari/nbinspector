#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "backend.h"

namespace {
QByteArray contents(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}
}

class KernelTests : public QObject {
    Q_OBJECT
private slots:
    void managesAndRunsNotebook() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        qputenv("XDG_DATA_HOME", directory.filePath("state").toUtf8());
        qputenv("UV_PROJECT_ENVIRONMENT", directory.filePath("should-not-be-used").toUtf8());
        qunsetenv("UV_NO_SYNC");
        const auto notebookDirectory = directory.filePath("notebooks");
        QVERIFY(QDir().mkpath(notebookDirectory));
        const auto path = QDir(notebookDirectory).filePath("run.ipynb");
        QFile local(QDir(notebookDirectory).filePath("data.txt"));
        QVERIFY(local.open(QIODevice::WriteOnly));
        QCOMPARE(local.write("local-data"), 10);
        local.close();

        Backend backend;
        backend.requestNew();
        backend.savePath(path);
        QTRY_COMPARE(backend.path(), path);
        QVERIFY(backend.managedEnvironment());
        QVERIFY(backend.environmentPath().startsWith(directory.filePath("state/")));
        QVERIFY(!QFile::exists(backend.environmentPath()));
        auto *model = backend.cells();
        const auto key = [&](int row = 0) { return model->index(row, 0).data(Notebook::Key).toString(); };
        const auto outputs = [&](int row = 0) { return backend.outputPreview(key(row)); };
        const auto text = [&](int row = 0) { return outputs(row).value(0).toMap().value("text").toString(); };
        QSignalSpy trust(&backend, &Backend::trustRequested);
        backend.runCell(key(), false);
        QCOMPARE(trust.count(), 1);
        backend.allowExecution();
        QVERIFY(!backend.kernelActive());
        QVERIFY(!QFile::exists(backend.environmentPath()));
        QVERIFY(!QFile::exists(QDir(notebookDirectory).filePath("pyproject.toml")));

        backend.prepareEnvironment();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 45000);
        const auto venv = backend.environmentPath();
        const auto manifest = QFileInfo(venv).absolutePath() + "/pyproject.toml";
        const auto lockfile = QFileInfo(venv).absolutePath() + "/uv.lock";
        QVERIFY2(contents(manifest).contains("ipykernel"), qPrintable(backend.environmentLog()));
        QVERIFY2(QFile::exists(venv + "/bin/python"), qPrintable(backend.environmentLog()));
        QVERIFY(QFile::exists(lockfile));
        backend.addDependency("colorama");
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 15000);
        QVERIFY2(contents(manifest).contains("colorama"), qPrintable(backend.environmentLog()));
        backend.removeDependency("colorama");
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 15000);
        QVERIFY2(!contents(manifest).contains("colorama"), qPrintable(backend.environmentLog()));
        backend.removeDependency("nbinspect-test-missing-package");
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 8000);
        QVERIFY(backend.status().contains("uv failed"));
        backend.syncEnvironment();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 15000);
        const auto lock = contents(lockfile);

        backend.setSource(key(), "from pathlib import Path\nfrom platform import python_version\n"
                                 "value = 42\nprint(Path('data.txt').read_text(), flush=True)");
        QElapsedTimer elapsed;
        elapsed.start();
        backend.runCell(key(), false);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.running(), 18000);
        qInfo() << "Prepared kernel start and first cell:" << elapsed.elapsed() << "ms";
        QVERIFY2(backend.kernelActive(), qPrintable(backend.status() + '\n' + backend.environmentLog()));
        QCOMPARE(text(), QString("local-data\n"));
        const int firstCount = model->index(0, 0).data(Notebook::Count).toInt();
        QVERIFY(firstCount > 0);

        backend.addCell("code");
        backend.setSource(key(1), "print(value)\nprint(python_version())");
        backend.runCell(key(1), false);
        QTRY_VERIFY(!backend.running());
        QVERIFY2(text(1).startsWith("42\n"), qPrintable(text(1)));
        const auto pythonVersion = text(1).section('\n', 1, 1);
        QVERIFY(!pythonVersion.isEmpty());
        QCOMPARE(contents(lockfile), lock);

        backend.setSource(key(1), "answer = input('Name? ')\nprint(f'Hello {answer}')");
        QSignalSpy prompt(&backend, &Backend::inputRequested);
        backend.runCell(key(1), false);
        QTRY_COMPARE(prompt.count(), 1);
        QCOMPARE(prompt.first().first().toString(), QString("Name? "));
        backend.submitInput("Notebook");
        QTRY_VERIFY(!backend.running());
        QCOMPARE(text(1), QString("Hello Notebook\n"));

        backend.setSource(key(1), "import time\nprint('started', flush=True)\nwhile True: time.sleep(0.1)");
        backend.runCell(key(1), false);
        QTRY_COMPARE(text(1), QString("started\n"));
        backend.interrupt();
        QTRY_VERIFY(!backend.running());
        QVERIFY(backend.kernelActive());
        QCOMPARE(backend.status(), QString("Execution interrupted."));

        backend.setSource(key(), "raise ValueError('stop run all')");
        backend.setSource(key(1), "Path('should-not-run').touch()");
        backend.runAll();
        QTRY_VERIFY(!backend.running());
        QVERIFY(text().contains("ValueError"));
        QVERIFY(!QFile::exists(QDir(notebookDirectory).filePath("should-not-run")));

        backend.restart();
        QTRY_COMPARE_WITH_TIMEOUT(backend.status(), QString("Kernel ready."), 18000);
        backend.setSource(key(), "print(value)");
        backend.runCell(key(), false);
        QTRY_VERIFY(!backend.running());
        QVERIFY(text().contains("NameError"));
        backend.stopKernel();
        QTRY_VERIFY(!backend.kernelActive());
        backend.selectPython(pythonVersion);
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 15000);
        QCOMPARE(contents(QFileInfo(venv).absolutePath() + "/.python-version").trimmed(), pythonVersion.toUtf8());
        backend.save();
        QTRY_VERIFY(!backend.dirty());
        const auto saved = Notebook::read(path);
        QVERIFY(saved.error.isEmpty());
        QCOMPARE(saved.document.cells.at(0).json.value("outputs").toArray().first().toObject().value("ename"), QJsonValue("NameError"));

        qunsetenv("UV_PROJECT_ENVIRONMENT");
        const auto project = directory.filePath("existing");
        QVERIFY(QDir().mkpath(project + "/nested"));
        QVERIFY(QFile::copy(manifest, project + "/pyproject.toml"));
        QVERIFY(QFile::copy(lockfile, project + "/uv.lock"));
        const auto nested = project + "/nested/check.ipynb";
        QVERIFY(QFile::copy(path, nested));
        backend.openPath(nested);
        QTRY_COMPARE(backend.path(), nested);
        QVERIFY(!backend.managedEnvironment());
        QCOMPARE(backend.environmentPath(), project + "/.venv");
        backend.syncEnvironment();
        QTRY_VERIFY_WITH_TIMEOUT(!backend.environmentBusy(), 15000);
        QVERIFY2(QFile::exists(backend.environmentPath() + "/bin/python"), qPrintable(backend.environmentLog()));
        QVERIFY(!QFile::exists(project + "/nested/pyproject.toml"));
    }
};

QTEST_GUILESS_MAIN(KernelTests)
#include "kernel_tests.moc"
