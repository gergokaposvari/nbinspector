#include "runtime.h"

#include <QCryptographicHash>
#include <QDir>
#include <QEventLoopLocker>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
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
    for (QProcess *process : {&m_environmentProcess, &m_bridge}) {
        process->setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession
                                          | QProcess::UnixProcessFlag::CloseFileDescriptors);
    }
    m_environmentDeadline.setSingleShot(true);
    m_bridgeDeadline.setSingleShot(true);

    const auto readEnvironmentLog = [this] {
        readEnvironmentOutput();
        emit changed();
    };
    connect(&m_environmentProcess, &QProcess::readyReadStandardOutput, this, readEnvironmentLog);
    connect(&m_environmentProcess, &QProcess::readyReadStandardError, this, readEnvironmentLog);
    connect(&m_environmentProcess, &QProcess::started, this, [this] {
        m_environmentGroup = m_environmentProcess.processId();
        if (m_cancelled) {
            signalProcess(m_environmentProcess, SIGTERM);
        } else if (m_environmentCommands[m_environmentStep - 1].kind == EnvironmentCommandKind::ScanImports) {
            m_environmentProcess.write(QJsonDocument(std::exchange(m_importCells, {})).toJson(QJsonDocument::Compact));
            m_environmentProcess.closeWriteChannel();
        }
    });
    connect(&m_environmentProcess, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus status) {
        finishEnvironment(exitCode, status);
    });
    connect(&m_environmentProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError processError) {
        if (processError == QProcess::FailedToStart) {
            const bool scanning = m_environmentCommands[m_environmentStep - 1].kind == EnvironmentCommandKind::ScanImports;
            finishEnvironment(-1, QProcess::CrashExit, scanning
                ? tr("Could not start Python to validate notebook imports: %1").arg(m_environmentProcess.errorString())
                : tr("Could not start uv: %1").arg(m_environmentProcess.errorString()));
        }
    });
    connect(&m_environmentDeadline, &QTimer::timeout, this, [this] { signalProcess(m_environmentProcess, SIGKILL); });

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
    m_environmentProcess.disconnect(this);
    m_bridge.disconnect(this);
    killGroup(m_kernelGroup, SIGKILL);
    if (m_bridge.state() != QProcess::NotRunning)
        signalProcess(m_bridge, SIGKILL);
    if (m_environmentProcess.state() != QProcess::NotRunning)
        signalProcess(m_environmentProcess, SIGKILL);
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

void Runtime::prepareEnvironment(QJsonArray pythonCells)
{
    std::vector<EnvironmentCommand> commands{
        {{QStringLiteral("add"), QStringLiteral("--dev"), QStringLiteral("ipykernel"), QStringLiteral("jupyter-client")}}
    };
    if (m_managed && !pythonCells.isEmpty())
        commands.push_back({{}, EnvironmentCommandKind::ScanImports});
    beginEnvironment(std::move(commands), true, std::move(pythonCells));
}

void Runtime::syncEnvironment()
{
    beginEnvironment({{{QStringLiteral("sync")}}});
}

void Runtime::addDependency(const QString &requirement)
{
    if (!requirement.trimmed().isEmpty())
        beginEnvironment({{{QStringLiteral("add"), QStringLiteral("--"), requirement.trimmed()}}});
}

void Runtime::removeDependency(const QString &name)
{
    if (!name.trimmed().isEmpty())
        beginEnvironment({{{QStringLiteral("remove"), QStringLiteral("--"), name.trimmed()}}});
}

void Runtime::selectPython(const QString &version)
{
    if (!version.trimmed().isEmpty()) {
        beginEnvironment({{{QStringLiteral("python"), QStringLiteral("pin"), QStringLiteral("--"), version.trimmed()}},
                          {{QStringLiteral("sync")}}});
    }
}

void Runtime::beginEnvironment(std::vector<EnvironmentCommand> commands, bool prepare, QJsonArray pythonCells)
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
        commands.insert(commands.begin(), EnvironmentCommand{{QStringLiteral("init"), QStringLiteral("--bare"),
                                                              QStringLiteral("--no-workspace"), QStringLiteral("--vcs"),
                                                              QStringLiteral("none"), QStringLiteral("--name"),
                                                              QStringLiteral("nbinspect-notebook"), m_projectDirectory}});
    }
    m_uvProgram = uv;
    m_environmentCommands = std::move(commands);
    m_environmentStep = 0;
    m_importCells = std::move(pythonCells);
    m_importWarnings = false;
    m_environmentProcess.setWorkingDirectory(m_projectDirectory);
    m_log.clear();
    m_cancelled = false;
    m_environmentBusy = true;
    m_job = std::make_unique<QEventLoopLocker>();
    nextEnvironmentCommand();
}

