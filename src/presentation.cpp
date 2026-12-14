#include "presentation.h"

#include <QJsonObject>
#include <QQuickTextDocument>
#include <QRegularExpression>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <array>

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

    void setPalette(const QVariantMap &colors) {
        static const std::array<QString, Count> names{
            "syntaxKeyword", "syntaxDefinition", "syntaxDecorator", "syntaxBuiltin",
            "syntaxString", "syntaxNumber", "syntaxComment", "syntaxOperator"};
        std::array<QColor, Count> next;
        for (size_t i = 0; i < next.size(); ++i)
            next[i] = colors.value(names[i]).value<QColor>();
        if (next == m_palette)
            return;
        m_palette = next;
        for (size_t i = 0; i < next.size(); ++i)
            m_formats[i].setForeground(next[i]);
        m_formats[Keyword].setFontWeight(QFont::DemiBold);
        m_formats[Definition].setFontWeight(QFont::DemiBold);
        rehighlight();
    }

private:
    enum Style { Keyword, Definition, Decorator, Builtin, String, Number, Comment, Operator, Count };
    std::array<QColor, Count> m_palette;
    std::array<QTextCharFormat, Count> m_formats;

    void highlightBlock(const QString &text) override {
        static const QSet<QStringView> keywords{
            u"and", u"as", u"assert", u"async", u"await", u"break", u"case", u"class", u"continue", u"def", u"del",
            u"elif", u"else", u"except", u"False", u"finally", u"for", u"from", u"global", u"if", u"import", u"in",
            u"is", u"lambda", u"match", u"None", u"nonlocal", u"not", u"or", u"pass", u"raise", u"return", u"True",
            u"try", u"while", u"with", u"yield"};
        static const QSet<QStringView> builtins{
            u"abs", u"all", u"any", u"bool", u"bytes", u"dict", u"enumerate", u"filter", u"float", u"format", u"int",
            u"isinstance", u"iter", u"len", u"list", u"map", u"max", u"min", u"next", u"object", u"open", u"print",
            u"range", u"repr", u"reversed", u"round", u"set", u"sorted", u"str", u"sum", u"super", u"tuple", u"type", u"zip"};
        // Match comments and strings before identifiers so their contents cannot be colored as code.
        static const QRegularExpression tokens(QString::fromLatin1(
            R"rx(#[^\n]*|(?:[rRbBuUfFtT]{1,2})?(?:('''|""")|'(?:\\.|[^'\\])*(?:'|$)|"(?:\\.|[^"\\])*(?:"|$))|^[ \t]*(@[\p{L}_][\p{L}\p{N}_.]*)|((?:\b0[xX][0-9a-fA-F_]+|\b0[bB][01_]+|\b0[oO][0-7_]+|(?:\b\d[\d_]*(?:\.[\d_]*)?|\.[\d_]+)(?:[eE][+-]?[\d_]+)?)[jJ]?)|([\p{L}_][\p{L}\p{N}_]*)|[=+\-*/%|&^~<>!:])rx"));
        const bool keepFormats = text.size() <= 4000;
        const QStringView line(text);
        const auto mark = [&](qsizetype start, qsizetype end, Style style) {
            if (keepFormats && end > start)
                setFormat(start, end - start, m_formats[style]);
        };
        setCurrentBlockState(0);
        qsizetype i = 0;
        int quote = qMax(0, previousBlockState());
        bool nextDefinition = false;
        while (i < line.size() || quote) {
            if (quote) {
                const QStringView delimiter = quote == 1 ? QStringView(u"'''") : QStringView(u"\"\"\"");
                auto closing = line.indexOf(delimiter, i);
                while (closing >= 0) {
                    qsizetype back = closing;
                    while (back > i && line[back - 1] == u'\\')
                        --back;
                    if ((closing - back) % 2 == 0)
                        break;
                    closing = line.indexOf(delimiter, closing + 1);
                }
                if (closing < 0) {
                    mark(i, line.size(), String);
                    setCurrentBlockState(quote);
                    return;
                }
                mark(i, closing + 3, String);
                i = closing + 3;
                quote = 0;
                continue;
            }
            const auto match = tokens.matchView(line, i);
            if (!match.hasMatch())
                break;
            const auto token = match.capturedView();
            const auto start = match.capturedStart();
            i = match.capturedEnd();
            if (match.capturedStart(1) >= 0) {
                quote = match.capturedView(1).front() == u'\'' ? 1 : 2;
                mark(start, i, String);
            } else if (match.capturedStart(2) >= 0) {
                mark(match.capturedStart(2), i, Decorator);
            } else if (match.capturedStart(3) >= 0) {
                mark(start, i, Number);
            } else if (match.capturedStart(4) >= 0) {
                if (nextDefinition) {
                    mark(start, i, Definition);
                    nextDefinition = false;
                } else if (keywords.contains(token)) {
                    mark(start, i, Keyword);
                    nextDefinition = token == u"def" || token == u"class";
                } else if (builtins.contains(token) && (start == 0 || line[start - 1] != u'.')) {
                    mark(start, i, Builtin);
                }
            } else if (token.front() == u'#') {
                mark(start, i, Comment);
            } else if (token.size() > 1 || token.front() == u'\'' || token.front() == u'"') {
                mark(start, i, String);
            } else {
                mark(start, i, Operator);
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

void Presentation::highlightPython(QQuickTextDocument *editor, bool enabled, const QVariantMap &colors) {
    auto *document = editor->textDocument();
    auto *highlighter = static_cast<PythonHighlight *>(document->property("nbinspectHighlighter").value<QObject *>());
    if (!enabled) {
        if (highlighter) {
            delete highlighter;
            document->setProperty("nbinspectHighlighter", {});
        }
        return;
    }
    if (!highlighter) {
        highlighter = new PythonHighlight(document);
        document->setProperty("nbinspectHighlighter", QVariant::fromValue<QObject *>(highlighter));
    }
    highlighter->setPalette(colors);
}
