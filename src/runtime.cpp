#include "runtime.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <cerrno>
#include <csignal>
#include <sys/file.h>
#include <utility>

namespace {
constexpr int startDeadline = 25000;
constexpr int stopDeadline = 4000;
constexpr int cancelDeadline = 1500;
constexpr qsizetype logLimit = 65536;

QString digest(const QString &path)
{
    return QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString localDataPath(const QString &relative)
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(relative);
}

bool hasFile(const QString &directory, const QString &name)
{
    return QFileInfo(QDir(directory).filePath(name)).isFile();
}

QString canonicalLocation(const QString &path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    if (!canonical.isEmpty())
        return canonical;
    // Resolve existing ancestors too, so a not-yet-created venv gets the same lock as its real path.
    return info.absoluteFilePath() == info.absolutePath()
        ? info.absoluteFilePath() : QDir(canonicalLocation(info.absolutePath())).filePath(info.fileName());
}

void killGroup(qint64 group, int signal)
{
    if (group > 1)
        ::kill(-static_cast<pid_t>(group), signal);
}

void signalProcess(QProcess &process, int signal)
{
    const qint64 pid = process.processId();
    if (pid > 1 && ::kill(-static_cast<pid_t>(pid), signal) == 0)
        return;
    if (signal == SIGKILL)
        process.kill();
    else
        process.terminate();
}
}

Runtime::Runtime(QObject *parent) : QObject(parent)
{
    for (QProcess *process : {&m_uv, &m_bridge}) {
        process->setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession
                                          | QProcess::UnixProcessFlag::CloseFileDescriptors);
    }
    m_uv.setProcessChannelMode(QProcess::MergedChannels);
    m_uv.setStandardInputFile(QProcess::nullDevice());
    m_uvDeadline.setSingleShot(true);
    m_bridgeDeadline.setSingleShot(true);

    connect(&m_uv, &QProcess::readyReadStandardOutput, this, [this] {
        appendLog(m_logDecoder(m_uv.readAllStandardOutput()));
        emit changed();
    });
    connect(&m_uv, &QProcess::started, this, [this] {
        m_uvGroup = m_uv.processId();
        if (m_cancelled)
            signalProcess(m_uv, SIGTERM);
    });
    connect(&m_uv, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        finishEnvironment(exitCode, status);
    });
    connect(&m_uv, &QProcess::errorOccurred, this, [this](QProcess::ProcessError processError) {
        if (processError == QProcess::FailedToStart)
            finishEnvironment(-1, QProcess::CrashExit, tr("Could not start uv: %1").arg(m_uv.errorString()));
    });
    connect(&m_uvDeadline, &QTimer::timeout, this, [this] { signalProcess(m_uv, SIGKILL); });

    connect(&m_bridge, &QProcess::readyReadStandardOutput, this, &Runtime::readBridge);
    connect(&m_bridge, &QProcess::readyReadStandardError, this, [this] {
        appendLog(m_logDecoder(m_bridge.readAllStandardError()));
        emit changed();
    });
    connect(&m_bridge, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus) {
        finishBridge(exitCode);
    });
    connect(&m_bridge, &QProcess::errorOccurred, this, [this](QProcess::ProcessError processError) {
        if (processError == QProcess::FailedToStart)
            finishBridge(-1, tr("Could not start uv: %1").arg(m_bridge.errorString()));
        else if (processError == QProcess::WriteError && ready())
            failBridge(tr("Could not send a command to the Python kernel."));
    });
    connect(&m_bridgeDeadline, &QTimer::timeout, this, [this] {
        if (m_state == KernelState::Starting) {
            failBridge(tr("The Python kernel did not start in time. See the environment log."));
        } else if (m_state == KernelState::Stopping) {
            // A bridge stuck in startup or shutdown may never get to its own cleanup.
            readBridge();
            killGroup(m_kernelGroup, SIGKILL);
            signalProcess(m_bridge, SIGKILL);
        }
    });
}

Runtime::~Runtime()
{
    // Normal window closure calls stop/cancel and leaves the event loop alive until completion.
    // This also covers destruction when the event loop can no longer deliver those signals.
    m_uv.disconnect(this);
    m_bridge.disconnect(this);
    killGroup(m_kernelGroup, SIGKILL);
    if (m_bridge.state() != QProcess::NotRunning)
        signalProcess(m_bridge, SIGKILL);
    if (m_uv.state() != QProcess::NotRunning)
        signalProcess(m_uv, SIGKILL);
}

