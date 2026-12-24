// The Image Math panel (src/app/ImageMathPanel): checking as typed, the
// inputs table and its bindings, the result's name, running and history.
// Offscreen, with a host over in-memory images.

#include "testing.h"
#include "ImageMathPanel.h"
#include "fv/core/ImageDocument.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QTemporaryDir>

#include <map>
#include <memory>

using namespace fv;

namespace {

Frame flat(std::size_t w, std::size_t h, float value) {
    dip::Image img({w, h}, 1, dip::DT_SFLOAT);
    img.Fill(value);
    Layer l;
    l.name = "image";
    l.document = std::make_shared<ImageDocument>(img, Metadata{});
    Frame f;
    f.layers() = {l};
    return f;
}

void settle(int ms = 300) {
    QElapsedTimer clock;
    clock.start();
    while (clock.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 10);
}

struct Fixture {
    std::map<std::string, Frame> frames{{"flat1", flat(4, 3, 5.f)}, {"flat2", flat(4, 3, 2.f)}};
    std::vector<remote::MathCommand> runs;
    std::unique_ptr<app::ImageMathPanel> panel;

    Fixture() {
        app::ImageMathPanel::Host host;
        host.resolver = [this] {
            return math::Resolver([this](const std::string& name) -> std::optional<math::Operand> {
                const auto it = frames.find(name);
                if (it == frames.end()) return std::nullopt;
                return math::Operand{it->second, {}};
            });
        };
        host.images = [this] {
            std::vector<ui::ExpressionEdit::Name> out;
            for (const auto& [name, f] : frames) out.push_back({QString::fromStdString(name), QStringLiteral("target")});
            return out;
        };
        host.freeName = [this](const QString& base) {
            QString name = base;
            for (int n = 2; frames.count(name.toStdString()); ++n) name = QStringLiteral("%1 (%2)").arg(base).arg(n);
            return name;
        };
        host.start = [this](const remote::MathCommand& cmd, app::ImageMathPanel::Host::Done done) {
            runs.push_back(cmd);
            math::Result r = math::evaluate({cmd.expression, cmd.bindings, math::ResultType::Float32},
                                            [this](const std::string& name) -> std::optional<math::Operand> {
                                                const auto it = frames.find(name);
                                                if (it == frames.end()) return std::nullopt;
                                                return math::Operand{it->second, {}};
                                            });
            frames[cmd.target] = r.frame;
            remote::MathOutcome out;
            out.summary = r.plan.summary();
            done(&out, {});
        };
        panel = std::make_unique<app::ImageMathPanel>(std::move(host));
        panel->show();
    }
    ui::ExpressionEdit* edit() const { return panel->findChild<ui::ExpressionEdit*>(); }
    QPushButton* runButton() const { return panel->findChild<QPushButton*>(); }
    QLineEdit* output() const { return panel->findChild<QLineEdit*>(); }
    QTableWidget* table() const { return panel->findChild<QTableWidget*>(); }
    QString status() const {
        for (QLabel* l : panel->findChildren<QLabel*>())
            if (l->wordWrap()) return l->text();
        return {};
    }
    void enter(const QString& text) {
        edit()->setExpression(text);
        settle();
    }
};

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir settingsDir;   // history and recipes go here, not the user's settings
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("fvoyager-test"));
    QCoreApplication::setApplicationName(QStringLiteral("image-math-panel"));
    using namespace fv::test;

    run("checks as typed and runs into a free name", [] {
        Fixture f;
        f.enter("flat1 - flat2");
        FV_CHECK(f.runButton()->isEnabled());
        FV_CHECK(f.status().contains("math (flat1)"));
        FV_CHECK(f.status().contains(QString::fromUtf8("4 × 3")));
        FV_CHECK(f.output()->placeholderText() == "math (flat1)");
        f.runButton()->click();
        FV_CHECK(f.runs.size() == 1);
        FV_CHECK(f.runs.back().target == "math (flat1)");
        FV_CHECK(f.frames.count("math (flat1)") == 1);
        settle();
        // Run again: the next free name, not the earlier result.
        FV_CHECK(f.status().contains("math (flat1) (2)"));
        f.runButton()->click();
        FV_CHECK(f.runs.size() == 2 && f.runs.back().target == "math (flat1) (2)");
    });

    run("labels are bound in the table", [] {
        Fixture f;
        f.enter("(A - B) / 2");
        FV_CHECK(!f.runButton()->isEnabled());
        FV_CHECK(f.table()->rowCount() == 2);
        auto* a = qobject_cast<QComboBox*>(f.table()->cellWidget(0, 1));
        auto* b = qobject_cast<QComboBox*>(f.table()->cellWidget(1, 1));
        FV_CHECK(a && b);
        if (!a || !b) return;
        a->setCurrentIndex(a->findData(QStringLiteral("flat1")));
        b->setCurrentIndex(b->findData(QStringLiteral("flat2")));
        settle();
        FV_CHECK(f.runButton()->isEnabled());
        f.runButton()->click();
        FV_CHECK(f.runs.size() == 1);
        FV_CHECK(f.runs.back().bindings.at("A") == "flat1" && f.runs.back().bindings.at("B") == "flat2");
        FV_CHECK(f.runs.back().target == "math (flat1)");
        FV_CHECK(!f.runs.back().recompute);
        f.panel->findChild<QCheckBox*>()->setChecked(true);
        f.output()->setText("half");
        settle();
        f.runButton()->click();
        FV_CHECK(f.runs.size() == 2 && f.runs.back().recompute && f.runs.back().target == "half");
        FV_CHECK(f.status().contains("Made half"));
    });

    run("errors and a result named after an input", [] {
        Fixture f;
        f.enter("flat1 + ");
        FV_CHECK(!f.runButton()->isEnabled());
        FV_CHECK(!f.status().isEmpty());
        f.enter("flat1 * 2");
        f.output()->setText("flat1");
        settle();
        FV_CHECK(!f.runButton()->isEnabled());
        FV_CHECK(f.status().contains("cannot replace"));
        f.output()->setText("double");
        settle();
        FV_CHECK(f.runButton()->isEnabled());
    });

    run("history steps back with Up", [] {
        Fixture f;
        f.enter("flat2 * 3");
        f.runButton()->click();
        f.enter("");
        QKeyEvent up(QEvent::KeyPress, Qt::Key_Up, Qt::NoModifier);
        QApplication::sendEvent(f.edit(), &up);
        FV_CHECK(f.edit()->expression() == "flat2 * 3");
        QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
        QApplication::sendEvent(f.edit(), &down);
        FV_CHECK(f.edit()->expression().isEmpty());
    });

    return fv::test::report();
}
