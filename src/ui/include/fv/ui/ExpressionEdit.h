#pragma once
// A small code editor for Image Math expressions (docs/DESIGN.md §7,
// "Expression editor"): highlighting from fv::math's tokens, matched
// brackets, closing brackets and quotes typed for you, completion of names,
// functions and header keywords, the signature of the call the cursor is
// in, and an error marked under its place. Also meant for the Histogram's
// typed fit functions and table filters later.

#include "fv/ui/export.h"

#include <QPlainTextEdit>
#include <QString>
#include <QStringList>

#include <cstddef>
#include <functional>
#include <map>
#include <vector>

class QCompleter;
class QStandardItemModel;

namespace fv::ui {

class ExpressionHighlighter;

class FV_UI_EXPORT ExpressionEdit : public QPlainTextEdit {
    Q_OBJECT
public:
    /// How an input is drawn: bound to an image by its own name, bound by a
    /// label, or not bound to anything.
    enum class InputState { Name, Label, Unbound };

    /// Something to complete to, with a line saying what it is.
    struct Name {
        QString name;
        QString detail;   ///< e.g. "target, 2 layers, 2048 × 4096"
    };

    explicit ExpressionEdit(QWidget* parent = nullptr);
    ~ExpressionEdit() override;

    QString expression() const { return toPlainText(); }
    void setExpression(const QString& text);

    /// Names completion offers (targets, labels in use); functions and
    /// constants come from fv::math.
    void setNames(std::vector<Name> names);
    /// The header keywords of an input (key, a value as a hint), offered
    /// after "label.".
    void setKeywordSource(std::function<std::vector<std::pair<QString, QString>>(const QString& label)> source);
    /// What to complete inside `label['…']`: the layers of the input
    /// `label`, each with a detail (its profile label, size).
    void setLayerSource(std::function<std::vector<std::pair<QString, QString>>(const QString& label)> source);
    /// How each input is coloured; inputs not listed are Unbound.
    void setInputStates(std::map<QString, InputState> states);

    /// Marks characters [begin, end) with a wavy underline and `message` as
    /// their tooltip; begin == end marks nothing. Cleared by any edit.
    void setError(int begin, int end, const QString& message);
    void clearError();

    /// The character index in `text` of byte `offset` of its UTF-8 form
    /// (fv::math reports places in bytes).
    static int charIndex(const QString& text, std::size_t offset);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    /// Enter with no completion open.
    void runRequested();
    /// Up on the first line (-1) or Down on the last (+1).
    void historyRequested(int step);
    /// F1.
    void helpRequested();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    bool event(QEvent* event) override;

private:
    void updateMarks();       // brackets and the error, as extra selections
    void updateCompletion(bool forced);
    /// `kind`: "name", "function", "reduction", "constant" or "keyword".
    void insertCompletion(const QString& name, const QString& kind);
    void showSignature();
    void fitHeight();
    QColor errorColor() const;

    ExpressionHighlighter* highlighter_ = nullptr;
    QCompleter* completer_ = nullptr;
    QStandardItemModel* model_ = nullptr;
    std::vector<Name> names_;
    std::function<std::vector<std::pair<QString, QString>>(const QString&)> keywords_;
    std::function<std::vector<std::pair<QString, QString>>(const QString&)> layers_;
    int errorBegin_ = 0;
    int errorEnd_ = 0;
    QString errorMessage_;
    // What the completer is completing: [start, cursor) is replaced.
    enum class Context { None, Name, Quoted, Keyword, Layer };
    Context context_ = Context::None;
    int contextStart_ = 0;
};

} // namespace fv::ui
