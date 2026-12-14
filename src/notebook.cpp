#include "notebook.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <QTimer>
#include <QUuid>
#include <chrono>
#include <functional>
#include <utility>

namespace {
QString key() { return QUuid::createUuid().toString(QUuid::Id128); }

QString sourceText(const QJsonValue &value) {
    if (value.isString())
        return value.toString();
    QString text;
    for (const auto line : value.toArray())
        text += line.toString();
    return text;
}

QJsonValue encodeSource(const QString &source, bool array) {
    if (!array)
        return source;
    QJsonArray lines;
    qsizetype start = 0;
    for (qsizetype end; (end = source.indexOf('\n', start)) != -1; start = end + 1)
        lines.append(source.mid(start, end - start + 1));
    if (start < source.size())
        lines.append(source.mid(start));
    return lines;
}

bool validKind(const QString &kind) { return kind == "code" || kind == "markdown" || kind == "raw"; }

class Change final : public QUndoCommand {
public:
    Change(std::function<void()> apply, std::function<void()> revert, QString cell = {}, int group = 0)
        : m_apply(std::move(apply)), m_revert(std::move(revert)), m_cell(std::move(cell)), m_group(group) {}
    void redo() override { m_apply(); }
    void undo() override { m_revert(); }
    int id() const override { return m_cell.isEmpty() ? -1 : 1; }
    bool mergeWith(const QUndoCommand *other) override {
        auto *next = static_cast<const Change *>(other);
        if (m_cell != next->m_cell || m_group != next->m_group || next->m_time - m_time > std::chrono::milliseconds(750))
            return false;
        m_apply = next->m_apply;
        m_time = next->m_time;
        return true;
    }
private:
    std::function<void()> m_apply, m_revert;
    QString m_cell;
    int m_group;
    std::chrono::steady_clock::time_point m_time = std::chrono::steady_clock::now();
};
}

Notebook::Notebook(QObject *parent) : QAbstractListModel(parent) { m_undo.setUndoLimit(256); }

Notebook::ReadResult Notebook::read(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {{}, file.errorString()};
    const auto bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return {{}, file.errorString()};
    QJsonParseError error;
    auto root = QJsonDocument::fromJson(bytes, &error).object();
    if (error.error != QJsonParseError::NoError)
        return {{}, tr("Invalid JSON at byte %1: %2").arg(error.offset).arg(error.errorString())};
    if (root.value("nbformat").toInt() != 4 || !root.value("cells").isArray()
        || !root.value("metadata").isObject() || !root.value("nbformat_minor").isDouble())
        return {{}, tr("Expected a Jupyter notebook in nbformat 4.")};
    auto array = root.take("cells").toArray();
    Document document{std::move(root), {}, QCryptographicHash::hash(bytes, QCryptographicHash::Sha256)};
    document.cells.reserve(array.size());
    for (const auto value : array) {
        const auto json = value.toObject();
        const auto source = json.value("source");
        if (!json.value("cell_type").isString() || (!source.isString() && !source.isArray()))
            return {{}, tr("Cell %1 has no valid type or source.").arg(document.cells.size() + 1)};
        if (source.isArray())
            for (const auto line : source.toArray())
                if (!line.isString())
                    return {{}, tr("Cell %1 has no valid type or source.").arg(document.cells.size() + 1)};
        document.cells.append({key(), json, sourceText(source)});
    }
    return {std::move(document), {}};
}

Notebook::WriteResult Notebook::write(const QString &path, const Document &document, const QByteArray &expected) {
    auto format = document.root;
    QJsonArray array;
    for (const auto &cell : document.cells)
        array.append(cell.json);
    format.insert("cells", array);
    const auto bytes = QJsonDocument(format).toJson();
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size())
        return {{}, file.errorString()};
    if (!expected.isEmpty()) {
        QFile previous(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!previous.open(QIODevice::ReadOnly) || !hash.addData(&previous) || hash.result() != expected)
            return {{}, tr("The notebook changed on disk. Use Save As to keep your edits.")};
    }
    if (!file.commit())
        return {{}, file.errorString()};
    return {QCryptographicHash::hash(bytes, QCryptographicHash::Sha256), {}};
}

Notebook::Document Notebook::blank() {
    return {{{"nbformat", 4}, {"nbformat_minor", 5}, {"metadata", QJsonObject{}}}, {}, {}};
}

void Notebook::load(Document document) {
    beginResetModel();
    m_undo.clear();
    m_revisions.clear();
    m_pendingOutputs.clear();
    m_document = std::move(document);
    rebuildRows();
    markSaved(m_document, m_document.fingerprint);
    endResetModel();
}

