#include "fv/ui/ExpressionEdit.h"

#include "fv/core/ImageMath.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QHeaderView>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QToolTip>
#include <QTreeView>

#include <algorithm>

namespace fv::ui {

namespace {

using math::Token;
using math::TokenKind;

bool identStart(QChar c) {
    return c.isLetter() || c == u'_';
}
bool isBracket(TokenKind k) {
    return k == TokenKind::Open || k == TokenKind::Close || k == TokenKind::SelectOpen || k == TokenKind::SelectClose;
}

bool identChar(QChar c) {
    return c.isLetterOrNumber() || c == u'_';
}
bool isIdentifier(const QString& s) {
    if (s.isEmpty() || !identStart(s[0])) return false;
    return std::all_of(s.begin(), s.end(), [](QChar c) { return c.isLetterOrNumber() || c == u'_'; }) &&
           std::all_of(s.begin(), s.end(), [](QChar c) { return c.unicode() < 128; });
}

/// UTF-8 byte offset -> character index, for every byte offset of `s`.
std::vector<int> byteMap(const QString& s, std::string& utf8) {
    utf8 = s.toStdString();
    std::vector<int> map;
    map.reserve(utf8.size() + 1);
    for (int i = 0; i < s.size(); ++i) {
        const char16_t c = s[i].unicode();
        int bytes = c < 0x80 ? 1 : c < 0x800 ? 2 : 3;
        if (QChar::isHighSurrogate(c) && i + 1 < s.size()) {
            bytes = 4;
            for (int k = 0; k < bytes; ++k) map.push_back(i);
            ++i;
            continue;
        }
        for (int k = 0; k < bytes; ++k) map.push_back(i);
    }
    map.push_back(static_cast<int>(s.size()));
    return map;
}

struct CharToken {
    TokenKind kind;
    int begin;
    int end;
    QString text;
    std::size_t partner;
};

/// fv::math's tokens with character positions.
std::vector<CharToken> charTokens(const QString& s) {
    std::string utf8;
    const std::vector<int> map = byteMap(s, utf8);
    std::vector<CharToken> out;
    for (const Token& t : math::tokenize(utf8))
        out.push_back({t.kind, map[std::min(t.begin, map.size() - 1)], map[std::min(t.end, map.size() - 1)],
                       QString::fromStdString(t.text), t.partner});
    return out;
}

bool darkPalette(const QPalette& p) {
    return p.color(QPalette::Base).lightness() < 128;
}

} // namespace

// --- Highlighting ------------------------------------------------------------

class ExpressionHighlighter : public QSyntaxHighlighter {
public:
    ExpressionHighlighter(QTextDocument* doc, const ExpressionEdit* edit) : QSyntaxHighlighter(doc), edit_(edit) {}

