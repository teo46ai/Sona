#include "CodeTools.h"

#include <QHash>
#include <QQuickTextDocument>
#include <QSet>
#include <QTextDocument>

// Block states: 0 normal, 1 inside /* */ or <# #>, 2 inside ''' , 3 inside """, 4 inside a `template`.
struct CodeHighlighter::Spec {
    QSet<QString> keywords;
    QStringList lineComments;
    QString blockOpen, blockClose;
    QString quotes;            // single-line string delimiters
    bool triple = false;       // python ''' and """
    bool backtick = false;     // JS/TS template literal (may span lines)
    bool dollarVars = false;   // $name (powershell, bash)
    bool dashIdent = false;    // identifiers may contain '-' (powershell cmdlets: Write-Host)
    bool preprocessor = false; // C/C++ lines starting with #
    bool yaml = false;
    bool json = false;
};

namespace {

QSet<QString> words(const char* list) {
    QSet<QString> s;
    for (const QString& w : QString::fromLatin1(list).split(' ', Qt::SkipEmptyParts)) s.insert(w);
    return s;
}

}  // namespace

static const CodeHighlighter::Spec* specFor(const QString& lang) {
    static QHash<QString, CodeHighlighter::Spec> specs;
    if (specs.isEmpty()) {
        CodeHighlighter::Spec py;
        py.keywords = words("False None True and as assert async await break class continue def del elif else except finally for from global if import in is lambda nonlocal not or pass raise return try while with yield self print");
        py.lineComments = {"#"};
        py.quotes = "\"'";
        py.triple = true;
        specs.insert("python", py);

        const char* cKw = "auto break case char const continue default do double else enum extern float for goto if inline int long register return short signed sizeof static struct switch typedef union unsigned void volatile while";
        CodeHighlighter::Spec c;
        c.keywords = words(cKw);
        c.lineComments = {"//"};
        c.blockOpen = "/*"; c.blockClose = "*/";
        c.quotes = "\"'";
        c.preprocessor = true;
        specs.insert("c", c);
        CodeHighlighter::Spec cpp = c;
        cpp.keywords |= words("alignas alignof and bool catch class constexpr const_cast decltype delete dynamic_cast explicit export false final friend mutable namespace new noexcept not nullptr operator or override private protected public reinterpret_cast static_assert static_cast template this throw true try typename using virtual std string vector");
        specs.insert("cpp", cpp);

        CodeHighlighter::Spec rs;
        rs.keywords = words("as async await break const continue crate dyn else enum extern false fn for if impl in let loop match mod move mut pub ref return self Self static struct super trait true type unsafe use where while Some None Ok Err String Vec Option Result");
        rs.lineComments = {"//"};
        rs.blockOpen = "/*"; rs.blockClose = "*/";
        rs.quotes = "\"";
        specs.insert("rust", rs);

        CodeHighlighter::Spec js;
        js.keywords = words("async await break case catch class const continue debugger default delete do else export extends false finally for function if import in instanceof let new null of return super switch this throw true try typeof undefined var void while with yield");
        js.lineComments = {"//"};
        js.blockOpen = "/*"; js.blockClose = "*/";
        js.quotes = "\"'";
        js.backtick = true;
        specs.insert("javascript", js);
        CodeHighlighter::Spec ts = js;
        ts.keywords |= words("abstract any as boolean enum implements interface keyof namespace never number private protected public readonly string type unknown");
        specs.insert("typescript", ts);

        CodeHighlighter::Spec ps;
        ps.keywords = words("begin break catch class continue data do dynamicparam else elseif end exit filter finally for foreach from function if in param process return switch throw trap try until using var while Write-Host Write-Output Get-ChildItem Get-Content Set-Content New-Item Remove-Item");
        ps.lineComments = {"#"};
        ps.blockOpen = "<#"; ps.blockClose = "#>";
        ps.quotes = "\"'";
        ps.dollarVars = true;
        ps.dashIdent = true;
        specs.insert("powershell", ps);

        CodeHighlighter::Spec sh;
        sh.keywords = words("case do done elif else esac exit export fi for function if in local read return select set shift then unset until while echo cd ls grep sed awk cat true false");
        sh.lineComments = {"#"};
        sh.quotes = "\"'";
        sh.dollarVars = true;
        specs.insert("bash", sh);

        CodeHighlighter::Spec js2;
        js2.keywords = words("true false null");
        js2.quotes = "\"";
        js2.json = true;
        specs.insert("json", js2);

        CodeHighlighter::Spec ym;
        ym.keywords = words("true false null yes no on off");
        ym.lineComments = {"#"};
        ym.quotes = "\"'";
        ym.yaml = true;
        specs.insert("yaml", ym);
    }
    const auto it = specs.constFind(lang);
    return it == specs.constEnd() ? nullptr : &it.value();
}

