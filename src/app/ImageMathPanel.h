#pragma once
// The Image Math panel (docs/DESIGN.md §7): an expression editor, a table of
// its inputs and what they are bound to, the result's name and type, the
// history and saved recipes. Checks the expression as it is typed and runs
// it into a new target.

#include "fv/core/ImageMath.h"
#include "fv/core/remote/RemoteApi.h"
#include "fv/ui/ExpressionEdit.h"

#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <functional>
#include <map>
#include <vector>

class QCheckBox;
class QComboBox;
class QDialog;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QTableWidget;
class QTimer;

namespace fv::app {

class ImageMathPanel : public QWidget {
    Q_OBJECT
public:
    /// What the panel needs from the window.
    struct Host {
        std::function<math::Resolver()> resolver;                  // finds images by name
        std::function<std::vector<ui::ExpressionEdit::Name>()> images;   // what can be an input
        std::function<QString(const QString& base)> freeName;       // the first free target name
        /// Computes the command: throws RemoteError if it cannot start, else
        /// calls `done` later with the outcome or an error message.
        using Done = std::function<void(const remote::MathOutcome* outcome, const std::string& error)>;
        std::function<void(const remote::MathCommand&, Done done)> start;
    };

    explicit ImageMathPanel(Host host, QWidget* parent = nullptr);

    /// The images that can be inputs changed (targets opened, closed, renamed).
    void imagesChanged();
    /// Puts the cursor in the expression.
    void focusExpression();
    /// Fills the panel from a result, to change and run it again.
    void load(const QString& expression, const std::map<QString, QString>& bindings, const QString& output,
              bool float64, bool recompute);

private:
    struct Recipe {
        QString name;
        QString expression;
        QString description;
        std::map<QString, QString> labels;   // label -> what it is for
        bool float64 = false;
    };

    void check();                 // parse, bind and plan; show the outcome
    void run();
    void rebuildInputs(const std::vector<math::Input>& inputs);
    void stepHistory(int step);
    void showStatus(const QString& text, bool error);
    void showReference();
    void fillMenu();
    void loadRecipe(const Recipe& recipe);
    void saveRecipe();
    std::vector<Recipe> recipes() const;
    void storeRecipes(const std::vector<Recipe>& recipes);
    remote::MathCommand command() const;

    Host host_;
    ui::ExpressionEdit* edit_ = nullptr;
    QPushButton* runButton_ = nullptr;
    QMenu* menu_ = nullptr;
    QLabel* status_ = nullptr;
    QTableWidget* inputs_ = nullptr;
    QLineEdit* output_ = nullptr;
    QComboBox* type_ = nullptr;
    QCheckBox* recompute_ = nullptr;
    bool busy_ = false;   // a run is computing
    QString made_;        // what the last run made, shown until the next change
    QTimer* checkTimer_ = nullptr;
    QPointer<QDialog> reference_;

    std::vector<QString> labels_;                 // the table's rows
    std::map<QString, QString> bindings_;         // label -> image (explicit)
    std::map<QString, QString> descriptions_;     // label -> what it is for (recipes)
    QString defaultOutput_;                       // "math (flat1)"
    std::vector<QString> boundNames_;             // per input, from the last check
    bool valid_ = false;

    QStringList history_;   // most recent first
    int historyIndex_ = -1; // -1: not stepping through it
    QString draft_;         // what was typed before stepping
};

} // namespace fv::app