void Runtime::nextEnvironmentCommand()
{
    const auto &[command, kind] = m_environmentCommands[m_environmentStep++];
    const bool scanning = kind == EnvironmentCommandKind::ScanImports;
    const bool capturing = scanning || kind == EnvironmentCommandKind::ListDependencies;
    m_environmentProcess.setProcessChannelMode(capturing ? QProcess::SeparateChannels : QProcess::MergedChannels);
    m_environmentProcess.setStandardInputFile(scanning ? QString{} : QProcess::nullDevice());
    m_environmentOutput.clear();
    m_logDecoder.resetState();
    if (!m_log.isEmpty() && !m_log.endsWith(QLatin1Char('\n')))
        m_log += QLatin1Char('\n');

    auto environment = uvEnvironment();
    environment.remove(QStringLiteral("UV_NO_SYNC"));
    // The local pin is the Python selection for the subsequent sync.
    if (m_environmentCommands.front().arguments.value(0) == QStringLiteral("python"))
        environment.remove(QStringLiteral("UV_PYTHON"));
    if (kind == EnvironmentCommandKind::AddInferred)
        environment.remove(QStringLiteral("UV_DEV"));
    m_environmentProcess.setProcessEnvironment(environment);

    if (scanning) {
        QFile scanner(QStringLiteral(":/import_scanner.py"));
        if (!scanner.open(QIODevice::ReadOnly)) {
            finishEnvironment(-1, QProcess::CrashExit, tr("Could not read the bundled Python import scanner."));
            return;
        }
        appendLog(tr("Validating Python imports without running notebook code.") + QLatin1Char('\n'));
        m_environmentProcess.start(QDir(m_environmentPath).filePath(QStringLiteral("bin/python")),
            {QStringLiteral("-I"), QStringLiteral("-S"), QStringLiteral("-B"), QStringLiteral("-c"),
             QString::fromUtf8(scanner.readAll()), m_notebookDirectory});
    } else {
        const auto &action = command.front();
        QStringList arguments{QStringLiteral("--color"), QStringLiteral("never"), QStringLiteral("--no-progress")};
        if (action != QStringLiteral("init"))
            arguments << QStringLiteral("--project") << m_projectDirectory;
        arguments.append(command);
        appendLog(QStringLiteral("$ uv ") + (action == QStringLiteral("python")
            ? QStringLiteral("python pin") : action) + QLatin1Char('\n'));
        m_environmentProcess.start(m_uvProgram, arguments);
    }
    emit changed();
}

void Runtime::readEnvironmentOutput()
{
    const auto kind = m_environmentCommands[m_environmentStep - 1].kind;
    auto output = m_environmentProcess.readAllStandardOutput();
    if (kind == EnvironmentCommandKind::ScanImports || kind == EnvironmentCommandKind::ListDependencies) {
        if (m_environmentOutput.isEmpty())
            m_environmentOutput = std::move(output);
        else
            m_environmentOutput.append(output);
        output = m_environmentProcess.readAllStandardError();
    }
    appendLog(m_logDecoder(output));
}

QString Runtime::validateImports()
{
    const auto result = QJsonDocument::fromJson(m_environmentOutput).object();
    const auto packages = result.value(QStringLiteral("packages"));
    const auto issues = result.value(QStringLiteral("issues"));
    if (!packages.isArray() || !issues.isArray())
        return tr("Python import validation returned unreadable results. See the environment log.");

    const auto diagnostics = issues.toArray();
    m_importWarnings = !diagnostics.isEmpty();
    for (const auto &value : diagnostics) {
        const auto issue = value.toObject();
        const auto kind = issue.value(QStringLiteral("kind")).toString();
        const int cell = issue.value(QStringLiteral("cell")).toInt();
        const auto name = issue.value(QStringLiteral("name")).toString();
        QString message;
        if (kind == QStringLiteral("unknown"))
            message = tr("Cell %1: No known distribution for import %2. Add its package manually if needed.").arg(cell).arg(name);
        else if (kind == QStringLiteral("guarded"))
            message = tr("Cell %1: Conditional import %2 was not inferred.").arg(cell).arg(name);
        else if (kind == QStringLiteral("dynamic"))
            message = tr("Cell %1: Dynamic imports were not inferred.").arg(cell);
        else if (kind == QStringLiteral("cell_magic"))
            message = tr("Cell %1: Skipped an unsupported IPython cell magic.").arg(cell);
        else if (kind == QStringLiteral("line_magic"))
            message = tr("Cell %1: Skipped IPython magic, shell, or help lines.").arg(cell);
        else if (kind == QStringLiteral("syntax"))
            message = tr("Cell %1: Skipped invalid Python (line %2).").arg(cell).arg(issue.value(QStringLiteral("line")).toInt());
        else
            return tr("Python import validation returned unreadable results. See the environment log.");
        appendLog(message + QLatin1Char('\n'));
    }
    const auto candidates = packages.toArray();
    for (const auto &package : candidates)
        m_inferredPackages.append(package.toString());
    if (!m_inferredPackages.isEmpty()) {
        // Use the frozen lock's root edges, not the installed package list, so
        // a transitive package can still be added as a direct requirement.
        m_environmentCommands.push_back({{QStringLiteral("tree"), QStringLiteral("--frozen"),
            QStringLiteral("--universal"), QStringLiteral("--depth"), QStringLiteral("1"), QStringLiteral("--no-dedupe")},
            EnvironmentCommandKind::ListDependencies});
    } else {
        appendLog(tr("No known Python dependencies to add.") + QLatin1Char('\n'));
    }
    return {};
}

