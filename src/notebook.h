#pragma once

#include <QAbstractListModel>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QUndoStack>

class Notebook final : public QAbstractListModel {
    Q_OBJECT
public:
    struct Cell {
        QString key;
        QJsonObject json;
        QString source;
    };
    struct Document {
        QJsonObject root;
        QList<Cell> cells;
        QByteArray fingerprint;
    };
    struct ReadResult {
        Document document;
        QString error;
    };
    struct WriteResult {
        QByteArray fingerprint;
        QString error;
    };
    enum Role { Key = Qt::UserRole + 1, Kind, Source, Label, Count, Revision, HasOutputs };
    explicit Notebook(QObject *parent = nullptr);
    static ReadResult read(const QString &path);
    static WriteResult write(const QString &path, const Document &document, const QByteArray &expected);
    static Document blank();
    void load(Document document);
    Document snapshot() const { return m_document; }
    void markSaved(const Document &document, const QByteArray &fingerprint);
    int rowCount(const QModelIndex &parent = {}) const override;
    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role) const override;
    const Cell &at(int row) const { return m_document.cells.at(row); }
    int row(const QString &key) const;
    bool dirty() const { return m_orderDirty || !m_changed.isEmpty(); }
    QString insert(int row, const QString &kind);
    void remove(const QString &key);
    void move(const QString &key, int offset);
    void setSource(const QString &key, const QString &source);
    void setKind(const QString &key, const QString &kind);
    QJsonArray outputs(const QString &key) const;
    void setOutputs(const QString &key, const QJsonArray &outputs, int count = -2);
    void clearOutputs(const QString &key);
    void undo() { m_undo.undo(); }
    void redo() { m_undo.redo(); }
    void closeUndoGroup() { ++m_editGroup; }

signals:
    void dirtyChanged();

private:
    void insertAt(int row, const Cell &cell);
    void removeAt(int row);
    void moveAt(int from, int to);
    void replaceSource(int row, const QString &source, const QJsonValue &serialized);
    void replaceCell(int row, const QJsonObject &json, const QList<int> &roles);
    void compare(const QString &key, const QJsonObject &json);
    void compareOrder();
    void rebuildRows();
    void notifyDirty(bool before);
    void outputsChanged(const QString &key);

    Document m_document;
    QHash<QString, int> m_rows;
    QHash<QString, int> m_revisions;
    QHash<QString, Cell> m_savedCells;
    QStringList m_savedOrder;
    QSet<QString> m_changed;
    QSet<QString> m_pendingOutputs;
    bool m_notifyOutputs = false;
    bool m_orderDirty = false;
    int m_editGroup = 0;
    QUndoStack m_undo;
};