void Notebook::markSaved(const Document &document, const QByteArray &fingerprint) {
    const bool before = dirty();
    m_document.fingerprint = fingerprint;
    m_savedCells.clear();
    m_savedOrder.clear();
    m_changed.clear();
    for (const auto &cell : document.cells) {
        m_savedCells.insert(cell.key, cell);
        m_savedOrder.append(cell.key);
    }
    for (const auto &cell : std::as_const(m_document.cells))
        compare(cell.key, cell.json);
    compareOrder();
    closeUndoGroup();
    notifyDirty(before);
}

int Notebook::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_document.cells.size(); }

QHash<int, QByteArray> Notebook::roleNames() const {
    return {{Key, "cellKey"}, {Kind, "cellKind"}, {Source, "cellSource"}, {Label, "cellLabel"},
            {Count, "cellCount"}, {Revision, "cellRevision"}, {HasOutputs, "cellHasOutputs"}};
}

QVariant Notebook::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() >= rowCount())
        return {};
    const auto &cell = at(index.row());
    switch (role) {
    case Key: return cell.key;
    case Kind: return cell.json.value("cell_type").toString();
    case Source: return cell.source;
    case Label: {
        auto first = QStringView(cell.source).trimmed();
        const auto end = first.indexOf('\n');
        if (end >= 0)
            first = first.first(end);
        return first.first(qMin(qsizetype(240), first.size())).trimmed().toString();
    }
    case Count: return cell.json.value("execution_count").toInt(-1);
    case Revision: return m_revisions.value(cell.key);
    case HasOutputs: return !cell.json.value("outputs").toArray().isEmpty();
    default: return {};
    }
}

int Notebook::row(const QString &cellKey) const { return m_rows.value(cellKey, -1); }

void Notebook::rebuildRows() {
    m_rows.clear();
    for (int i = 0; i < rowCount(); ++i)
        m_rows.insert(at(i).key, i);
}

void Notebook::compareOrder() {
    m_orderDirty = m_savedOrder.size() != rowCount();
    for (int i = 0; !m_orderDirty && i < rowCount(); ++i)
        m_orderDirty = at(i).key != m_savedOrder[i];
}

void Notebook::compare(const QString &cellKey, const QJsonObject &json) {
    const auto saved = m_savedCells.constFind(cellKey);
    if (saved != m_savedCells.cend() && saved->json == json)
        m_changed.remove(cellKey);
    else
        m_changed.insert(cellKey);
}

void Notebook::notifyDirty(bool before) {
    if (before != dirty())
        emit dirtyChanged();
}

QString Notebook::insert(int position, const QString &kind) {
    if (!validKind(kind))
        return {};
    Cell cell{key(), {{"cell_type", kind}, {"metadata", QJsonObject{}}, {"source", QJsonArray{}}}, {}};
    if (m_document.root.value("nbformat_minor").toInt() >= 5)
        cell.json.insert("id", cell.key);
    if (kind == "code") {
        cell.json.insert("execution_count", QJsonValue::Null);
        cell.json.insert("outputs", QJsonArray{});
    }
    m_undo.push(new Change([this, position, cell] { insertAt(position, cell); },
                           [this, position] { removeAt(position); }));
    return cell.key;
}

void Notebook::insertAt(int position, const Cell &cell) {
    const bool wasDirty = dirty();
    beginInsertRows({}, position, position);
    m_document.cells.insert(position, cell);
    rebuildRows();
    compare(cell.key, cell.json);
    compareOrder();
    endInsertRows();
    notifyDirty(wasDirty);
}

void Notebook::remove(const QString &cellKey) {
    const int position = row(cellKey);
    if (position < 0)
        return;
    const Cell cell = at(position);
    m_undo.push(new Change([this, position] { removeAt(position); },
                           [this, position, cell] { insertAt(position, cell); }));
}

void Notebook::removeAt(int position) {
    const bool wasDirty = dirty();
    beginRemoveRows({}, position, position);
    const auto removed = m_document.cells.takeAt(position);
    m_changed.remove(removed.key);
    m_revisions.remove(removed.key);
    m_pendingOutputs.remove(removed.key);
    rebuildRows();
    compareOrder();
    endRemoveRows();
    notifyDirty(wasDirty);
}

void Notebook::move(const QString &cellKey, int offset) {
    const int from = row(cellKey);
    const int to = from + offset;
    if (from < 0 || to < 0 || to >= rowCount() || from == to)
        return;
    m_undo.push(new Change([this, from, to] { moveAt(from, to); },
                           [this, to, from] { moveAt(to, from); }));
}

