#include "backend.h"

#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QQuickTextDocument>
#include <QTextDocument>
#include <QtConcurrentRun>

#include "filepicker.h"
#include "portalfilepicker.h"
#include "presentation.h"

namespace {
QString absolutePath(const QString &path) {
    const QFileInfo file(path);
    const auto canonical = file.canonicalFilePath();
    return canonical.isEmpty() ? file.absoluteFilePath() : canonical;
}
}

Backend::Backend(QObject *parent, FilePicker *picker)
    : QObject(parent), m_picker(picker ? picker : new PortalFilePicker(this)) {
    connect(&m_notebook, &Notebook::dirtyChanged, this, &Backend::dirtyChanged);
    connect(&m_notebook, &Notebook::modelReset, this, &Backend::cellTotalChanged);
    connect(&m_notebook, &Notebook::rowsInserted, this, &Backend::cellTotalChanged);
    connect(&m_notebook, &Notebook::rowsRemoved, this, &Backend::cellTotalChanged);
    connect(m_picker, &FilePicker::openSelected, this, [this](const QUrl &url) { openPath(url.toLocalFile()); });
    connect(m_picker, &FilePicker::saveSelected, this, [this](const QUrl &url) { savePath(url.toLocalFile()); });
    connect(m_picker, &FilePicker::cancelled, this, [this] { m_afterSave = Action::None; });
    connect(m_picker, &FilePicker::failed, this, [this](const QString &message) {
        m_afterSave = Action::None;
        setStatus(message);
    });
    connect(&m_runtime, &Runtime::changed, this, [this] {
        emit runtimeChanged();
        runtimeSettled();
    });
    connect(&m_runtime, &Runtime::error, this, &Backend::setStatus);
    connect(&m_runtime, &Runtime::environmentFinished, this, &Backend::setStatus);
    connect(&m_runtime, &Runtime::started, this, [this] {
        setStatus(tr("Kernel ready."));
        runNext();
    });
    connect(&m_runtime, &Runtime::stopped, this, [this] {
        const bool wasRunning = running();
        m_active.clear();
        m_runQueue.clear();
        m_displays.clear();
        if (wasRunning)
            emit executionChanged();
        if (std::exchange(m_restart, false) && !m_afterRuntime) {
            setStatus(tr("Starting Python kernel…"));
            m_runtime.start();
        } else {
            if (m_status == tr("Stopping Python kernel…"))
                setStatus(tr("Kernel stopped."));
            runtimeSettled();
        }
    });
    connect(&m_runtime, &Runtime::message, this, &Backend::kernelMessage);
}

QString Backend::title() const {
    return m_path.isEmpty() ? tr("Untitled Notebook") : QFileInfo(m_path).fileName();
}

void Backend::refreshLanguage() { emit documentChanged(); }

void Backend::setStatus(QString message) {
    if (m_status == message)
        return;
    m_status = std::move(message);
    emit statusChanged();
}

void Backend::setSelected(int row) {
    const int next = cellTotal() ? qBound(0, row, cellTotal() - 1) : -1;
    if (next != m_selected) {
        m_notebook.closeUndoGroup();
        m_selected = next;
        emit selectionChanged();
    }
}

void Backend::requestOpen() { request(Action::Open); }
void Backend::requestNew() { request(Action::New); }
void Backend::requestClose() { request(Action::Close); }
void Backend::requestQuit() { request(Action::Quit); }

void Backend::request(Action action) {
    if (m_io || m_afterRuntime) {
        setStatus(tr("Wait for the current file operation to finish."));
        return;
    }
    if (dirty()) {
        m_pending = action;
        emit discardRequested();
    } else {
        perform(action);
    }
}

void Backend::discardChanges() { perform(std::exchange(m_pending, Action::None)); }
void Backend::cancelDiscard() { m_pending = Action::None; }

void Backend::saveChanges() {
    m_afterSave = std::exchange(m_pending, Action::None);
    save();
}

void Backend::perform(Action action) {
    switch (action) {
    case Action::Open:
        m_picker->openNotebook(m_path.isEmpty() ? QDir::homePath() : QFileInfo(m_path).absolutePath());
        break;
    case Action::New:
        afterRuntime([this] {
            setDocument(Notebook::blank(), {}, true);
            addCell("code");
            m_notebook.markSaved(m_notebook.snapshot(), {});
        });
        break;
    case Action::Close:
        afterRuntime([this] { setDocument(Notebook::blank(), {}, false); });
        break;
    case Action::Quit:
        afterRuntime([this] { emit quitApproved(); });
        break;
    case Action::None:
        break;
    }
}

void Backend::afterRuntime(std::function<void()> action) {
    m_afterRuntime = std::move(action);
    m_restart = false;
    cancelExecution();
    if (m_runtime.kernelActive())
        stopKernel();
    if (m_runtime.environmentBusy())
        m_runtime.cancelEnvironment();
    runtimeSettled();
}

void Backend::runtimeSettled() {
    if (!m_runtime.kernelActive() && !m_runtime.environmentBusy() && m_afterRuntime)
        std::exchange(m_afterRuntime, {})();
}

void Backend::setDocument(Notebook::Document document, const QString &path, bool opened) {
    m_opened = opened;
    m_path = path;
    m_trusted = false;
    const auto metadata = document.root.value("metadata").toObject();
    const auto language = metadata.value("kernelspec").toObject().value("language").toString(
        metadata.value("language_info").toObject().value("name").toString());
    m_python = language.isEmpty() || language.compare("python", Qt::CaseInsensitive) == 0;
    m_notebook.load(std::move(document));
    setSelected(0);
    m_runtime.setNotebookDirectory(path.isEmpty() ? QString{} : QFileInfo(path).absolutePath());
    setStatus({});
    emit documentChanged();
    emit executionChanged();
}