    std::map<QString, ExpressionEdit::InputState> states;

protected:
    void highlightBlock(const QString& text) override {
        const bool dark = darkPalette(edit_->palette());
        auto colour = [dark](const char* light, const char* darkName) { return QColor(dark ? darkName : light); };
        for (const CharToken& t : charTokens(text)) {
            QTextCharFormat f;
            switch (t.kind) {
            case TokenKind::Number:
                f.setForeground(colour("#098658", "#b5cea8"));
                break;
            case TokenKind::Function:
                f.setForeground(colour("#795e26", "#dcdcaa"));
                break;
            case TokenKind::Reduction:
                f.setForeground(colour("#0070c1", "#4fc1ff"));
                break;
            case TokenKind::Constant:
                f.setForeground(colour("#0000ff", "#569cd6"));
                break;
            case TokenKind::Header:
                f.setForeground(colour("#267f99", "#4ec9b0"));
                break;
            case TokenKind::String:
                f.setForeground(colour("#a31515", "#ce9178"));
                break;
            case TokenKind::Keyword:
                f.setFontItalic(true);
                break;
            case TokenKind::Operator:
                if (t.text.front().isLetter()) f.setForeground(colour("#0000ff", "#569cd6"));   // and, or, not
                break;
            case TokenKind::Input:
            case TokenKind::QuotedInput: {
                const auto it = states.find(t.text);
                const auto state = it == states.end() ? ExpressionEdit::InputState::Unbound : it->second;
                if (state == ExpressionEdit::InputState::Name) {
                    f.setForeground(colour("#001080", "#9cdcfe"));
                } else if (state == ExpressionEdit::InputState::Label) {
                    f.setForeground(colour("#af00db", "#c586c0"));
                } else {
                    f.setUnderlineStyle(QTextCharFormat::DotLine);
                    f.setUnderlineColor(colour("#cd3131", "#f14c4c"));
                }
                break;
            }
            case TokenKind::Error:
                f.setUnderlineStyle(QTextCharFormat::WaveUnderline);
                f.setUnderlineColor(colour("#cd3131", "#f14c4c"));
                f.setToolTip(t.text);
                break;
            default:
                continue;
            }
            setFormat(t.begin, t.end - t.begin, f);
        }
    }

private:
    const ExpressionEdit* edit_;
};

// --- The editor ----------------------------------------------------------------

namespace {
enum Role { KindRole = Qt::UserRole + 1 };
}

ExpressionEdit::ExpressionEdit(QWidget* parent) : QPlainTextEdit(parent) {
    setTabChangesFocus(true);
    setLineWrapMode(QPlainTextEdit::WidgetWidth);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setPlaceholderText(tr("e.g. flat1 - flat2,  (A - B) / 2,  raw - mean(raw, axis=1)"));
    highlighter_ = new ExpressionHighlighter(document(), this);

    model_ = new QStandardItemModel(this);
    completer_ = new QCompleter(model_, this);
    completer_->setWidget(this);
    completer_->setCompletionMode(QCompleter::PopupCompletion);
    completer_->setCaseSensitivity(Qt::CaseInsensitive);
    completer_->setModelSorting(QCompleter::UnsortedModel);
    completer_->setFilterMode(Qt::MatchStartsWith);
    completer_->setMaxVisibleItems(10);
    auto* popup = new QTreeView;
    popup->setHeaderHidden(true);
    popup->setRootIsDecorated(false);
    popup->setUniformRowHeights(true);
    popup->setSelectionBehavior(QAbstractItemView::SelectRows);
    popup->setEditTriggers(QAbstractItemView::NoEditTriggers);
    completer_->setPopup(popup);   // after the model: the popup shows its columns
    connect(completer_, QOverload<const QModelIndex&>::of(&QCompleter::activated), this,
            [this](const QModelIndex& index) {
                const QModelIndex first = index.sibling(index.row(), 0);
                insertCompletion(first.data(Qt::DisplayRole).toString(), first.data(KindRole).toString());
            });

    connect(this, &QPlainTextEdit::textChanged, this, [this] {
        errorBegin_ = errorEnd_ = 0;
        errorMessage_.clear();
        updateMarks();
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        updateMarks();
        showSignature();
    });
    connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            &ExpressionEdit::fitHeight);
    fitHeight();
}

ExpressionEdit::~ExpressionEdit() = default;

void ExpressionEdit::setExpression(const QString& text) {
    setPlainText(text);
    moveCursor(QTextCursor::End);
}

void ExpressionEdit::setNames(std::vector<Name> names) {
    names_ = std::move(names);
}

void ExpressionEdit::setLayerSource(std::function<std::vector<std::pair<QString, QString>>(const QString&)> source) {
    layers_ = std::move(source);
}

void ExpressionEdit::setKeywordSource(std::function<std::vector<std::pair<QString, QString>>(const QString&)> source) {
    keywords_ = std::move(source);
}

void ExpressionEdit::setInputStates(std::map<QString, InputState> states) {
    if (states == highlighter_->states) return;
    highlighter_->states = std::move(states);
    highlighter_->rehighlight();
}

void ExpressionEdit::setError(int begin, int end, const QString& message) {
    errorBegin_ = std::max(0, begin);
    errorEnd_ = std::max(errorBegin_, end);
    errorMessage_ = message;
    updateMarks();
}