void Notebook::moveAt(int from, int to) {
    const bool wasDirty = dirty();
    beginMoveRows({}, from, from, {}, from < to ? to + 1 : to);
    m_document.cells.move(from, to);
    rebuildRows();
    compareOrder();
    endMoveRows();
    notifyDirty(wasDirty);
}

void Notebook::setSource(const QString &cellKey, const QString &source) {
    const int position = row(cellKey);
    if (position < 0 || at(position).source == source)
        return;
    const auto previous = at(position).json.value("source");
    const auto saved = m_savedCells.constFind(cellKey);
    const auto encoded = saved != m_savedCells.cend() && saved->source == source
        ? saved->json.value("source") : encodeSource(source, previous.isArray());
    const auto previousText = at(position).source;
    m_undo.push(new Change([this, cellKey, source, encoded] { replaceSource(row(cellKey), source, encoded); },
                           [this, cellKey, previousText, previous] { replaceSource(row(cellKey), previousText, previous); },
                           cellKey, m_editGroup));
}

void Notebook::replaceSource(int position, const QString &source, const QJsonValue &serialized) {
    auto json = at(position).json;
    json.insert("source", serialized);
    m_document.cells[position].source = source;
    replaceCell(position, json, {Source, Label});
}

void Notebook::setKind(const QString &cellKey, const QString &kind) {
    const int position = row(cellKey);
    if (position < 0 || !validKind(kind))
        return;
    const auto previous = at(position).json;
    if (previous.value("cell_type").toString() == kind)
        return;
    auto next = previous;
    next.insert("cell_type", kind);
    if (kind == "code") {
        next.insert("execution_count", QJsonValue::Null);
        next.insert("outputs", QJsonArray{});
    } else {
        next.remove("execution_count");
        next.remove("outputs");
    }
    const auto applyKind = [this, cellKey](const QJsonObject &json) {
        replaceCell(row(cellKey), json, {Kind, Count, HasOutputs});
        outputsChanged(cellKey);
    };
    m_undo.push(new Change([applyKind, next] { applyKind(next); }, [applyKind, previous] { applyKind(previous); }));
}

void Notebook::replaceCell(int position, const QJsonObject &json, const QList<int> &roles) {
    const bool wasDirty = dirty();
    auto &cell = m_document.cells[position];
    cell.json = json;
    compare(cell.key, json);
    if (!roles.isEmpty())
        emit dataChanged(index(position), index(position), roles);
    notifyDirty(wasDirty);
}

QJsonArray Notebook::outputs(const QString &cellKey) const {
    const int position = row(cellKey);
    return position < 0 ? QJsonArray{} : at(position).json.value("outputs").toArray();
}

void Notebook::setOutputs(const QString &cellKey, const QJsonArray &outputs, int count) {
    const int position = row(cellKey);
    if (position < 0 || at(position).json.value("cell_type") != QStringLiteral("code"))
        return;
    auto next = at(position).json;
    next.insert("outputs", outputs);
    if (count != -2)
        next.insert("execution_count", count < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(count));
    if (next != at(position).json) {
        replaceCell(position, next, {});
        outputsChanged(cellKey);
    }
}

void Notebook::clearOutputs(const QString &cellKey) {
    const int position = row(cellKey);
    if (position < 0)
        return;
    const auto previous = at(position).json;
    if (previous.value("cell_type") != QStringLiteral("code"))
        return;
    auto next = previous;
    next.insert("execution_count", QJsonValue::Null);
    next.insert("outputs", QJsonArray{});
    if (next == previous)
        return;
    const auto applyOutputs = [this, cellKey](const QJsonObject &json) {
        auto current = at(row(cellKey)).json;
        current.insert("outputs", json.value("outputs"));
        current.insert("execution_count", json.value("execution_count"));
        replaceCell(row(cellKey), current, {});
        outputsChanged(cellKey);
    };
    m_undo.push(new Change([applyOutputs, next] { applyOutputs(next); }, [applyOutputs, previous] { applyOutputs(previous); }));
}

void Notebook::outputsChanged(const QString &cellKey) {
    ++m_revisions[cellKey];
    m_pendingOutputs.insert(cellKey);
    if (m_notifyOutputs)
        return;
    m_notifyOutputs = true;
    QTimer::singleShot(25, this, [this] {
        m_notifyOutputs = false;
        const auto pending = std::exchange(m_pendingOutputs, {});
        for (const auto &key : pending) {
            const int position = row(key);
            if (position >= 0)
                emit dataChanged(index(position), index(position), {Count, Revision, HasOutputs});
        }
    });
}