void Backend::openPath(const QString &path) {
    if (m_io || m_afterRuntime || path.isEmpty())
        return;
    m_io = true;
    const auto target = absolutePath(path);
    auto *watcher = new QFutureWatcher<Notebook::ReadResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, target] {
        auto result = watcher->result();
        watcher->deleteLater();
        m_io = false;
        if (!result.error.isEmpty()) {
            setStatus(tr("Could not open %1: %2").arg(QFileInfo(target).fileName(), result.error));
            return;
        }
        afterRuntime([this, target, document = std::move(result.document)]() mutable {
            setDocument(std::move(document), target, true);
        });
    });
    setStatus(tr("Opening notebook…"));
    watcher->setFuture(QtConcurrent::run([target] { return Notebook::read(target); }));
}

void Backend::save() {
    if (!opened() || m_io || m_afterRuntime)
        return;
    if (m_path.isEmpty()) {
        saveAs();
    } else if (dirty()) {
        savePath(m_path);
    } else {
        perform(std::exchange(m_afterSave, Action::None));
    }
}

void Backend::saveAs() {
    if (opened() && !m_io && !m_afterRuntime)
        m_picker->saveNotebook(m_path.isEmpty() ? QDir::home().filePath(QStringLiteral("Untitled.ipynb")) : m_path);
}

void Backend::savePath(const QString &path) {
    if (!opened() || m_io || m_afterRuntime || path.isEmpty())
        return;
    const auto target = absolutePath(path);
    const auto document = m_notebook.snapshot();
    const auto expected = target == m_path ? document.fingerprint : QByteArray{};
    const auto oldDirectory = QFileInfo(m_path).absolutePath();
    m_io = true;
    auto *watcher = new QFutureWatcher<Notebook::WriteResult>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, target, document, oldDirectory] {
        const auto result = watcher->result();
        watcher->deleteLater();
        m_io = false;
        if (!result.error.isEmpty()) {
            m_afterSave = Action::None;
            setStatus(tr("Could not save %1: %2").arg(QFileInfo(target).fileName(), result.error));
            return;
        }
        const auto directory = QFileInfo(target).absolutePath();
        const bool changeEnvironment = m_path.isEmpty() || directory != oldDirectory;
        m_path = target;
        m_notebook.markSaved(document, result.fingerprint);
        setStatus(tr("Notebook saved."));
        emit documentChanged();
        const auto finish = [this, directory, changeEnvironment] {
            if (changeEnvironment) {
                m_trusted = false;
                m_runtime.setNotebookDirectory(directory);
                emit executionChanged();
            }
            const auto action = std::exchange(m_afterSave, Action::None);
            if (action != Action::None)
                request(action);
        };
        if (changeEnvironment)
            afterRuntime(finish);
        else
            finish();
    });
    setStatus(tr("Saving notebook…"));
    watcher->setFuture(QtConcurrent::run([target, document, expected] { return Notebook::write(target, document, expected); }));
}

void Backend::setSource(const QString &key, const QString &text) { m_notebook.setSource(key, text); }

void Backend::setEditorSource(const QString &key, QQuickTextDocument *document) {
    if (!document || !document->textDocument())
        return;
    auto text = document->textDocument()->toRawText();
    text.replace(QChar::ParagraphSeparator, '\n');
    setSource(key, text);
}

void Backend::highlightPython(QQuickTextDocument *document, bool enabled) {
    if (document && document->textDocument())
        Presentation::highlightPython(document, enabled && m_python);
}

void Backend::addCell(const QString &kind) {
    if (m_opened) {
        const auto key = m_notebook.insert(m_selected + 1, kind);
        if (!key.isEmpty())
            setSelected(m_notebook.row(key));
    }
}

void Backend::moveCell(const QString &key, int offset) {
    m_notebook.move(key, offset);
    fixSelection(key);
}

void Backend::deleteCell(const QString &key) {
    if (!running()) {
        m_notebook.remove(key);
        forgetDisplays(key);
        setSelected(m_selected);
    }
}

void Backend::setKind(const QString &key, const QString &kind) {
    if (!running()) {
        m_notebook.setKind(key, kind);
        forgetDisplays(key);
    }
}

void Backend::undo() {
    if (running())
        return;
    const auto key = m_selected >= 0 ? m_notebook.at(m_selected).key : QString{};
    m_notebook.undo();
    m_displays.clear();
    fixSelection(key);
}

void Backend::redo() {
    if (running())
        return;
    const auto key = m_selected >= 0 ? m_notebook.at(m_selected).key : QString{};
    m_notebook.redo();
    m_displays.clear();
    fixSelection(key);
}

void Backend::clearOutputs(const QString &key) {
    if (!running()) {
        forgetDisplays(key);
        m_notebook.clearOutputs(key);
    }
}

void Backend::fixSelection(const QString &key) {
    const auto found = m_notebook.row(key);
    setSelected(found < 0 ? m_selected : found);
}

QVariantList Backend::outputPreview(const QString &key) const { return Presentation::outputs(m_notebook.outputs(key)); }
QString Backend::markdownPreview(const QString &source) const { return Presentation::markdown(source); }