void ExpressionEdit::clearError() {
    setError(0, 0, {});
}

int ExpressionEdit::charIndex(const QString& text, std::size_t offset) {
    std::string utf8;
    const std::vector<int> map = byteMap(text, utf8);
    return map[std::min(offset, map.size() - 1)];
}

QColor ExpressionEdit::errorColor() const {
    return darkPalette(palette()) ? QColor("#f14c4c") : QColor("#cd3131");
}

QSize ExpressionEdit::sizeHint() const {
    return {QPlainTextEdit::sizeHint().width(), height()};
}

QSize ExpressionEdit::minimumSizeHint() const {
    return {fontMetrics().averageCharWidth() * 20, height()};
}

void ExpressionEdit::fitHeight() {
    // One line high, growing with the text up to six lines.
    const int lines = std::clamp(static_cast<int>(document()->documentLayout()->documentSize().height()), 1, 6);
    const int margins = static_cast<int>(2 * document()->documentMargin()) + 2 * frameWidth() + contentsMargins().top() +
                        contentsMargins().bottom();
    setFixedHeight(fontMetrics().lineSpacing() * lines + margins);
}

void ExpressionEdit::updateMarks() {
    QList<QTextEdit::ExtraSelection> marks;
    // Brackets: the one beside the cursor and its partner, or it alone in
    // the error colour if it has none.
    const QString text = toPlainText();
    const int pos = textCursor().position();
    const std::vector<CharToken> tokens = charTokens(text);
    const CharToken* at = nullptr;
    for (const CharToken& t : tokens)
        if (isBracket(t.kind) && t.begin == pos) at = &t;
    if (!at)
        for (const CharToken& t : tokens)
            if (isBracket(t.kind) && t.end == pos) at = &t;
    if (at) {
        auto mark = [&](const CharToken& t, bool matched) {
            QTextEdit::ExtraSelection s;
            s.cursor = QTextCursor(document());
            s.cursor.setPosition(t.begin);
            s.cursor.setPosition(t.end, QTextCursor::KeepAnchor);
            QColor bg = matched ? palette().color(QPalette::Highlight) : errorColor();
            bg.setAlpha(matched ? 70 : 110);
            s.format.setBackground(bg);
            s.format.setFontWeight(QFont::Bold);
            marks << s;
        };
        mark(*at, at->partner != Token::npos);
        if (at->partner != Token::npos) mark(tokens[at->partner], true);
    }
    if (errorEnd_ > errorBegin_ && errorEnd_ <= text.size()) {
        QTextEdit::ExtraSelection s;
        s.cursor = QTextCursor(document());
        s.cursor.setPosition(errorBegin_);
        s.cursor.setPosition(errorEnd_, QTextCursor::KeepAnchor);
        s.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        s.format.setUnderlineColor(errorColor());
        marks << s;
    }
    setExtraSelections(marks);
}

