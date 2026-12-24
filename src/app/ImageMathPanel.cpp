#include "ImageMathPanel.h"

#include "fv/core/remote/RemoteApi.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace fv::app {

namespace {

constexpr int kHistorySize = 50;
const char* const kHistoryKey = "imageMath/history";
const char* const kRecipesKey = "imageMath/recipes";

enum Column { LabelColumn, BoundColumn, DescriptionColumn };

} // namespace

ImageMathPanel::ImageMathPanel(Host host, QWidget* parent) : QWidget(parent), host_(std::move(host)) {
    edit_ = new ui::ExpressionEdit(this);
    edit_->setToolTip(tr("An expression over images: their names, `backquoted names`, or labels bound "
                         "below. Enter runs it, Shift+Enter adds a line, Up/Down step through the history, "
                         "Ctrl+Space completes, F1 lists the functions."));
    runButton_ = new QPushButton(tr("Run"), this);
    runButton_->setToolTip(tr("Compute the expression into a new target (Enter)"));
    auto* more = new QToolButton(this);
    more->setText(tr("Recipes"));
    more->setPopupMode(QToolButton::InstantPopup);
    more->setToolTip(tr("Saved expressions with their labels, the history, and the function reference"));
    menu_ = new QMenu(more);
    more->setMenu(menu_);
    connect(menu_, &QMenu::aboutToShow, this, &ImageMathPanel::fillMenu);

    status_ = new QLabel(this);
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    inputs_ = new QTableWidget(0, 3, this);
    inputs_->setHorizontalHeaderLabels({tr("Input"), tr("Bound to"), tr("Description")});
    inputs_->horizontalHeader()->setSectionResizeMode(LabelColumn, QHeaderView::ResizeToContents);
    inputs_->horizontalHeader()->setSectionResizeMode(BoundColumn, QHeaderView::Interactive);
    inputs_->horizontalHeader()->setStretchLastSection(true);
    inputs_->verticalHeader()->hide();
    inputs_->setSelectionMode(QAbstractItemView::NoSelection);
    inputs_->setToolTip(tr("The expression's inputs: bind a label to an image, or leave an image's own name "
                           "bound to it. Descriptions are saved with a recipe."));
    inputs_->hide();
    connect(inputs_, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (item->column() != DescriptionColumn || item->row() >= static_cast<int>(labels_.size())) return;
        descriptions_[labels_[static_cast<std::size_t>(item->row())]] = item->text();
    });

    output_ = new QLineEdit(this);
    output_->setClearButtonEnabled(true);
    output_->setToolTip(tr("The result's target. Empty: \"math (first input)\", or the next free name, so an "
                           "earlier result is not replaced. A result never replaces one of its inputs."));
    type_ = new QComboBox(this);
    type_->addItem(tr("float32"));
    type_->addItem(tr("float64"));
    type_->setToolTip(tr("The result's pixel type; it is computed in double precision either way"));
    recompute_ = new QCheckBox(tr("Recompute when inputs change"), this);
    recompute_->setToolTip(tr("Compute the result again whenever one of its inputs is shown anew, reloaded or "
                              "updated (a stream from Python, say); it stops when an input is closed"));

    auto* top = new QHBoxLayout;
    top->addWidget(edit_, 1);
    top->addWidget(runButton_, 0, Qt::AlignTop);
    top->addWidget(more, 0, Qt::AlignTop);
    auto* resultRow = new QHBoxLayout;
    resultRow->addWidget(new QLabel(tr("Result:"), this));
    resultRow->addWidget(output_, 1);
    resultRow->addWidget(type_);
    auto* layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(status_);
    layout->addWidget(inputs_, 1);
    layout->addLayout(resultRow);
    layout->addWidget(recompute_);
    layout->addStretch(0);

    checkTimer_ = new QTimer(this);
    checkTimer_->setSingleShot(true);
    checkTimer_->setInterval(200);
    connect(checkTimer_, &QTimer::timeout, this, &ImageMathPanel::check);
    connect(edit_, &QPlainTextEdit::textChanged, this, [this] {
        made_.clear();
        checkTimer_->start();
    });
    connect(output_, &QLineEdit::textChanged, this, [this] {
        made_.clear();
        checkTimer_->start();
    });
    connect(type_, &QComboBox::currentIndexChanged, checkTimer_, qOverload<>(&QTimer::start));
    connect(edit_, &ui::ExpressionEdit::runRequested, this, &ImageMathPanel::run);
    connect(runButton_, &QPushButton::clicked, this, &ImageMathPanel::run);
    connect(edit_, &ui::ExpressionEdit::historyRequested, this, &ImageMathPanel::stepHistory);
    connect(edit_, &ui::ExpressionEdit::helpRequested, this, &ImageMathPanel::showReference);
    edit_->setKeywordSource([this](const QString& label) {
        std::vector<std::pair<QString, QString>> out;
        const auto it = bindings_.find(label);
        const std::string name = (it != bindings_.end() ? it->second : label).toStdString();
        const std::optional<math::Operand> op = host_.resolver()(name);
        if (!op || op->frame.empty()) return out;
        std::map<QString, bool> seen;
        for (const MetadataRecord& r : op->frame.layers().front().metadata().records()) {
            if (r.key.empty() || r.value.empty() || r.key == "COMMENT" || r.key == "HISTORY") continue;
            const QString key = QString::fromStdString(r.key);
            if (seen.emplace(key, true).second) out.emplace_back(key, QString::fromStdString(r.value));
        }
        return out;
    });

    edit_->setLayerSource([this](const QString& label) {
        std::vector<std::pair<QString, QString>> out;
        const auto it = bindings_.find(label);
        const std::string name = (it != bindings_.end() && !it->second.isEmpty() ? it->second : label).toStdString();
        const std::optional<math::Operand> op = host_.resolver()(name);
        if (!op) return out;
        for (const Layer& l : op->frame.layers()) {
            if (l.name.empty()) continue;
            QString detail = QStringLiteral("%1 × %2").arg(l.width()).arg(l.height());
            if (!l.label.empty() && l.label != l.name) detail = QString::fromStdString(l.label) + QStringLiteral("  ") + detail;
            out.emplace_back(QString::fromStdString(l.name), detail);
        }
        return out;
    });

    history_ = QSettings().value(QLatin1String(kHistoryKey)).toStringList();
    imagesChanged();
    runButton_->setEnabled(false);
}

