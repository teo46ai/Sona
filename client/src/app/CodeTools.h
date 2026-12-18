#pragma once
// Code blocks in chat (it. 24.9): lightweight syntax highlighting for a read-only TextEdit.
// The highlighter only COLORS the document; it never changes the text (copy gets the exact source). Unknown languages and
// code above kMaxHighlightChars stay plain. Parsing is a single bounded pass per line (no backtracking regular expressions).
#include <QColor>
#include <QObject>
#include <QSyntaxHighlighter>

class QQuickTextDocument;

class CodeHighlighter : public QSyntaxHighlighter {
    Q_OBJECT
public:
    struct Spec;   // language table (CodeTools.cpp)
    static constexpr int kMaxHighlightChars = 100000;   // larger code is shown plain
    static constexpr int kMaxLineChars = 2000;          // longer lines are not colored (minified code)

    explicit CodeHighlighter(QTextDocument* doc);
    void configure(const QString& language, const QColor& keyword, const QColor& string, const QColor& comment,
                   const QColor& number);

protected:
    void highlightBlock(const QString& text) override;

private:
    const Spec* spec_ = nullptr;
    QTextCharFormat fKeyword_, fString_, fComment_, fNumber_;
};

class CodeTools : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;
    // Called by CodeBlock.qml for the code TextEdit: language is the canonical name ("" = no highlighting)
    Q_INVOKABLE void attach(QQuickTextDocument* document, const QString& language, const QColor& keyword,
                            const QColor& string, const QColor& comment, const QColor& number);
};
