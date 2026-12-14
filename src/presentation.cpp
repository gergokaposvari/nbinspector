#include "presentation.h"

#include <QJsonObject>
#include <QQuickTextDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>

namespace {
constexpr qsizetype previewLimit = 32 * 1024;
constexpr qsizetype imageLimit = 24 * 1024 * 1024;
constexpr int outputLimit = 24;

QString lines(const QJsonValue &value, qsizetype limit = previewLimit * 2) {
    if (value.isString())
        return value.toString().left(limit);
    QString text;
    for (const auto line : value.toArray()) {
        text += line.toString().left(limit - text.size());
        if (text.size() >= limit)
            break;
    }
    return text;
}

QVariantMap preview(const QString &kind, const QString &text) { return {{"kind", kind}, {"text", text}}; }

QString staticTable(const QString &html) {
    static const QRegularExpression table("<table\\b[^>]*>([\\s\\S]*?)</table\\s*>", QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression tag("<(?:[^>\"']|\"[^\"]*\"|'[^']*')*>");
    static const QRegularExpression allowed("^<(/?)(thead|tbody|tr|th|td|br)(?:\\s|/?>)", QRegularExpression::CaseInsensitiveOption);
    const auto body = table.match(html).capturedView(1);
    if (body.isEmpty())
        return {};
    QString cleaned = "<table border=\"1\" cellspacing=\"0\" cellpadding=\"4\">";
    int rows = 0;
    qsizetype end = 0;
    auto tags = tag.globalMatchView(body);
    while (tags.hasNext()) {
        const auto token = tags.next();
        QString text = body.mid(end, token.capturedStart() - end).toString();
        text.replace('<', "&lt;").replace('>', "&gt;");
        cleaned += text;
        end = token.capturedEnd();
        const auto match = allowed.matchView(token.capturedView());
        if (!match.hasMatch())
            continue;
        const auto name = match.captured(2).toLower();
        const auto slash = match.capturedView(1);
        if (name == "tr" && slash.isEmpty() && ++rows > 50)
            break;
        cleaned += '<';
        cleaned += slash;
        cleaned += name;
        cleaned += '>';
    }
    return rows ? cleaned + "</table>" : QString{};
}

class PythonHighlight final : public QSyntaxHighlighter {
public:
    explicit PythonHighlight(QTextDocument *document) : QSyntaxHighlighter(document) {}

private:
    void highlightBlock(const QString &text) override {
        static const QSet<QString> keywords{
            "and", "as", "assert", "async", "await", "break", "case", "class", "continue", "def", "del", "elif",
            "else", "except", "False", "finally", "for", "from", "global", "if", "import", "in", "is", "lambda",
            "match", "None", "nonlocal", "not", "or", "pass", "raise", "return", "True", "try", "while", "with", "yield"};
        static const QRegularExpression tokens("#.*$|'''|\"\"\"|'(?:\\\\.|[^'\\\\])*'|\"(?:\\\\.|[^\"\\\\])*\"|\\b[0-9][0-9A-Za-z_.]*|\\b[A-Za-z_][A-Za-z_0-9]*");
        static const QColor stringColor("#43834f"), numberColor("#8269b4"), keywordColor("#407aca"), commentColor("#777d86");
        const bool color = text.size() <= 4000;
        const auto mark = [&](qsizetype from, qsizetype to, const QColor &fg) {
            if (color)
                setFormat(from, to - from, fg);
        };
        setCurrentBlockState(0);
        qsizetype i = 0;
        int quote = qMax(0, previousBlockState());
        while (i < text.size() || quote) {
            if (quote) {
                const auto closing = text.indexOf(quote == 1 ? "'''" : "\"\"\"", i);
                if (closing < 0) {
                    mark(i, text.size(), stringColor);
                    setCurrentBlockState(quote);
                    return;
                }
                mark(i, closing + 3, stringColor);
                i = closing + 3;
                quote = 0;
                continue;
            }
            const auto match = tokens.match(text, i);
            if (!match.hasMatch())
                break;
            const auto word = match.capturedView();
            const auto start = match.capturedStart();
            i = match.capturedEnd();
            const auto first = word.front();
            if (word == QStringLiteral("'''") || word == QStringLiteral("\"\"\"")) {
                quote = first == '\'' ? 1 : 2;
                mark(start, i, stringColor);
            } else if (first == '\'' || first == '"') {
                mark(start, i, stringColor);
            } else if (first == '#') {
                mark(start, i, commentColor);
            } else if (first.isDigit()) {
                mark(start, i, numberColor);
            } else if (color && keywords.contains(word.toString())) {
                mark(start, i, keywordColor);
            }
        }
    }
};
}

QVariantList Presentation::outputs(const QJsonArray &outputs) {
    QVariantList result;
    const auto clip = [](const QString &text) {
        return text.size() <= previewLimit ? text : text.left(previewLimit) + '\n' + tr("Preview truncated.");
    };
    for (qsizetype i = 0; i < qMin(outputs.size(), qsizetype(outputLimit)); ++i) {
        const auto object = outputs.at(i).toObject();
        const auto type = object.value("output_type");
        if (type == QStringLiteral("stream")) {
            result.append(preview(object.value("name") == QStringLiteral("stderr") ? "error" : "text",
                                  clip(lines(object.value("text")))));
            continue;
        }
        if (type == QStringLiteral("error")) {
            static const QRegularExpression ansi("\\x1b\\[[0-?]*[ -/]*[@-~]");
            QString text;
            const auto traceback = object.value("traceback").toArray();
            for (const auto line : traceback) {
                text += line.toString().left(previewLimit * 2 - text.size()) + '\n';
                if (text.size() >= previewLimit * 2)
                    break;
            }
            if (traceback.isEmpty())
                text = object.value("ename").toString() + ": " + object.value("evalue").toString();
            result.append(preview("error", clip(text.remove(ansi))));
            continue;
        }
        const auto data = object.value("data").toObject();
        bool rendered = false;
        for (const QString &mime : {QStringLiteral("image/png"), QStringLiteral("image/jpeg")}) {
            const auto image = lines(data.value(mime), imageLimit + 1);
            if (!image.isEmpty() && image.size() <= imageLimit) {
                result.append(QVariantMap{{"kind", "image"}, {"url", QStringLiteral("data:") + mime + ";base64," + image}});
                rendered = true;
                break;
            }
        }
        if (rendered)
            continue;
        const auto table = staticTable(lines(data.value("text/html"), previewLimit * 8));
        if (!table.isEmpty()) {
            result.append(preview("table", table));
        } else if (data.contains("text/plain")) {
            result.append(preview("text", clip(lines(data.value("text/plain")))));
        } else if (!data.isEmpty()) {
            result.append(preview("unsupported", tr("Output preserved: %1").arg(data.keys().join(", "))));
        } else {
            result.append(preview("unsupported", tr("Output format preserved but not displayed.")));
        }
    }
    if (outputs.size() > outputLimit)
        result.append(preview("unsupported", tr("More outputs are preserved in the notebook.")));
    return result;
}

QString Presentation::markdown(const QString &source) {
    QTextDocument document;
    document.setMarkdown(source.left(previewLimit),
                         QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)
                             | QTextDocument::MarkdownNoHTML);
    QList<QPair<int, int>> images;
    for (auto block = document.begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const auto fragment = it.fragment();
            if (fragment.charFormat().isImageFormat())
                images.append({fragment.position(), fragment.length()});
        }
    QTextCursor cursor(&document);
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        cursor.setPosition(it->first);
        cursor.setPosition(it->first + it->second, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    }
    if (source.size() > previewLimit) {
        cursor.movePosition(QTextCursor::End);
        cursor.insertBlock();
        cursor.insertText(tr("Preview truncated."));
    }
    return document.toHtml();
}

void Presentation::highlightPython(QQuickTextDocument *editor, bool enabled) {
    auto *document = editor->textDocument();
    auto *highlighter = document->property("nbinspectHighlighter").value<QObject *>();
    if (!enabled) {
        delete highlighter;
        document->setProperty("nbinspectHighlighter", {});
    } else if (!highlighter) {
        document->setProperty("nbinspectHighlighter", QVariant::fromValue<QObject *>(new PythonHighlight(document)));
    }
}