void ImageMathPanel::focusExpression() {
    edit_->setFocus();
}

void ImageMathPanel::imagesChanged() {
    std::vector<ui::ExpressionEdit::Name> names = host_.images();
    for (const QString& label : labels_)
        if (std::none_of(names.begin(), names.end(), [&](const auto& n) { return n.name == label; }))
            names.push_back({label, tr("label")});
    edit_->setNames(std::move(names));
    checkTimer_->start();
}

remote::MathCommand ImageMathPanel::command() const {
    remote::MathCommand cmd;
    cmd.expression = edit_->expression().toStdString();
    for (const auto& [label, image] : bindings_)
        if (!image.isEmpty() && std::find(labels_.begin(), labels_.end(), label) != labels_.end())
            cmd.bindings[label.toStdString()] = image.toStdString();
    cmd.float64 = type_->currentIndex() == 1;
    cmd.recompute = recompute_->isChecked();
    cmd.target = output_->text().trimmed().toStdString();
    return cmd;
}

void ImageMathPanel::showStatus(const QString& text, bool error) {
    status_->setText(text);
    QPalette p = status_->palette();
    p.setColor(QPalette::WindowText, error ? (palette().color(QPalette::Base).lightness() < 128 ? QColor("#f14c4c")
                                                                                                 : QColor("#cd3131"))
                                           : palette().color(QPalette::WindowText));
    status_->setPalette(p);
}