void ExpressionEdit::updateCompletion(bool forced) {
    const QString text = toPlainText();
    const int pos = textCursor().position();
    const QString before = text.left(pos);
    auto popup = completer_->popup();

    Context context = Context::None;
    int start = pos;
    QString label;
    const qsizetype backquotes = before.count(u'`');
    const qsizetype singles = before.count(u'\''), doubles = before.count(u'"');
    // Inside label['…']: that input's layers.
    const auto layerLabel = [&]() -> std::optional<std::pair<QString, int>> {
        if (singles % 2 == 0 && doubles % 2 == 0) return std::nullopt;
        const QChar quote = singles % 2 == 1 ? u'\'' : u'"';
        const int q = static_cast<int>(before.lastIndexOf(quote));
        if (q < 2 || text[q - 1] != u'[') return std::nullopt;
        int end = q - 1, b = end;
        QString name;
        if (text[end - 1] == u'`') {
            b = static_cast<int>(text.lastIndexOf(u'`', end - 2));
            if (b < 0) return std::nullopt;
            name = text.mid(b + 1, end - 2 - b);
        } else {
            while (b > 0 && identChar(text[b - 1])) --b;
            name = text.mid(b, end - b);
            if (name.isEmpty() || name[0].isDigit()) return std::nullopt;
        }
        return std::make_pair(name, q + 1);
    };
    if (const auto layer = backquotes % 2 == 0 ? layerLabel() : std::nullopt) {
        context = Context::Layer;
        label = layer->first;
        start = layer->second;
    } else if (backquotes % 2 == 1) {   // inside a backquoted name
        context = Context::Quoted;
        start = static_cast<int>(before.lastIndexOf(u'`')) + 1;
    } else if (singles % 2 == 0 && doubles % 2 == 0) {
        while (start > 0 && identChar(text[start - 1])) --start;
        if (start > 0 && text[start - 1] == u'.' && start > 1 && (identChar(text[start - 2]) || text[start - 2] == u'`')) {
            // After "label." or "`name`.": that input's header keywords.
            int end = start - 1, b = end;
            if (text[end - 1] == u'`') {
                b = static_cast<int>(text.lastIndexOf(u'`', end - 2));
                if (b >= 0) label = text.mid(b + 1, end - 2 - b);
            } else {
                while (b > 0 && identChar(text[b - 1])) --b;
                label = text.mid(b, end - b);
            }
            if (!label.isEmpty() && !text[b].isDigit()) context = Context::Keyword;
        } else if (start < pos ? identStart(text[start]) : forced) {
            context = Context::Name;
        }
    }
    if (context == Context::None) {
        popup->hide();
        context_ = Context::None;
        return;
    }
    // The list for this context.
    model_->clear();
    model_->setColumnCount(2);
    auto add = [&](const QString& name, const QString& detail, const QString& kind) {
        auto* n = new QStandardItem(name);
        n->setData(kind, KindRole);
        n->setToolTip(detail);
        auto* d = new QStandardItem(detail);
        d->setForeground(palette().brush(QPalette::Disabled, QPalette::Text));
        model_->appendRow({n, d});
    };
    if (context == Context::Layer) {
        if (layers_)
            for (const auto& [name, detail] : layers_(label)) add(name, detail, QStringLiteral("layer"));
    } else if (context == Context::Keyword) {
        if (keywords_)
            for (const auto& [key, value] : keywords_(label)) add(key, value, QStringLiteral("keyword"));
    } else {
        for (const Name& n : names_) add(n.name, n.detail, QStringLiteral("name"));
        if (context == Context::Name) {
            for (const math::FunctionInfo& f : math::functions())
                add(QString::fromStdString(f.name), QString::fromStdString(f.signature + " — " + f.help),
                    f.reduction ? QStringLiteral("reduction") : QStringLiteral("function"));
            for (const std::string& c : math::constants()) add(QString::fromStdString(c), tr("constant"), QStringLiteral("constant"));
        }
    }
    context_ = context;
    contextStart_ = start;
    const QString prefix = text.mid(start, pos - start);
    completer_->setCompletionPrefix(prefix);
    const int count = completer_->completionCount();
    if (count == 0 || (count == 1 && !forced && completer_->currentCompletion() == prefix)) {
        popup->hide();
        return;
    }
    popup->setCurrentIndex(completer_->completionModel()->index(0, 0));
    if (auto* tree = qobject_cast<QTreeView*>(popup)) {
        tree->resizeColumnToContents(0);
        tree->resizeColumnToContents(1);
    }
    QRect rect = cursorRect();
    rect.setWidth(std::min(popup->sizeHintForColumn(0) + popup->sizeHintForColumn(1) + 40 +
                               popup->verticalScrollBar()->sizeHint().width(),
                           width() * 2));
    completer_->complete(rect);
}

