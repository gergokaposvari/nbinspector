#pragma once

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QStringConverter>
#include <QTimer>
#include <memory>
#include <vector>

class QEventLoopLocker;
class QFile;
class QTemporaryDir;

class Runtime final : public QObject
{
    Q_OBJECT

public:
    explicit Runtime(QObject *parent = nullptr);
    ~Runtime() override;

    void setNotebookDirectory(const QString &path);
    QString environmentPath() const;
    bool managedEnvironment() const;
    bool environmentBusy() const;
    QString environmentLog() const;
    bool kernelActive() const;
    bool ready() const;

    void start();
    void execute(const QString &code);
    void interrupt();
    void stop();
    void prepareEnvironment();
    void syncEnvironment();
    void addDependency(const QString &requirement);
    void removeDependency(const QString &name);
    void selectPython(const QString &version);
    void cancelEnvironment();
    void submitInput(const QString &value);
    void cancelInput();

signals:
    void changed();
    void started();
    void stopped();
    void environmentFinished(const QString &message);
    void error(const QString &message);
    void message(const QJsonObject &message);

private:
    enum class KernelState { Stopped, Starting, Ready, Stopping };

    bool hasProject() const;
    QString uvExecutable();
    QProcessEnvironment uvEnvironment() const;
    bool lockEnvironment(bool exclusive);
    void appendLog(const QString &text);
    void beginEnvironment(std::vector<QStringList> commands, bool prepare = false);
    void nextEnvironmentCommand();
    void finishEnvironment(int exitCode, QProcess::ExitStatus status, const QString &failure = {});
    void readBridge();
    void handleBridge(const QJsonObject &object);
    void sendCommand(const QJsonObject &command);
    void failBridge(const QString &failure);
    void finishBridge(int exitCode, const QString &failure = {});

    QString m_notebookDirectory;
    QString m_projectDirectory;
    QString m_environmentPath;
    QString m_log;
    bool m_managed = false;

    QProcess m_uv;
    QProcess m_bridge;
    QTimer m_uvDeadline;
    QTimer m_bridgeDeadline;
    QStringDecoder m_logDecoder{QStringDecoder::Utf8};
    std::vector<std::unique_ptr<QFile>> m_locks;
    std::unique_ptr<QEventLoopLocker> m_job;
    std::unique_ptr<QTemporaryDir> m_bridgeDirectory;
    std::vector<QStringList> m_environmentCommands;
    std::size_t m_environmentStep = 0;
    QString m_uvProgram;
    QByteArray m_bridgeBuffer;
    qint64 m_uvGroup = 0;
    qint64 m_kernelGroup = 0;
    bool m_environmentBusy = false;
    bool m_cancelled = false;
    bool m_reportedBridgeError = false;
    KernelState m_state = KernelState::Stopped;
};