void ImageMathPanel::check() {
    valid_ = false;
    runButton_->setEnabled(false);
    const QString text = edit_->expression();
    if (text.trimmed().isEmpty()) {
        showStatus({}, false);
        rebuildInputs({});
        edit_->setInputStates({});
        return;
    }
    const std::string utf8 = text.toStdString();
    const math::Resolver resolve = host_.resolver();
    auto fail = [&](const math::MathError& e) {
        const int b = ui::ExpressionEdit::charIndex(text, e.begin()), en = ui::ExpressionEdit::charIndex(text, e.end());
        edit_->setError(b, en, QString::fromUtf8(e.what()));
        showStatus(QString::fromUtf8(e.what()), true);
    };
    std::vector<math::Input> inputs;
    try {
        inputs = math::inputs(utf8);
    } catch (const math::MathError& e) {
        fail(e);
        return;
    }
    rebuildInputs(inputs);
    std::map<QString, ui::ExpressionEdit::InputState> states;
    for (const math::Input& in : inputs) {
        const QString label = QString::fromStdString(in.label);
        const auto it = bindings_.find(label);
        if (it != bindings_.end() && !it->second.isEmpty()) states[label] = ui::ExpressionEdit::InputState::Label;
        else if (resolve(in.label)) states[label] = ui::ExpressionEdit::InputState::Name;
    }
    edit_->setInputStates(states);
    const remote::MathCommand cmd = command();
    math::Plan plan;
    try {
        plan = math::plan({cmd.expression, cmd.bindings, cmd.float64 ? math::ResultType::Float64 : math::ResultType::Float32},
                          resolve);
    } catch (const math::MathError& e) {
        fail(e);
        return;
    }
    boundNames_.clear();
    for (const std::string& n : plan.names) boundNames_.push_back(QString::fromStdString(n));
    defaultOutput_ = QStringLiteral("math (%1)").arg(boundNames_.front());
    output_->setPlaceholderText(defaultOutput_);
    const QString target = output_->text().trimmed().isEmpty() ? host_.freeName(defaultOutput_) : output_->text().trimmed();
    if (std::find(boundNames_.begin(), boundNames_.end(), target) != boundNames_.end()) {
        showStatus(tr("The result cannot replace its input %1: give it another name").arg(target), true);
        return;
    }
    QString status = made_.isEmpty() ? QString() : made_ + QStringLiteral("\n");
    status += tr("→ %1: %2").arg(target, QString::fromStdString(plan.summary()));
    for (const std::string& n : plan.notes) status += QStringLiteral("\n") + QString::fromStdString(n);
    showStatus(status, false);
    valid_ = true;
    runButton_->setEnabled(!busy_);
}

void ImageMathPanel::rebuildInputs(const std::vector<math::Input>& inputs) {
    std::vector<QString> labels;
    for (const math::Input& in : inputs) labels.push_back(QString::fromStdString(in.label));
    const std::vector<ui::ExpressionEdit::Name> images = host_.images();
    // Rebuilt only when the labels or the images change, so a combo being
    // used is not replaced under the mouse.
    static const auto key = [](const std::vector<QString>& l, const std::vector<ui::ExpressionEdit::Name>& im) {
        QStringList k;
        for (const QString& s : l) k << s;
        k << QStringLiteral("\x1f");
        for (const auto& n : im) k << n.name;
        return k.join(QLatin1Char('\x1e'));
    };
    const QString now = key(labels, images);
    if (inputs_->property("fvKey").toString() == now) return;
    inputs_->setProperty("fvKey", now);
    labels_ = labels;
    const QSignalBlocker blocker(inputs_);
    inputs_->setRowCount(static_cast<int>(labels.size()));
    const math::Resolver resolve = host_.resolver();
    for (int row = 0; row < static_cast<int>(labels.size()); ++row) {
        const QString& label = labels[static_cast<std::size_t>(row)];
        auto* l = new QTableWidgetItem(label);
        l->setFlags(Qt::ItemIsEnabled);
        inputs_->setItem(row, LabelColumn, l);
        auto* combo = new QComboBox(inputs_);
        const bool isImage = resolve(label.toStdString()).has_value();
        combo->addItem(isImage ? tr("%1 (by its name)").arg(label) : tr("— choose an image —"), QString());
        for (const auto& n : images) combo->addItem(n.name, n.name);
        const auto it = bindings_.find(label);
        if (it != bindings_.end() && !it->second.isEmpty()) {
            const int i = combo->findData(it->second);
            if (i >= 0) combo->setCurrentIndex(i);
            else {
                combo->addItem(tr("%1 (not open)").arg(it->second), it->second);
                combo->setCurrentIndex(combo->count() - 1);
            }
        }
        connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, label] {
            bindings_[label] = combo->currentData().toString();
            checkTimer_->start();
        });
        inputs_->setCellWidget(row, BoundColumn, combo);
        const auto d = descriptions_.find(label);
        inputs_->setItem(row, DescriptionColumn, new QTableWidgetItem(d != descriptions_.end() ? d->second : QString()));
    }
    inputs_->setVisible(!labels.empty());
    inputs_->resizeColumnToContents(BoundColumn);
}

