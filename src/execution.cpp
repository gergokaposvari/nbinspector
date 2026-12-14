#include "backend.h"

#include <QJsonObject>

namespace {
constexpr qsizetype streamChunkLimit = 64 * 1024;
}

bool Backend::hasEnvironment() {
    if (!m_path.isEmpty())
        return true;
    setStatus(tr("Save the notebook before using a Python environment."));
    return false;
}

void Backend::prepareEnvironment() {
    if (!hasEnvironment() || environmentBusy())
        return;
    QJsonArray cells;
    if (m_python && m_runtime.managedEnvironment() && !m_runtime.kernelActive()) {
        for (int i = 0; i < cellTotal(); ++i) {
            const auto &cell = m_notebook.at(i);
            if (cell.json.value("cell_type") == QStringLiteral("code") && !cell.source.isEmpty())
                cells.append(QJsonObject{{"cell", i + 1}, {"source", cell.source}});
        }
    }
    m_runtime.prepareEnvironment(std::move(cells));
}
void Backend::syncEnvironment() { if (hasEnvironment()) m_runtime.syncEnvironment(); }
void Backend::addDependency(const QString &name) { if (hasEnvironment()) m_runtime.addDependency(name); }
void Backend::removeDependency(const QString &name) { if (hasEnvironment()) m_runtime.removeDependency(name); }
void Backend::selectPython(const QString &version) { if (hasEnvironment()) m_runtime.selectPython(version); }

void Backend::runCell(const QString &key, bool advance) {
    const int row = m_notebook.row(key);
    if (row < 0 || running())
        return;
    const auto &cell = m_notebook.at(row);
    const bool isCode = cell.json.value("cell_type") == QStringLiteral("code");
    if (advance)
        setSelected(row + 1);
    if (isCode)
        requestRuns({{key, cell.source}});
}

void Backend::runAll() {
    if (running())
        return;
    QList<QPair<QString, QString>> queue;
    for (int i = 0; i < cellTotal(); ++i) {
        const auto &cell = m_notebook.at(i);
        if (cell.json.value("cell_type") == QStringLiteral("code"))
            queue.append({cell.key, cell.source});
    }
    requestRuns(std::move(queue));
}

void Backend::requestRuns(QList<QPair<QString, QString>> queue) {
    if (queue.isEmpty() || m_afterRuntime)
        return;
    if (!m_python) {
        setStatus(tr("This notebook uses a non-Python kernel. Editing is available; execution is not."));
        return;
    }
    if (!hasEnvironment())
        return;
    if (environmentBusy()) {
        setStatus(tr("Wait for the environment operation to finish."));
        return;
    }
    m_waitingForTrust = std::move(queue);
    if (!trusted())
        emit trustRequested();
    else
        allowExecution();
}

void Backend::allowExecution() {
    if (m_waitingForTrust.isEmpty())
        return;
    m_trusted = true;
    m_interrupted = false;
    m_runQueue = std::exchange(m_waitingForTrust, {});
    emit executionChanged();
    if (m_runtime.ready()) {
        runNext();
    } else if (!m_runtime.kernelActive()) {
        setStatus(tr("Starting Python kernel…"));
        m_runtime.start();
        if (!m_runtime.kernelActive()) {
            m_runQueue.clear();
            emit executionChanged();
        }
    }
}

void Backend::cancelExecution() { m_waitingForTrust.clear(); }

void Backend::runNext() {
    if (m_runQueue.isEmpty() || !m_runtime.ready() || !m_active.isEmpty())
        return;
    const auto [key, code] = m_runQueue.takeFirst();
    m_active = key;
    m_clearOnOutput = false;
    forgetDisplays(key);
    m_notebook.setOutputs(key, {}, -1);
    setStatus(tr("Running cell %1…").arg(m_notebook.row(key) + 1));
    m_runtime.execute(code);
}

void Backend::interrupt() {
    if (!running())
        return;
    m_runQueue.clear();
    m_interrupted = true;
    if (m_active.isEmpty()) {
        stopKernel();
    } else {
        setStatus(tr("Interrupting Python kernel…"));
        m_runtime.interrupt();
    }
}

void Backend::restart() {
    if (!trusted() || !hasEnvironment())
        return;
    if (m_runtime.kernelActive()) {
        const bool wasRunning = running();
        m_runQueue.clear();
        m_active.clear();
        if (wasRunning)
            emit executionChanged();
        m_restart = true;
        setStatus(tr("Restarting Python kernel…"));
        m_runtime.stop();
    } else if (!environmentBusy()) {
        setStatus(tr("Starting Python kernel…"));
        m_runtime.start();
    }
}