CodeHighlighter::CodeHighlighter(QTextDocument* doc) : QSyntaxHighlighter(doc) {}

void CodeHighlighter::configure(const QString& language, const QColor& keyword, const QColor& string,
                                const QColor& comment, const QColor& number) {
    spec_ = specFor(language);
    fKeyword_.setForeground(keyword);
    fString_.setForeground(string);
    fComment_.setForeground(comment);
    fComment_.setFontItalic(true);
    fNumber_.setForeground(number);
    if (document() && document()->characterCount() > kMaxHighlightChars) spec_ = nullptr;   // too big: plain
    rehighlight();
}

static bool isIdStart(QChar c) { return c.isLetter() || c == '_'; }
static bool isIdChar(QChar c) { return c.isLetterOrNumber() || c == '_'; }

void CodeHighlighter::highlightBlock(const QString& text) {
    if (!spec_ || text.size() > kMaxLineChars) {
        setCurrentBlockState(previousBlockState() > 0 && text.size() > kMaxLineChars ? previousBlockState() : 0);
        return;
    }
    const Spec& sp = *spec_;
    const int n = text.size();
    int i = 0;
    int state = previousBlockState() < 0 ? 0 : previousBlockState();

    auto closeAt = [&](const QString& close, int from) { return close.isEmpty() ? -1 : text.indexOf(close, from); };

    // continue a construct that started on an earlier line
    if (state == 1) {
        const int e = closeAt(sp.blockClose, 0);
        if (e < 0) { setFormat(0, n, fComment_); setCurrentBlockState(1); return; }
        setFormat(0, e + sp.blockClose.size(), fComment_);
        i = e + sp.blockClose.size();
        state = 0;
    } else if (state >= 2 && state <= 4) {
        const QString close = state == 2 ? QStringLiteral("'''") : state == 3 ? QStringLiteral("\"\"\"") : QStringLiteral("`");
        int e = text.indexOf(close, 0);
        while (state == 4 && e > 0 && text.at(e - 1) == '\\') e = text.indexOf(close, e + 1);
        if (e < 0) { setFormat(0, n, fString_); setCurrentBlockState(state); return; }
        setFormat(0, e + close.size(), fString_);
        i = e + close.size();
        state = 0;
    }

    // C/C++ preprocessor line
    if (sp.preprocessor) {
        int k = 0;
        while (k < n && text.at(k).isSpace()) ++k;
        if (k < n && text.at(k) == '#') {
            int e = k + 1;
            while (e < n && (text.at(e).isLetter() || text.at(e).isSpace())) ++e;
            setFormat(k, e - k, fKeyword_);
            i = e;
        }
    }
    // YAML key at the start of a line:   key:   or   - key:
    if (sp.yaml && i == 0) {
        int k = 0;
        while (k < n && (text.at(k) == ' ' || text.at(k) == '-')) ++k;
        int e = k;
        while (e < n && text.at(e) != ':' && text.at(e) != '#' && text.at(e) != '"' && text.at(e) != '\'') ++e;
        if (e < n && text.at(e) == ':' && e > k && (e + 1 == n || text.at(e + 1) == ' ')) {
            setFormat(k, e - k, fKeyword_);
            i = e;
        }
    }

    while (i < n) {
        const QChar c = text.at(i);
        // line comment
        bool lc = false;
        for (const QString& p : sp.lineComments)
            if (text.mid(i, p.size()) == p) { lc = true; break; }
        if (lc) {
            setFormat(i, n - i, fComment_);
            break;
        }
        // block comment
        if (!sp.blockOpen.isEmpty() && text.mid(i, sp.blockOpen.size()) == sp.blockOpen) {
            const int e = closeAt(sp.blockClose, i + sp.blockOpen.size());
            if (e < 0) { setFormat(i, n - i, fComment_); state = 1; break; }
            setFormat(i, e + sp.blockClose.size() - i, fComment_);
            i = e + sp.blockClose.size();
            continue;
        }
        // python triple quotes
        if (sp.triple && (text.mid(i, 3) == QLatin1String("'''") || text.mid(i, 3) == QLatin1String("\"\"\""))) {
            const QString q = text.mid(i, 3);
            const int e = text.indexOf(q, i + 3);
            if (e < 0) { setFormat(i, n - i, fString_); state = q == QLatin1String("'''") ? 2 : 3; break; }
            setFormat(i, e + 3 - i, fString_);
            i = e + 3;
            continue;
        }
        // template literal
        if (sp.backtick && c == '`') {
            int e = i + 1;
            while (e < n && text.at(e) != '`') e += text.at(e) == '\\' ? 2 : 1;
            if (e >= n) { setFormat(i, n - i, fString_); state = 4; break; }
            setFormat(i, e + 1 - i, fString_);
            i = e + 1;
            continue;
        }
        // string
        if (sp.quotes.contains(c)) {
            int e = i + 1;
            while (e < n && text.at(e) != c) e += text.at(e) == '\\' ? 2 : 1;
            const int end = qMin(e + 1, n);
            QTextCharFormat f = fString_;
            // JSON object key: the string is followed by ':'
            if (sp.json) {
                int k = end;
                while (k < n && text.at(k) == ' ') ++k;
                if (k < n && text.at(k) == ':') f = fKeyword_;
            }
            setFormat(i, end - i, f);
            i = end;
            continue;
        }
        // $variable
        if (sp.dollarVars && c == '$') {
            int e = i + 1;
            if (e < n && text.at(e) == '{') { while (e < n && text.at(e) != '}') ++e; if (e < n) ++e; }
            else while (e < n && (isIdChar(text.at(e)) || text.at(e) == '?' || text.at(e) == '@')) ++e;
            setFormat(i, e - i, fNumber_);
            i = e;
            continue;
        }
        // number (not part of an identifier)
        if (c.isDigit() && (i == 0 || !isIdChar(text.at(i - 1)))) {
            int e = i + 1;
            while (e < n && (text.at(e).isLetterOrNumber() || text.at(e) == '.' || text.at(e) == '_')) ++e;
            setFormat(i, e - i, fNumber_);
            i = e;
            continue;
        }
        // identifier / keyword
        if (isIdStart(c)) {
            int e = i + 1;
            while (e < n && (isIdChar(text.at(e)) || (sp.dashIdent && text.at(e) == '-' && e + 1 < n && isIdStart(text.at(e + 1))))) ++e;
            if (sp.keywords.contains(text.mid(i, e - i))) setFormat(i, e - i, fKeyword_);
            i = e;
            continue;
        }
        ++i;
    }
    setCurrentBlockState(state);
}

void CodeTools::attach(QQuickTextDocument* document, const QString& language, const QColor& keyword,
                       const QColor& string, const QColor& comment, const QColor& number) {
    if (!document || !document->textDocument()) return;
    QTextDocument* doc = document->textDocument();
    auto* h = doc->findChild<CodeHighlighter*>();
    if (language.isEmpty()) {
        delete h;   // no (more) highlighting for this block
        return;
    }
    if (!h) h = new CodeHighlighter(doc);
    h->configure(language, keyword, string, comment, number);
}