void ImageMathPanel::run() {
    checkTimer_->stop();
    check();
    if (!valid_ || busy_) return;
    remote::MathCommand cmd = command();
    if (cmd.target.empty()) cmd.target = host_.freeName(defaultOutput_).toStdString();
    const QString target = QString::fromStdString(cmd.target);
    QPointer<ImageMathPanel> self(this);
    try {
        busy_ = true;
        runButton_->setEnabled(false);
        showStatus(tr("Computing %1…").arg(target), false);
        host_.start(cmd, [self, target](const remote::MathOutcome* out, const std::string& error) {
            if (!self) return;
            self->busy_ = false;
            if (!out) {
                self->showStatus(QString::fromUtf8(error.c_str()).section(QLatin1Char('\n'), 0, 0), true);
                self->runButton_->setEnabled(self->valid_);
                return;
            }
            self->made_ = tr("Made %1: %2").arg(target, QString::fromStdString(out->summary));
            for (const std::string& n : out->notes) self->made_ += QStringLiteral("\n") + QString::fromStdString(n);
            self->check();   // the next run's free name, under what was made
        });
    } catch (const std::exception& e) {
        busy_ = false;
        showStatus(QString::fromUtf8(e.what()).section(QLatin1Char('\n'), 0, 0), true);
        runButton_->setEnabled(valid_);
        return;
    }
    const QString text = edit_->expression().trimmed();
    history_.removeAll(text);
    history_.prepend(text);
    while (history_.size() > kHistorySize) history_.removeLast();
    QSettings().setValue(QLatin1String(kHistoryKey), history_);
    historyIndex_ = -1;
}

void ImageMathPanel::load(const QString& expression, const std::map<QString, QString>& bindings,
                          const QString& output, bool float64, bool recompute) {
    bindings_ = bindings;
    inputs_->setProperty("fvKey", QString());   // rebuild the combos with these bindings
    type_->setCurrentIndex(float64 ? 1 : 0);
    recompute_->setChecked(recompute);
    output_->setText(output);
    edit_->setExpression(expression);
    edit_->setFocus();
}

void ImageMathPanel::stepHistory(int step) {
    if (history_.isEmpty()) return;
    if (historyIndex_ < 0) {
        if (step > 0) return;
        draft_ = edit_->expression();
    }
    const int next = historyIndex_ - step;   // Up (-1) goes back in time: a higher index
    if (next < 0) {
        historyIndex_ = -1;
        edit_->setExpression(draft_);
        return;
    }
    historyIndex_ = std::min(next, static_cast<int>(history_.size()) - 1);
    edit_->setExpression(history_[historyIndex_]);
}

// --- Recipes -------------------------------------------------------------------

std::vector<ImageMathPanel::Recipe> ImageMathPanel::recipes() const {
    std::vector<Recipe> out;
    const QJsonArray a = QJsonDocument::fromJson(QSettings().value(QLatin1String(kRecipesKey)).toByteArray()).array();
    for (const QJsonValue& v : a) {
        const QJsonObject o = v.toObject();
        Recipe r;
        r.name = o.value(QLatin1String("name")).toString();
        r.expression = o.value(QLatin1String("expression")).toString();
        r.description = o.value(QLatin1String("description")).toString();
        r.float64 = o.value(QLatin1String("float64")).toBool();
        const QJsonObject labels = o.value(QLatin1String("labels")).toObject();
        for (auto it = labels.begin(); it != labels.end(); ++it) r.labels[it.key()] = it.value().toString();
        if (!r.name.isEmpty() && !r.expression.isEmpty()) out.push_back(r);
    }
    return out;
}

void ImageMathPanel::storeRecipes(const std::vector<Recipe>& recipes) {
    QJsonArray a;
    for (const Recipe& r : recipes) {
        QJsonObject labels;
        for (const auto& [k, v] : r.labels) labels.insert(k, v);
        a.append(QJsonObject{{QStringLiteral("name"), r.name},
                             {QStringLiteral("expression"), r.expression},
                             {QStringLiteral("description"), r.description},
                             {QStringLiteral("labels"), labels},
                             {QStringLiteral("float64"), r.float64}});
    }
    QSettings().setValue(QLatin1String(kRecipesKey), QJsonDocument(a).toJson(QJsonDocument::Compact));
}

void ImageMathPanel::loadRecipe(const Recipe& recipe) {
    for (const auto& [label, description] : recipe.labels) descriptions_[label] = description;
    type_->setCurrentIndex(recipe.float64 ? 1 : 0);
    inputs_->setProperty("fvKey", QString());   // show the descriptions
    edit_->setExpression(recipe.expression);
    edit_->setFocus();
}