void ExpressionEdit::insertCompletion(const QString& name, const QString& kind) {
    QTextCursor c = textCursor();
    const QString text = toPlainText();
    // Replace what was typed, and the rest of a word the cursor is inside.
    int end = c.position();
    if (context_ == Context::Layer) {
        // Up to the closing quote, and past it and the ']'.
        const QChar quote = contextStart_ > 0 ? text[contextStart_ - 1] : u'\'';
        while (end < text.size() && text[end] != quote && text[end] != u']') ++end;
        c.setPosition(contextStart_);
        c.setPosition(end, QTextCursor::KeepAnchor);
        c.insertText(name);
        int after = c.position();
        if (after < text.size() + name.size() && toPlainText().mid(after, 1) == QString(quote)) ++after;
        if (toPlainText().mid(after, 1) == QStringLiteral("]")) ++after;
        c.setPosition(after);
        setTextCursor(c);
        context_ = Context::None;
        return;
    }
    if (context_ != Context::Quoted)
        while (end < text.size() && identChar(text[end])) ++end;
    c.setPosition(contextStart_);
    c.setPosition(end, QTextCursor::KeepAnchor);
    QString insert = name;
    int back = 0;
    if (context_ == Context::Quoted) {
        if (!(end < text.size() && text[end] == u'`')) insert += u'`';
        else {
            c.insertText(insert);
            c.movePosition(QTextCursor::Right);
            setTextCursor(c);
            context_ = Context::None;
            return;
        }
    } else if (kind == QLatin1String("function") || kind == QLatin1String("reduction")) {
        if (!(end < text.size() && text[end] == u'(')) {
            insert += QStringLiteral("()");
            back = 1;
        }
    } else if (context_ == Context::Name && !isIdentifier(name)) {
        insert = u'`' + name + u'`';
    }
    c.insertText(insert);
    c.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, back);
    setTextCursor(c);
    context_ = Context::None;
    showSignature();
}

void ExpressionEdit::showSignature() {
    const QString text = toPlainText();
    const int pos = textCursor().position();
    const std::vector<CharToken> tokens = charTokens(text);
    // The innermost call the cursor is inside.
    const CharToken* fn = nullptr;
    std::size_t openIndex = 0;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const CharToken& t = tokens[i];
        if (t.kind != TokenKind::Open || t.begin >= pos) continue;
        if (t.partner != Token::npos && tokens[t.partner].begin < pos) continue;   // closed before the cursor
        std::size_t k = i;
        while (k > 0 && tokens[k - 1].kind == TokenKind::Space) --k;
        if (k > 0 && (tokens[k - 1].kind == TokenKind::Function || tokens[k - 1].kind == TokenKind::Reduction)) {
            fn = &tokens[k - 1];
            openIndex = i;
        }
    }
    if (!fn || !hasFocus()) {
        QToolTip::hideText();
        return;
    }
    // Which argument: commas at this call's depth before the cursor.
    int arg = 0, depth = 0;
    for (std::size_t i = openIndex + 1; i < tokens.size() && tokens[i].begin < pos; ++i) {
        if (tokens[i].kind == TokenKind::Open) ++depth;
        else if (tokens[i].kind == TokenKind::Close) --depth;
        else if (tokens[i].kind == TokenKind::Comma && depth == 0) ++arg;
    }
    for (const math::FunctionInfo& f : math::functions()) {
        if (QString::fromStdString(f.name) != fn->text) continue;
        const QString sig = QString::fromStdString(f.signature);
        const int open = static_cast<int>(sig.indexOf(u'(')), close = static_cast<int>(sig.lastIndexOf(u')'));
        QStringList args = sig.mid(open + 1, close - open - 1).split(QStringLiteral(", "));
        if (arg < args.size()) args[arg] = QStringLiteral("<b>") + args[arg].toHtmlEscaped() + QStringLiteral("</b>");
        const QString html = sig.left(open + 1).toHtmlEscaped() + args.join(QStringLiteral(", ")) + u')' +
                             QStringLiteral("<br><i>") + QString::fromStdString(f.help).toHtmlEscaped() +
                             QStringLiteral("</i>");
        QToolTip::showText(mapToGlobal(cursorRect().bottomLeft() + QPoint(0, 4)), html, this);
        return;
    }
}