void Runtime::setNotebookDirectory(const QString &path)
{
    Q_ASSERT(!kernelActive() && !environmentBusy());
    m_notebookDirectory.clear();
    m_projectDirectory.clear();
    m_environmentPath.clear();
    m_log.clear();
    m_managed = false;

    if (!path.isEmpty()) {
        m_notebookDirectory = canonicalLocation(path);
        QDir directory(m_notebookDirectory);
        do {
            if (hasFile(directory.absolutePath(), QStringLiteral("pyproject.toml"))
                && hasFile(directory.absolutePath(), QStringLiteral("uv.lock"))) {
                m_projectDirectory = directory.absolutePath();
                break;
            }
        } while (directory.cdUp());

        m_managed = m_projectDirectory.isEmpty();
        if (m_managed)
            m_projectDirectory = localDataPath(QStringLiteral("environments/") + digest(m_notebookDirectory));
        const QString override = m_managed ? QString{} : qEnvironmentVariable("UV_PROJECT_ENVIRONMENT");
        m_environmentPath = QDir::cleanPath(QDir(m_projectDirectory).absoluteFilePath(
            override.isEmpty() ? QStringLiteral(".venv") : override));
    }
    emit changed();
}

QString Runtime::environmentPath() const { return m_environmentPath; }
bool Runtime::managedEnvironment() const { return m_managed; }
bool Runtime::environmentBusy() const { return m_environmentBusy; }
QString Runtime::environmentLog() const { return m_log; }
bool Runtime::kernelActive() const { return m_state != KernelState::Stopped; }
bool Runtime::ready() const { return m_state == KernelState::Ready; }

bool Runtime::hasProject() const
{
    return hasFile(m_projectDirectory, QStringLiteral("pyproject.toml"))
        && (m_managed || hasFile(m_projectDirectory, QStringLiteral("uv.lock")));
}

QString Runtime::uvExecutable()
{
    const QString executable = QStandardPaths::findExecutable(QStringLiteral("uv"));
    if (executable.isEmpty())
        emit error(tr("uv was not found. Install uv to manage the notebook environment."));
    return executable;
}

QProcessEnvironment Runtime::uvEnvironment() const
{
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("UV_PROJECT_ENVIRONMENT"), m_environmentPath);
    environment.remove(QStringLiteral("UV_PROJECT"));
    environment.remove(QStringLiteral("UV_WORKING_DIR"));
    environment.remove(QStringLiteral("UV_NO_PROJECT"));
    environment.remove(QStringLiteral("VIRTUAL_ENV"));
    environment.remove(QStringLiteral("CONDA_PREFIX"));
    return environment;
}

bool Runtime::lockEnvironment(bool exclusive)
{
    const QString directory = localDataPath(QStringLiteral("locks"));
    if (!QDir().mkpath(directory)) {
        emit error(tr("Could not create the environment lock directory: %1").arg(directory));
        return false;
    }
    QStringList keys{canonicalLocation(m_projectDirectory), canonicalLocation(m_environmentPath)};
    keys.removeDuplicates();
    std::vector<std::unique_ptr<QFile>> locks;
    QString failure;
    for (const QString &key : keys) {
        auto lock = std::make_unique<QFile>(QDir(directory).filePath(digest(key)));
        if (!lock->open(QIODevice::ReadWrite)) {
            failure = tr("Could not open the environment lock: %1").arg(lock->errorString());
            break;
        }
        if (flock(lock->handle(), (exclusive ? LOCK_EX : LOCK_SH) | LOCK_NB) != 0) {
            failure = (errno == EWOULDBLOCK || errno == EAGAIN)
                ? tr("This environment is already in use by another notebook window.")
                : tr("Could not lock the notebook environment.");
            break;
        }
        locks.push_back(std::move(lock));
    }
    if (!failure.isEmpty()) {
        locks.clear();
        emit error(failure);
        return false;
    }
    m_locks = std::move(locks);
    return true;
}