void ImageMathPanel::saveRecipe() {
    const QString expression = edit_->expression().trimmed();
    if (expression.isEmpty()) return;
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Save as Recipe"));
    auto* name = new QLineEdit(&dialog);
    auto* description = new QLineEdit(&dialog);
    description->setPlaceholderText(tr("what it computes, e.g. the difference of two flats"));
    auto* form = new QFormLayout(&dialog);
    form->addRow(tr("Expression:"), new QLabel(expression.toHtmlEscaped(), &dialog));
    form->addRow(tr("Name:"), name);
    form->addRow(tr("Description:"), description);
    form->addRow(new QLabel(tr("The inputs' descriptions come from the panel's table."), &dialog));
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || name->text().trimmed().isEmpty()) return;
    Recipe r;
    r.name = name->text().trimmed();
    r.expression = expression;
    r.description = description->text().trimmed();
    r.float64 = type_->currentIndex() == 1;
    for (const QString& label : labels_) {
        const auto d = descriptions_.find(label);
        r.labels[label] = d != descriptions_.end() ? d->second : QString();
    }
    std::vector<Recipe> all = recipes();
    std::erase_if(all, [&](const Recipe& x) { return x.name == r.name; });
    all.push_back(r);
    std::sort(all.begin(), all.end(), [](const Recipe& a, const Recipe& b) { return a.name.localeAwareCompare(b.name) < 0; });
    storeRecipes(all);
}

void ImageMathPanel::fillMenu() {
    menu_->clear();
    const std::vector<Recipe> all = recipes();
    if (all.empty()) menu_->addAction(tr("No recipes yet"))->setEnabled(false);
    for (const Recipe& r : all) {
        QAction* a = menu_->addAction(r.name, this, [this, r] { loadRecipe(r); });
        a->setToolTip(r.expression + (r.description.isEmpty() ? QString() : QStringLiteral(" — ") + r.description));
    }
    menu_->setToolTipsVisible(true);
    menu_->addSeparator();
    QAction* save = menu_->addAction(tr("Save as Recipe…"), this, &ImageMathPanel::saveRecipe);
    save->setEnabled(!edit_->expression().trimmed().isEmpty());
    if (!all.empty()) {
        QMenu* remove = menu_->addMenu(tr("Delete Recipe"));
        for (const Recipe& r : all)
            remove->addAction(r.name, this, [this, name = r.name] {
                std::vector<Recipe> rest = recipes();
                std::erase_if(rest, [&](const Recipe& x) { return x.name == name; });
                storeRecipes(rest);
            });
    }
    menu_->addSeparator();
    QMenu* history = menu_->addMenu(tr("History"));
    history->setEnabled(!history_.isEmpty());
    for (const QString& h : history_) history->addAction(h, this, [this, h] { edit_->setExpression(h); });
    menu_->addAction(tr("Function Reference"), QKeySequence(Qt::Key_F1), this, &ImageMathPanel::showReference);
}

void ImageMathPanel::showReference() {
    if (reference_) {
        reference_->raise();
        reference_->activateWindow();
        return;
    }
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Image Math Functions"));
    auto* browser = new QTextBrowser(dialog);
    QString html = tr("<h3>Inputs</h3><p>Image names (<code>flat1</code>), <code>`any name`</code> in backquotes, "
                      "or labels bound in the panel (<code>A</code>). <code>flat1.EXPTIME</code> is a header value: "
                      "the layer's header, then its file's primary header. <code>flat1['AMPE']</code> is one layer of "
                      "a mosaic, by its name or profile label. Mosaics are computed layer by layer, "
                      "matched by name, then label, then position; a one-layer input applies to every layer.</p>"
                      "<h3>Operators</h3><p><code>+ - * / // % **</code> (also <code>^</code>), comparisons "
                      "<code>== != &lt; &lt;= &gt; &gt;=</code> giving 1 or 0, and <code>&amp; | ~</code> "
                      "(or <code>and or not</code>), which bind below comparisons.</p>"
                      "<h3>Reductions</h3><p>Without <code>axis</code>: one value for the image. "
                      "<code>axis=1</code> (or <code>'x'</code>) one per row, <code>axis=0</code> (or <code>'y'</code>) "
                      "one per column, <code>'plane'</code> one per pixel across a cube's planes. The reduced axis "
                      "stays with size 1, so <code>raw - mean(raw, axis=1)</code> subtracts each row's mean.</p>"
                      "<h3>Functions</h3><table cellspacing='4'>");
    for (const math::FunctionInfo& f : math::functions())
        html += QStringLiteral("<tr><td><code>%1</code></td><td>%2</td></tr>")
                    .arg(QString::fromStdString(f.signature).toHtmlEscaped(), QString::fromStdString(f.help).toHtmlEscaped());
    html += tr("</table><h3>Constants</h3><p><code>nan inf pi</code></p>");
    browser->setHtml(html);
    auto* layout = new QVBoxLayout(dialog);
    layout->addWidget(browser);
    dialog->resize(620, 640);
    reference_ = dialog;
    dialog->show();
}

} // namespace fv::app
