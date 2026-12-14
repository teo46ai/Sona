#pragma once
// Chat text -> QML RichText HTML (no Qt Gui, testable pure function).
// Rules: the text is always escaped first; only http(s) links; no links or mentions inside `inline code`;
// an @name mention matches only the full name (@ali does not highlight @alice; @ inside an e-mail does not count);
// trailing punctuation (.,;:!?) and an unmatched closing parenthesis are not part of a link.
// Markdown subset: **bold**, *italic*/_italic_, ~~strikethrough~~, "> " quote line, ```code block```.
#include <QString>

namespace chatfmt {

struct Result {
    QString html;
    bool mentionsMe = false;
};

Result format(const QString& text, const QString& myName);

}  // namespace chatfmt
