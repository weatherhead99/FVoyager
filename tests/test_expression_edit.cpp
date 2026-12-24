// fv::ui::ExpressionEdit: bracket and quote pairing, completion of names and
// functions, Enter / Shift+Enter, history keys. Runs on the offscreen
// platform, typing with synthetic key events.

#include "testing.h"
#include "fv/ui/ExpressionEdit.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QCompleter>
#include <QKeyEvent>

using fv::ui::ExpressionEdit;

namespace {

void key(QWidget* w, int k, Qt::KeyboardModifiers mods = Qt::NoModifier, const QString& text = {}) {
    QKeyEvent press(QEvent::KeyPress, k, mods, text);
    QApplication::sendEvent(w, &press);
    QKeyEvent release(QEvent::KeyRelease, k, mods, text);
    QApplication::sendEvent(w, &release);
    QApplication::processEvents();
}

void type(QWidget* w, const QString& text) {
    for (const QChar c : text) {
        int k = c.toUpper().unicode();
        if (c == u'(') k = Qt::Key_ParenLeft;
        else if (c == u')') k = Qt::Key_ParenRight;
        else if (c == u'`') k = Qt::Key_QuoteLeft;
        else if (c == u' ') k = Qt::Key_Space;
        key(w, k, Qt::NoModifier, QString(c));
    }
}

/// Keys go to the popup while it is open, as they would with focus there.
QWidget* target(ExpressionEdit& edit) {
    QAbstractItemView* popup = edit.findChild<QCompleter*>()->popup();
    return popup->isVisible() ? static_cast<QWidget*>(popup) : static_cast<QWidget*>(&edit);
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    using namespace fv::test;

    run("pairs brackets and steps over them", [] {
        ExpressionEdit edit;
        edit.show();
        type(&edit, "(");
        FV_CHECK(edit.expression() == "()");
        FV_CHECK(edit.textCursor().position() == 1);
        type(&edit, "1)");
        FV_CHECK(edit.expression() == "(1)");
        FV_CHECK(edit.textCursor().position() == 3);
        // Not before a word: no closer is added.
        edit.setExpression("x");
        QTextCursor c = edit.textCursor();
        c.setPosition(0);
        edit.setTextCursor(c);
        type(&edit, "(");
        FV_CHECK(edit.expression() == "(x");
    });

    run("backspace removes an empty pair", [] {
        ExpressionEdit edit;
        edit.show();
        type(&edit, "`");
        FV_CHECK(edit.expression() == "``");
        key(&edit, Qt::Key_Backspace);
        FV_CHECK(edit.expression().isEmpty());
    });

    run("completes names and functions", [] {
        ExpressionEdit edit;
        edit.setNames({{"flat1", "target"}, {"flat2", "target"}, {"mef[AMPB]", "target"}});
        edit.show();
        type(&edit, "fl");
        QAbstractItemView* popup = edit.findChild<QCompleter*>()->popup();
        FV_CHECK(popup->isVisible());
        key(target(edit), Qt::Key_Tab);
        FV_CHECK(edit.expression() == "flat1");
        FV_CHECK(!popup->isVisible());

        edit.setExpression({});
        type(&edit, "medi");
        FV_CHECK(popup->isVisible());
        key(target(edit), Qt::Key_Return);
        FV_CHECK(edit.expression() == "median()");
        FV_CHECK(edit.textCursor().position() == 7);   // inside the brackets

        // A name that is not an identifier is completed in backquotes.
        edit.setExpression({});
        type(&edit, "`me");
        FV_CHECK(popup->isVisible());
        key(target(edit), Qt::Key_Tab);
        FV_CHECK(edit.expression() == "`mef[AMPB]`");
    });

    run("completes a layer inside [ ]", [] {
        ExpressionEdit edit;
        edit.setNames({{"exp1", "target"}});
        edit.setLayerSource([](const QString& label) {
            std::vector<std::pair<QString, QString>> out;
            if (label == "exp1") out = {{"AMPE", "5E"}, {"AMPF", "5F"}};
            return out;
        });
        edit.show();
        edit.setExpression("exp1");
        QTextCursor c = edit.textCursor();
        c.movePosition(QTextCursor::End);
        edit.setTextCursor(c);
        key(&edit, Qt::Key_BracketLeft, Qt::NoModifier, QStringLiteral("["));
        FV_CHECK(edit.expression() == "exp1['']");
        QAbstractItemView* popup = edit.findChild<QCompleter*>()->popup();
        FV_CHECK(popup->isVisible());
        type(&edit, "amp");   // either; the second is wanted
        FV_CHECK(popup->isVisible());
        key(target(edit), Qt::Key_Down);
        key(target(edit), Qt::Key_Tab);
        FV_CHECK(edit.expression() == "exp1['AMPF']");
        FV_CHECK(edit.textCursor().position() == edit.expression().size());
    });

    run("Enter runs, Shift+Enter adds a line, Up steps history", [] {
        ExpressionEdit edit;
        edit.show();
        int runs = 0, step = 0;
        QObject::connect(&edit, &ExpressionEdit::runRequested, [&] { ++runs; });
        QObject::connect(&edit, &ExpressionEdit::historyRequested, [&](int s) { step = s; });
        type(&edit, "1");
        key(&edit, Qt::Key_Return);
        FV_CHECK(runs == 1);
        key(&edit, Qt::Key_Return, Qt::ShiftModifier);
        FV_CHECK(edit.expression() == "1\n");
        FV_CHECK(runs == 1);
        key(&edit, Qt::Key_Down);
        FV_CHECK(step == 1);
    });

    run("character indices from byte offsets", [] {
        FV_CHECK(ExpressionEdit::charIndex(QStringLiteral("a + b"), 4) == 4);
        FV_CHECK(ExpressionEdit::charIndex(QStringLiteral("`µ` + b"), 6) == 5);   // µ is two bytes
    });

    return fv::test::report();
}
