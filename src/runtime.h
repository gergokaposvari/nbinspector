#pragma once

#include <QJsonArray>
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
    void prepareEnvironment(QJsonArray pythonCells);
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
    enum class EnvironmentCommandKind { Uv, ScanImports, ListDependencies, AddInferred };
    struct EnvironmentCommand {
        QStringList arguments;
        EnvironmentCommandKind kind = EnvironmentCommandKind::Uv;
    };

    bool hasProject() const;
    QString uvExecutable();
    QProcessEnvironment uvEnvironment() const;
    bool lockEnvironment(bool exclusive);
    void appendLog(const QString &text);
    void beginEnvironment(std::vector<EnvironmentCommand> commands, bool prepare = false, QJsonArray pythonCells = {});
    void nextEnvironmentCommand();
    void readEnvironmentOutput();
    QString validateImports();
    QString queueInferredDependencies();
    void finishEnvironment(int exitCode, QProcess::ExitStatus status, QString report = {});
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

    QProcess m_environmentProcess;
    QProcess m_bridge;
    QTimer m_environmentDeadline;
    QTimer m_bridgeDeadline;
    QStringDecoder m_logDecoder{QStringDecoder::Utf8};
    std::vector<std::unique_ptr<QFile>> m_locks;
    std::unique_ptr<QEventLoopLocker> m_job;
    std::unique_ptr<QTemporaryDir> m_bridgeDirectory;
    std::vector<EnvironmentCommand> m_environmentCommands;
    std::size_t m_environmentStep = 0;
    QString m_uvProgram;
    QJsonArray m_importCells;
    QByteArray m_environmentOutput;
    QStringList m_inferredPackages;
    QByteArray m_bridgeBuffer;
    qint64 m_environmentGroup = 0;
    qint64 m_kernelGroup = 0;
    bool m_environmentBusy = false;
    bool m_importWarnings = false;
    bool m_cancelled = false;
    bool m_reportedBridgeError = false;
    KernelState m_state = KernelState::Stopped;
};