void ExpressionEdit::keyPressEvent(QKeyEvent* event) {
    QAbstractItemView* popup = completer_->popup();
    const int key = event->key();
    if (popup->isVisible()) {
        switch (key) {
        case Qt::Key_Enter:
        case Qt::Key_Return:
        case Qt::Key_Escape:
        case Qt::Key_Tab:
        case Qt::Key_Backtab:
            event->ignore();   // the completer takes them
            return;
        default:
            break;
        }
    }
    if (key == Qt::Key_Space && event->modifiers().testFlag(Qt::ControlModifier)) {
        updateCompletion(true);
        return;
    }
    if (key == Qt::Key_F1) {
        emit helpRequested();
        return;
    }
    if (key == Qt::Key_Return || key == Qt::Key_Enter) {
        if (event->modifiers().testFlag(Qt::ShiftModifier)) insertPlainText(QStringLiteral("\n"));
        else emit runRequested();
        return;
    }
    QTextCursor c = textCursor();
    if (key == Qt::Key_Up && c.blockNumber() == 0) {
        emit historyRequested(-1);
        return;
    }
    if (key == Qt::Key_Down && c.blockNumber() == document()->blockCount() - 1) {
        emit historyRequested(1);
        return;
    }

    const QString text = toPlainText();
    const int pos = c.position();
    const QChar next = pos < text.size() ? text[pos] : QChar();
    const QChar prev = pos > 0 ? text[pos - 1] : QChar();
    const QString typed = event->text();
    if (!c.hasSelection() && typed.size() == 1) {
        const QChar t = typed[0];
        if (t == u')' && next == u')') {   // over the one put there
            moveCursor(QTextCursor::Right);
            return;
        }
        if (t == u'`' || t == u'\'' || t == u'"') {
            const bool closing = text.left(pos).count(t) % 2 == 1;
            if (closing && next == t) {
                moveCursor(QTextCursor::Right);
                return;
            }
            if (!closing && !identChar(next) && !identChar(prev)) {
                c.insertText(QString(t) + t);
                c.movePosition(QTextCursor::Left);
                setTextCursor(c);
                updateCompletion(false);
                return;
            }
        }
        if (t == u']' && next == u']') {   // over the one put there
            moveCursor(QTextCursor::Right);
            return;
        }
        if (t == u'[' && (identChar(prev) || prev == u'`') && !identChar(next)) {
            // A layer selector: the quotes too, and its layers to pick from.
            c.insertText(QStringLiteral("['']"));
            c.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, 2);
            setTextCursor(c);
            updateCompletion(true);
            return;
        }
        if (t == u'(' && !identChar(next)) {
            c.insertText(QStringLiteral("()"));
            c.movePosition(QTextCursor::Left);
            setTextCursor(c);
            showSignature();
            return;
        }
    }
    if (key == Qt::Key_Backspace && !c.hasSelection() && !prev.isNull() && !next.isNull()) {
        const QString pair = QString(prev) + next;
        if (pair == QLatin1String("()") || pair == QLatin1String("[]") || pair == QLatin1String("``") ||
            pair == QLatin1String("''") ||
            pair == QLatin1String("\"\"")) {
            c.movePosition(QTextCursor::Left);
            c.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, 2);
            c.removeSelectedText();
            setTextCursor(c);
            updateCompletion(false);
            return;
        }
    }
    QPlainTextEdit::keyPressEvent(event);
    const bool editing = (!typed.isEmpty() && typed[0].isPrint()) || key == Qt::Key_Backspace || key == Qt::Key_Delete;
    if (editing) updateCompletion(false);
    else if (key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Home || key == Qt::Key_End)
        popup->hide();
}

void ExpressionEdit::focusInEvent(QFocusEvent* event) {
    completer_->setWidget(this);
    QPlainTextEdit::focusInEvent(event);
}

bool ExpressionEdit::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip) {
        auto* help = static_cast<QHelpEvent*>(event);
        const int pos = cursorForPosition(viewport()->mapFrom(this, help->pos())).position();
        if (!errorMessage_.isEmpty() && pos >= errorBegin_ && pos <= errorEnd_) {
            QToolTip::showText(help->globalPos(), errorMessage_, this);
            return true;
        }
    }
    return QPlainTextEdit::event(event);
}

} // namespace fv::ui