void Runtime::appendLog(const QString &text)
{
    m_log.append(text);
    if (m_log.size() > logLimit)
        m_log.remove(0, m_log.size() - logLimit);
}

void Runtime::prepareEnvironment()
{
    beginEnvironment({{QStringLiteral("add"), QStringLiteral("--dev"),
                       QStringLiteral("ipykernel"), QStringLiteral("jupyter-client")}}, true);
}

void Runtime::syncEnvironment()
{
    beginEnvironment({{QStringLiteral("sync")}});
}

void Runtime::addDependency(const QString &requirement)
{
    if (!requirement.trimmed().isEmpty())
        beginEnvironment({{QStringLiteral("add"), QStringLiteral("--"), requirement.trimmed()}});
}

void Runtime::removeDependency(const QString &name)
{
    if (!name.trimmed().isEmpty())
        beginEnvironment({{QStringLiteral("remove"), QStringLiteral("--"), name.trimmed()}});
}

void Runtime::selectPython(const QString &version)
{
    if (!version.trimmed().isEmpty()) {
        beginEnvironment({{QStringLiteral("python"), QStringLiteral("pin"), QStringLiteral("--"), version.trimmed()},
                          {QStringLiteral("sync")}});
    }
}

void Runtime::beginEnvironment(std::vector<QStringList> commands, bool prepare)
{
    if (kernelActive()) {
        emit error(tr("Stop the kernel before changing its environment."));
        return;
    }
    if (environmentBusy())
        return;
    if (m_notebookDirectory.isEmpty()) {
        emit error(tr("Open a notebook first."));
        return;
    }
    const bool mayInitialize = prepare && m_managed;
    if (!hasProject() && !mayInitialize) {
        emit error(tr("Prepare the notebook environment before using this action."));
        return;
    }
    const QString uv = uvExecutable();
    if (uv.isEmpty() || !lockEnvironment(true))
        return;
    if (mayInitialize && !hasProject()) {
        if (!QDir().mkpath(m_projectDirectory)) {
            m_locks.clear();
            emit error(tr("Could not create the notebook environment directory: %1").arg(m_projectDirectory));
            return;
        }
        commands.insert(commands.begin(), QStringList{QStringLiteral("init"), QStringLiteral("--bare"),
                                                      QStringLiteral("--no-workspace"), QStringLiteral("--vcs"),
                                                      QStringLiteral("none"), QStringLiteral("--name"),
                                                      QStringLiteral("nbinspect-notebook"), m_projectDirectory});
    }
    m_uvProgram = uv;
    m_environmentCommands = std::move(commands);
    m_environmentStep = 0;
    auto environment = uvEnvironment();
    environment.remove(QStringLiteral("UV_NO_SYNC"));
    // The local pin is the Python selection for the subsequent sync.
    if (m_environmentCommands.front().front() == QStringLiteral("python"))
        environment.remove(QStringLiteral("UV_PYTHON"));
    m_uv.setProcessEnvironment(environment);
    m_uv.setWorkingDirectory(m_projectDirectory);
    m_log.clear();
    m_cancelled = false;
    m_environmentBusy = true;
    m_job = std::make_unique<QEventLoopLocker>();
    nextEnvironmentCommand();
}

void Runtime::nextEnvironmentCommand()
{
    const auto &command = m_environmentCommands[m_environmentStep++];
    QStringList arguments{QStringLiteral("--color"), QStringLiteral("never"), QStringLiteral("--no-progress")};
    if (command.front() != QStringLiteral("init")) {
        arguments << QStringLiteral("--project") << m_projectDirectory;
    }
    arguments.append(command);
    if (!m_log.isEmpty() && !m_log.endsWith(QLatin1Char('\n')))
        m_log += QLatin1Char('\n');
    appendLog(QStringLiteral("$ uv ") + (command.front() == QStringLiteral("python")
        ? QStringLiteral("python pin") : command.front()) + QLatin1Char('\n'));
    m_logDecoder.resetState();
    m_uv.start(m_uvProgram, arguments);
    emit changed();
}

void Runtime::cancelEnvironment()
{
    if (!environmentBusy() || m_cancelled)
        return;
    m_cancelled = true;
    if (m_uv.state() == QProcess::Running)
        signalProcess(m_uv, SIGTERM);
    m_uvDeadline.start(cancelDeadline);
}