QString Runtime::queueInferredDependencies()
{
    static const QRegularExpression projectLine(QStringLiteral("^[a-z0-9][a-z0-9-]*(?: v[^ ]+)?$"));
    static const QRegularExpression dependencyLine(QStringLiteral("^[├└]── ([a-z0-9][a-z0-9-]*)(?:[\\[ ].*)?$"));
    const auto tree = QString::fromUtf8(m_environmentOutput).trimmed();
    const auto lines = QStringView(tree).split(QLatin1Char('\n'));
    const auto failure = [] { return tr("Could not read the managed project's direct dependencies. See the environment log."); };
    if (!projectLine.matchView(lines.first()).hasMatch()) {
        appendLog(tree + QLatin1Char('\n'));
        return failure();
    }
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const auto line = lines.at(i);
        const auto direct = dependencyLine.matchView(line);
        if (!direct.hasMatch()) {
            appendLog(tree + QLatin1Char('\n'));
            return failure();
        }
        if (!line.contains(QStringLiteral(" (extra: ")))
            m_inferredPackages.removeAll(direct.captured(1));
    }
    if (m_inferredPackages.isEmpty()) {
        appendLog(tr("All known Python dependencies are already declared.") + QLatin1Char('\n'));
    } else {
        appendLog(tr("Adding inferred Python dependencies: %1").arg(m_inferredPackages.join(QStringLiteral(", ")))
                  + QLatin1Char('\n'));
        QStringList command{QStringLiteral("add"), QStringLiteral("--")};
        command.append(std::move(m_inferredPackages));
        m_environmentCommands.push_back({std::move(command), EnvironmentCommandKind::AddInferred});
    }
    return {};
}

void Runtime::cancelEnvironment()
{
    if (!environmentBusy() || m_cancelled)
        return;
    m_cancelled = true;
    if (m_environmentProcess.state() == QProcess::Running)
        signalProcess(m_environmentProcess, SIGTERM);
    m_environmentDeadline.start(cancelDeadline);
}

void Runtime::finishEnvironment(int exitCode, QProcess::ExitStatus status, QString report)
{
    readEnvironmentOutput();
    if (m_cancelled)
        killGroup(m_environmentGroup, SIGKILL);
    m_environmentGroup = 0;
    if (!m_cancelled && report.isEmpty()) {
        const auto kind = m_environmentCommands[m_environmentStep - 1].kind;
        if (status == QProcess::NormalExit && exitCode == 0) {
            if (kind == EnvironmentCommandKind::ScanImports)
                report = validateImports();
            else if (kind == EnvironmentCommandKind::ListDependencies)
                report = queueInferredDependencies();
            if (report.isEmpty() && m_environmentStep < m_environmentCommands.size()) {
                nextEnvironmentCommand();
                return;
            }
        } else if (kind == EnvironmentCommandKind::ScanImports) {
            report = tr("Python import validation failed (exit code %1). See the environment log.").arg(exitCode);
        } else if (kind == EnvironmentCommandKind::ListDependencies) {
            report = tr("uv could not list direct dependencies (exit code %1). See the environment log.").arg(exitCode);
        } else if (kind == EnvironmentCommandKind::AddInferred) {
            report = tr("uv could not add the inferred dependencies (exit code %1). See the environment log.").arg(exitCode);
        } else {
            report = tr("uv failed (exit code %1). See the environment log.").arg(exitCode);
        }
    }
    m_environmentDeadline.stop();
    const auto message = m_cancelled ? tr("Environment operation canceled.")
        : !report.isEmpty() ? report
        : m_importWarnings ? tr("Environment updated. Review import validation in the environment log.")
        : tr("Environment updated.");
    if (m_cancelled || !report.isEmpty() || m_importWarnings)
        appendLog(QLatin1Char('\n') + message + QLatin1Char('\n'));
    m_environmentBusy = false;
    m_environmentCommands.clear();
    m_importCells = {};
    m_environmentOutput.clear();
    m_inferredPackages.clear();
    m_locks.clear();
    const auto locker = std::move(m_job);
    emit environmentFinished(message);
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