void Backend::stopKernel() {
    const bool wasRunning = running();
    m_restart = false;
    m_runQueue.clear();
    m_active.clear();
    if (wasRunning)
        emit executionChanged();
    if (m_runtime.kernelActive()) {
        setStatus(tr("Stopping Python kernel…"));
        m_runtime.stop();
    }
}

void Backend::cancelInput() { interrupt(); m_runtime.cancelInput(); }

void Backend::forgetDisplays(const QString &key) {
    for (auto it = m_displays.begin(); it != m_displays.end();) {
        it.value().removeIf([&](const auto &entry) { return entry.first == key; });
        if (it.value().isEmpty())
            it = m_displays.erase(it);
        else
            ++it;
    }
}

void Backend::kernelMessage(const QJsonObject &message) {
    if (m_active.isEmpty())
        return;
    const auto type = message.value("type").toString();
    const auto content = message.value("content").toObject();
    const auto displayId = content.value("transient").toObject().value("display_id").toString();
    if (type == "done") {
        const auto count = content.value("execution_count");
        if (count.isDouble())
            m_notebook.setOutputs(m_active, m_notebook.outputs(m_active), count.toInt());
        m_active.clear();
        const bool ok = content.value("status") == QStringLiteral("ok");
        if (!ok || m_interrupted)
            m_runQueue.clear();
        if (!m_runQueue.isEmpty()) {
            runNext();
        } else {
            setStatus(m_interrupted ? tr("Execution interrupted.") : ok ? tr("Cell execution finished.")
                                                                       : tr("Execution stopped on an error."));
            emit executionChanged();
        }
    } else if (type == "input_request") {
        emit inputRequested(content.value("prompt").toString(), content.value("password").toBool());
    } else if (type == "execute_input") {
        const auto count = content.value("execution_count");
        if (count.isDouble())
            m_notebook.setOutputs(m_active, m_notebook.outputs(m_active), count.toInt());
    } else if (type == "clear_output") {
        m_clearOnOutput = content.value("wait").toBool();
        if (!m_clearOnOutput) {
            forgetDisplays(m_active);
            m_notebook.setOutputs(m_active, {});
        }
    } else if (type == "update_display_data") {
        if (m_clearOnOutput) {
            m_clearOnOutput = false;
            forgetDisplays(m_active);
            m_notebook.setOutputs(m_active, {});
        }
        const auto entries = m_displays.value(displayId);
        for (const auto &[key, index] : entries) {
            auto outputs = m_notebook.outputs(key);
            if (index >= outputs.size())
                continue;
            auto output = outputs.at(index).toObject();
            output.insert("data", content.value("data"));
            output.insert("metadata", content.value("metadata"));
            outputs.replace(index, output);
            m_notebook.setOutputs(key, outputs);
        }
    } else if (type == "stream" || type == "display_data" || type == "execute_result" || type == "error") {
        if (m_clearOnOutput) {
            m_clearOnOutput = false;
            forgetDisplays(m_active);
            m_notebook.setOutputs(m_active, {});
        }
        auto outputs = m_notebook.outputs(m_active);
        if (type == "stream" && !outputs.isEmpty()) {
            auto last = outputs.last().toObject();
            if (last.value("output_type") == QStringLiteral("stream") && last.value("name") == content.value("name")) {
                auto text = last.value("text").toString();
                const auto added = content.value("text").toString();
                if (text.size() + added.size() <= streamChunkLimit) {
                    text += added;
                    last.insert("text", text);
                    outputs.replace(outputs.size() - 1, last);
                    m_notebook.setOutputs(m_active, outputs);
                    return;
                }
            }
        }
        QJsonObject output{{"output_type", type}};
        if (type == "stream") {
            output.insert("name", content.value("name"));
            output.insert("text", content.value("text"));
        } else if (type == "error") {
            output.insert("ename", content.value("ename"));
            output.insert("evalue", content.value("evalue"));
            output.insert("traceback", content.value("traceback"));
        } else {
            output.insert("data", content.value("data"));
            output.insert("metadata", content.value("metadata"));
            if (type == "execute_result")
                output.insert("execution_count", content.value("execution_count"));
            if (!displayId.isEmpty())
                m_displays[displayId].append({m_active, outputs.size()});
        }
        outputs.append(output);
        m_notebook.setOutputs(m_active, outputs);
    }
}