void Runtime::finishEnvironment(int exitCode, QProcess::ExitStatus status, const QString &failure)
{
    appendLog(m_logDecoder(m_uv.readAllStandardOutput()));
    if (m_cancelled)
        killGroup(m_uvGroup, SIGKILL);
    m_uvGroup = 0;
    if (!m_cancelled && failure.isEmpty() && status == QProcess::NormalExit && exitCode == 0
        && m_environmentStep < m_environmentCommands.size()) {
        nextEnvironmentCommand();
        return;
    }
    m_uvDeadline.stop();
    QString report = failure;
    if (m_cancelled) {
        report.clear();
        appendLog(QLatin1Char('\n') + tr("Environment operation canceled.") + QLatin1Char('\n'));
    } else if (report.isEmpty() && (exitCode != 0 || status == QProcess::CrashExit)) {
        report = tr("uv failed (exit code %1). See the environment log.").arg(exitCode);
    }
    if (!report.isEmpty())
        appendLog(QLatin1Char('\n') + report + QLatin1Char('\n'));
    m_environmentBusy = false;
    m_environmentCommands.clear();
    m_locks.clear();
    const auto locker = std::move(m_job);
    emit environmentFinished(m_cancelled ? tr("Environment operation canceled.")
                                        : report.isEmpty() ? tr("Environment updated.") : report);
    emit changed();
}

void Runtime::start()
{
    if (kernelActive() || environmentBusy())
        return;
    if (m_notebookDirectory.isEmpty()) {
        emit error(tr("Open a notebook first."));
        return;
    }
    const QString uv = uvExecutable();
    if (uv.isEmpty() || !lockEnvironment(false))
        return;
    const auto python = QDir(m_environmentPath).filePath(QStringLiteral("bin/python"));
    const QFileInfo interpreter(python);
    if (!hasFile(m_projectDirectory, QStringLiteral("pyproject.toml"))
        || !hasFile(m_projectDirectory, QStringLiteral("uv.lock"))
        || !hasFile(m_environmentPath, QStringLiteral("pyvenv.cfg"))
        || !interpreter.isFile() || !interpreter.isExecutable()) {
        m_locks.clear();
        emit error(tr("No Python environment is ready. Prepare or sync the notebook environment first."));
        return;
    }
    auto temporary = std::make_unique<QTemporaryDir>();
    const auto bridge = temporary->isValid() ? temporary->filePath(QStringLiteral("kernel_bridge.py")) : QString{};
    if (bridge.isEmpty() || !QFile::copy(QStringLiteral(":/kernel_bridge.py"), bridge)) {
        m_locks.clear();
        emit error(tr("Could not extract the Python kernel bridge."));
        return;
    }

    auto environment = uvEnvironment();
    environment.remove(QStringLiteral("UV_ISOLATED"));
    environment.remove(QStringLiteral("UV_CONFIG_FILE"));
    m_bridge.setProcessEnvironment(environment);
    m_bridge.setWorkingDirectory(m_projectDirectory);
    m_bridgeDirectory = std::move(temporary);
    m_bridgeBuffer.clear();
    m_logDecoder.resetState();
    m_log.clear();
    m_reportedBridgeError = false;
    m_state = KernelState::Starting;
    m_job = std::make_unique<QEventLoopLocker>();
    appendLog(QStringLiteral("$ uv run --no-sync\n"));
    m_bridgeDeadline.start(startDeadline);
    // Use this venv's executable explicitly; uv must not search for a system Python.
    m_bridge.start(uv, {QStringLiteral("--color"), QStringLiteral("never"), QStringLiteral("--no-progress"),
                       QStringLiteral("--offline"), QStringLiteral("--no-config"),
                       QStringLiteral("--project"), m_projectDirectory, QStringLiteral("run"),
                       QStringLiteral("--no-sync"), QStringLiteral("--no-python-downloads"),
                       QStringLiteral("--no-env-file"), QStringLiteral("--python"), python,
                       QStringLiteral("--"), python, QStringLiteral("-I"), QStringLiteral("-S"),
                       QStringLiteral("-B"), QStringLiteral("-u"), bridge, m_notebookDirectory});
    emit changed();
}

