#pragma once

#include <QObject>
#include <QPair>
#include <QQuickTextDocument>
#include <QUrl>
#include <QVariantList>
#include <functional>

#include "notebook.h"
#include "runtime.h"

class FilePicker;

class Backend final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel *cells READ cells CONSTANT)
    Q_PROPERTY(bool opened READ opened NOTIFY documentChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY dirtyChanged)
    Q_PROPERTY(bool running READ running NOTIFY executionChanged)
    Q_PROPERTY(bool trusted READ trusted NOTIFY executionChanged)
    Q_PROPERTY(bool kernelActive READ kernelActive NOTIFY runtimeChanged)
    Q_PROPERTY(bool environmentBusy READ environmentBusy NOTIFY runtimeChanged)
    Q_PROPERTY(bool managedEnvironment READ managedEnvironment NOTIFY runtimeChanged)
    Q_PROPERTY(QString environmentPath READ environmentPath NOTIFY runtimeChanged)
    Q_PROPERTY(QString environmentLog READ environmentLog NOTIFY runtimeChanged)
    Q_PROPERTY(QString title READ title NOTIFY documentChanged)
    Q_PROPERTY(QString path READ path NOTIFY documentChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(int cellTotal READ cellTotal NOTIFY cellTotalChanged)
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY selectionChanged)
public:
    explicit Backend(QObject *parent = nullptr, FilePicker *picker = nullptr);
    QAbstractItemModel *cells() { return &m_notebook; }
    bool opened() const { return m_opened; }
    bool dirty() const { return m_notebook.dirty(); }
    bool running() const { return !m_runQueue.isEmpty() || !m_active.isEmpty(); }
    bool trusted() const { return m_trusted; }
    bool kernelActive() const { return m_runtime.kernelActive(); }
    bool environmentBusy() const { return m_runtime.environmentBusy(); }
    bool managedEnvironment() const { return m_runtime.managedEnvironment(); }
    QString environmentPath() const { return m_runtime.environmentPath(); }
    QString environmentLog() const { return m_runtime.environmentLog(); }
    QString title() const;
    QString path() const { return m_path; }
    QString status() const { return m_status; }
    int cellTotal() const { return m_notebook.rowCount(); }
    int selected() const { return m_selected; }
    void setSelected(int row);
    void openPath(const QString &path);
    void savePath(const QString &path);
    void refreshLanguage();

    Q_INVOKABLE void requestOpen();
    Q_INVOKABLE void requestNew();
    Q_INVOKABLE void requestClose();
    Q_INVOKABLE void requestQuit();
    Q_INVOKABLE void discardChanges();
    Q_INVOKABLE void cancelDiscard();
    Q_INVOKABLE void saveChanges();
    Q_INVOKABLE void save();
    Q_INVOKABLE void saveAs();
    Q_INVOKABLE void setSource(const QString &key, const QString &text);
    Q_INVOKABLE void setEditorSource(const QString &key, QQuickTextDocument *document);
    Q_INVOKABLE void highlightPython(QQuickTextDocument *document, bool enabled);
    Q_INVOKABLE void addCell(const QString &kind);
    Q_INVOKABLE void moveCell(const QString &key, int offset);
    Q_INVOKABLE void deleteCell(const QString &key);
    Q_INVOKABLE void setKind(const QString &key, const QString &kind);
    Q_INVOKABLE void undo();
    Q_INVOKABLE void redo();
    Q_INVOKABLE void clearOutputs(const QString &key);
    Q_INVOKABLE QVariantList outputPreview(const QString &key) const;
    Q_INVOKABLE QString markdownPreview(const QString &source) const;

    Q_INVOKABLE void runCell(const QString &key, bool advance);
    Q_INVOKABLE void runAll();
    Q_INVOKABLE void allowExecution();
    Q_INVOKABLE void cancelExecution();
    Q_INVOKABLE void interrupt();
    Q_INVOKABLE void restart();
    Q_INVOKABLE void stopKernel();
    Q_INVOKABLE void submitInput(const QString &value) { m_runtime.submitInput(value); }
    Q_INVOKABLE void cancelInput();
    Q_INVOKABLE void prepareEnvironment();
    Q_INVOKABLE void syncEnvironment();
    Q_INVOKABLE void addDependency(const QString &name);
    Q_INVOKABLE void removeDependency(const QString &name);
    Q_INVOKABLE void selectPython(const QString &version);
    Q_INVOKABLE void cancelEnvironment() { m_runtime.cancelEnvironment(); }

signals:
    void documentChanged();
    void dirtyChanged();
    void executionChanged();
    void runtimeChanged();
    void statusChanged();
    void cellTotalChanged();
    void selectionChanged();
    void discardRequested();
    void trustRequested();
    void quitApproved();
    void inputRequested(const QString &prompt, bool secret);

private:
    enum class Action { None, Open, New, Close, Quit };
    void setStatus(QString message);
    void request(Action action);
    void perform(Action action);
    void afterRuntime(std::function<void()> action);
    void runtimeSettled();
    void setDocument(Notebook::Document document, const QString &path, bool opened);
    void fixSelection(const QString &key);
    void requestRuns(QList<QPair<QString, QString>> queue);
    void runNext();
    void kernelMessage(const QJsonObject &message);
    void forgetDisplays(const QString &cellKey);
    bool hasEnvironment();

    Notebook m_notebook;
    Runtime m_runtime;
    FilePicker *m_picker;
    QString m_path, m_status, m_active;
    bool m_opened = false;
    bool m_io = false;
    bool m_trusted = false;
    bool m_python = true;
    bool m_clearOnOutput = false;
    bool m_interrupted = false;
    bool m_restart = false;
    int m_selected = -1;
    Action m_pending = Action::None;
    Action m_afterSave = Action::None;
    std::function<void()> m_afterRuntime;
    QList<QPair<QString, QString>> m_runQueue, m_waitingForTrust;
    QHash<QString, QList<QPair<QString, int>>> m_displays;
};