void Runtime::execute(const QString &code)
{
    if (ready())
        sendCommand({{QStringLiteral("type"), QStringLiteral("execute")}, {QStringLiteral("code"), code}});
}

void Runtime::interrupt()
{
    if (ready())
        sendCommand({{QStringLiteral("type"), QStringLiteral("interrupt")}});
}

void Runtime::submitInput(const QString &value)
{
    if (ready())
        sendCommand({{QStringLiteral("type"), QStringLiteral("input")}, {QStringLiteral("value"), value}});
}

void Runtime::cancelInput()
{
    if (ready())
        sendCommand({{QStringLiteral("type"), QStringLiteral("cancel_input")}});
}

void Runtime::stop()
{
    if (!kernelActive() || m_state == KernelState::Stopping)
        return;
    m_state = KernelState::Stopping;
    // EOF is a stop request even while the kernel is still starting.
    m_bridge.closeWriteChannel();
    m_bridgeDeadline.start(stopDeadline);
    emit changed();
}

void Runtime::sendCommand(const QJsonObject &command)
{
    QByteArray frame = QJsonDocument(command).toJson(QJsonDocument::Compact);
    frame += '\n';
    if (m_bridge.write(frame) != frame.size())
        failBridge(tr("Could not send a command to the Python kernel."));
}

void Runtime::readBridge()
{
    m_bridgeBuffer += m_bridge.readAllStandardOutput();
    qsizetype offset = 0;
    qsizetype end;
    while ((end = m_bridgeBuffer.indexOf('\n', offset)) >= 0) {
        const auto line = QByteArray::fromRawData(m_bridgeBuffer.constData() + offset, end - offset);
        const QJsonDocument frame = QJsonDocument::fromJson(line);
        offset = end + 1;
        if (frame.isObject()) {
            handleBridge(frame.object());
        } else if (m_state != KernelState::Stopping) {
            failBridge(tr("The Python kernel bridge sent invalid data. See the environment log."));
        }
    }
    m_bridgeBuffer.remove(0, offset);
}

void Runtime::handleBridge(const QJsonObject &object)
{
    const auto type = object.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("kernel_process")) {
        m_kernelGroup = object.value(QStringLiteral("group")).toInteger();
    } else if (type == QStringLiteral("ready") && m_state == KernelState::Starting
               && m_bridge.state() != QProcess::NotRunning) {
        m_bridgeDeadline.stop();
        m_state = KernelState::Ready;
        emit changed();
        if (ready())
            emit started();
    } else if (type == QStringLiteral("bridge_error") && m_state != KernelState::Stopping) {
        const auto kind = object.value(QStringLiteral("kind")).toString();
        if (kind == QStringLiteral("dependencies"))
            failBridge(tr("The kernel packages are unavailable. Prepare the notebook environment first."));
        else if (kind == QStringLiteral("kernel_died"))
            failBridge(tr("The Python kernel exited unexpectedly. See the environment log."));
        else
            failBridge(tr("The Python kernel bridge failed. See the environment log."));
    } else if (ready()) {
        emit message(object);
    }
}

void Runtime::failBridge(const QString &failure)
{
    m_reportedBridgeError = true;
    appendLog(QLatin1Char('\n') + failure + QLatin1Char('\n'));
    stop();
    emit error(failure);
}

void Runtime::finishBridge(int exitCode, const QString &failure)
{
    appendLog(m_logDecoder(m_bridge.readAllStandardError()));
    readBridge();
    m_bridgeDeadline.stop();
    killGroup(m_kernelGroup, SIGKILL);
    m_kernelGroup = 0;
    QString report = failure;
    if (m_state != KernelState::Stopping && report.isEmpty() && !m_reportedBridgeError)
        report = tr("The Python kernel bridge exited (exit code %1). See the environment log.").arg(exitCode);
    if (!report.isEmpty())
        appendLog(QLatin1Char('\n') + report + QLatin1Char('\n'));
    m_state = KernelState::Stopped;
    m_bridgeBuffer.clear();
    m_bridgeDirectory.reset();
    m_locks.clear();
    const auto locker = std::move(m_job);
    emit changed();
    if (!report.isEmpty())
        emit error(report);
    emit stopped();
}
