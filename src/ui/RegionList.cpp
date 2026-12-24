#include "fv/ui/RegionList.h"

#include <QBrush>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QFont>
#include <QPalette>
#include <QHeaderView>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QSignalBlocker>
#include <QStringList>

#include "fv/core/Roi.h"
#include "fv/ui/RegionStyleMenu.h"

#include <algorithm>
#include <utility>

namespace fv::ui {

namespace {

enum Column { Name, Description, Source, ColumnCount };

QIcon swatch(const fv::Region& region) { return regionSwatch(region.style); }

constexpr int kMaxTooltipLines = 20;

} // namespace

RegionList::RegionList(QWidget* parent) : QTreeWidget(parent) {
    setColumnCount(ColumnCount);
    setHeaderLabels({tr("Region"), tr("Section"), tr("Source")});
    setRootIsDecorated(false);
    setUniformRowHeights(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    setToolTip(tr("Tick regions to outline them on the image.\n"
                  "Dashed: sections in another coordinate frame (e.g. DETSEC, the detector),\n"
                  "drawn in this image's pixels for reference."));

    connect(this, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item, int) {
        const auto row = static_cast<std::size_t>(indexOfTopLevelItem(item));
        if (row < names_.size()) chooseColor(row);
    });
    connect(this, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* item, int column) {
        if (column != Name) return;
        const auto row = static_cast<std::size_t>(indexOfTopLevelItem(item));
        if (row >= names_.size()) return;
        // Partially checked (mixed) rows become fully on when clicked.
        setVisible(names_[row], item->checkState(Name) != Qt::Unchecked);
    });
}

void RegionList::setRegions(std::vector<fv::Region> regions) {
    regions_ = std::move(regions);
    originalStyles_.clear();
    for (fv::Region& r : regions_) {
        const auto chosen = chosenVisibility_.find(r.name);
        if (chosen != chosenVisibility_.end()) r.visible = chosen->second;
        originalStyles_.push_back(r.style);
    }
    applyStyles();
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::replaceRegions(const std::string& source, std::vector<fv::Region> regions) {
    std::vector<fv::Region> kept;
    std::vector<fv::RegionStyle> styles;
    for (std::size_t i = 0; i < regions_.size(); ++i) {
        if (regions_[i].source == source) continue;
        kept.push_back(std::move(regions_[i]));
        styles.push_back(originalStyles_[i]);
    }
    for (fv::Region& r : regions) {
        const auto chosen = chosenVisibility_.find(r.name);
        if (chosen != chosenVisibility_.end()) r.visible = chosen->second;
        styles.push_back(r.style);
        kept.push_back(std::move(r));
    }
    regions_ = std::move(kept);
    originalStyles_ = std::move(styles);
    applyStyles();
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::setTrims(std::vector<fv::Trim> trims) {
    if (trims == trims_) return;
    trims_ = std::move(trims);
    rebuild();
}

void RegionList::rebuild() {
    const QSignalBlocker blocker(this);
    clear();
    names_.clear();
    for (const fv::Region& r : regions_)
        if (std::find(names_.begin(), names_.end(), r.name) == names_.end()) names_.push_back(r.name);

    for (const std::string& name : names_) {
        std::size_t count = 0;
        std::size_t shown = 0;
        const fv::Region* first = nullptr;
        QStringList descriptions;
        for (const fv::Region& r : regions_) {
            if (r.name != name) continue;
            if (!first) first = &r;
            ++count;
            if (r.visible) ++shown;
            if (descriptions.size() < kMaxTooltipLines) descriptions << QString::fromStdString(r.description);
        }
        if (count > static_cast<std::size_t>(kMaxTooltipLines)) descriptions << tr("… %1 more").arg(count - kMaxTooltipLines);

        auto* item = new QTreeWidgetItem(this);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(Name, shown == 0 ? Qt::Unchecked : shown == count ? Qt::Checked : Qt::PartiallyChecked);
        item->setIcon(Name, swatch(*first));
        QString label = QString::fromStdString(name);
        for (const fv::Trim& t : trims_)
            if (t.region == name) {
                label += t.mode == fv::TrimMode::ShowOnly ? tr("  (shown only)") : tr("  (trimmed off)");
                QFont italic = item->font(Name);
                italic.setItalic(true);
                item->setFont(Name, italic);
            }
        item->setText(Name, label);
        item->setText(Description, count == 1 ? QString::fromStdString(first->description) : tr("%1 regions").arg(count));
        item->setText(Source, QString::fromStdString(first->source));
        item->setToolTip(Description, descriptions.join(QLatin1Char('\n')));
    }

    // Unreadable sections: one greyed row per keyword (after the regions,
    // so row indices of names_ stay valid), not checkable.
    std::vector<std::string> keywords;
    for (const auto& u : unreadable_)
        if (std::find(keywords.begin(), keywords.end(), u.keyword) == keywords.end()) keywords.push_back(u.keyword);
    const QBrush grey = palette().brush(QPalette::Disabled, QPalette::Text);
    for (const std::string& keyword : keywords) {
        QStringList lines;
        std::size_t count = 0;
        const fv::io::UnreadableSection* first = nullptr;
        for (const auto& u : unreadable_) {
            if (u.keyword != keyword) continue;
            if (!first) first = &u;
            ++count;
            if (lines.size() < kMaxTooltipLines) {
                const QString where = u.layer.empty() ? QString() : QString::fromStdString(u.layer) + QStringLiteral(": ");
                lines << tr("%1%2 = '%3' %4.")
                             .arg(where, QString::fromStdString(u.keyword), QString::fromStdString(u.value),
                                  QString::fromStdString(u.reason));
            }
        }
        if (count > static_cast<std::size_t>(kMaxTooltipLines)) lines << tr("… %1 more").arg(count - kMaxTooltipLines);
        const QString tip = tr("Not drawn: this is not a standard FITS image section [x1:x2,y1:y2] "
                               "(1-based, inclusive, x first).\n%1")
                                .arg(lines.join(QLatin1Char('\n')));

        auto* item = new QTreeWidgetItem(this);
        item->setFlags(Qt::ItemIsEnabled);   // no checkbox: nothing to show
        item->setText(Name, QString::fromStdString(keyword));
        item->setText(Description,
                      count == 1 ? QString::fromStdString(first->value) : tr("%1 sections").arg(count));
        item->setText(Source, tr("header (unreadable)"));
        for (int c = 0; c < ColumnCount; ++c) {
            item->setForeground(c, grey);
            item->setToolTip(c, tip);
        }
        QFont font = item->font(Name);
        font.setItalic(true);
        for (int c = 0; c < ColumnCount; ++c) item->setFont(c, font);
    }
}

void RegionList::setUnreadableSections(std::vector<fv::io::UnreadableSection> sections) {
    unreadable_ = std::move(sections);
    rebuild();
}

void RegionList::setVisible(const std::string& name, bool visible) {
    for (fv::Region& r : regions_)
        if (r.name == name) r.visible = visible;
    chosenVisibility_[name] = visible;
    // Update the row in place (this runs inside its itemChanged signal, so
    // it must not be deleted); a partially checked row becomes definite.
    const auto row = std::find(names_.begin(), names_.end(), name) - names_.begin();
    if (QTreeWidgetItem* item = topLevelItem(static_cast<int>(row))) {
        const QSignalBlocker blocker(this);
        item->setCheckState(Name, visible ? Qt::Checked : Qt::Unchecked);
    }
    emit regionsChanged(regions_);
}

void RegionList::setAllVisible(bool visible) {
    for (fv::Region& r : regions_) {
        r.visible = visible;
        chosenVisibility_[r.name] = visible;
    }
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::applyStyles() {
    for (std::size_t i = 0; i < regions_.size(); ++i) {
        fv::Region& r = regions_[i];
        if (r.source == fv::kRoiSource) continue;
        r.style = originalStyles_[i];
        const auto chosen = chosenStyle_.find(r.name);
        if (chosen == chosenStyle_.end()) continue;
        const StyleChoice& c = chosen->second;
        if (c.color) r.style.color = *c.color;
        if (c.line) r.style.line = *c.line;
        if (c.lineWidth) r.style.lineWidth = *c.lineWidth;
        if (c.fill) r.style.fill = *c.fill;
    }
}

void RegionList::chooseStyle(std::size_t row, const fv::RegionStyle& current, const fv::RegionStyle& style) {
    if (row >= names_.size()) return;
    const std::string name = names_[row];
    const auto first = std::find_if(regions_.begin(), regions_.end(), [&](const fv::Region& r) { return r.name == name; });
    if (first == regions_.end()) return;
    if (first->source == fv::kRoiSource) {
        emit roiStyleRequested(QString::fromStdString(name), style);
        return;
    }
    StyleChoice& c = chosenStyle_[name];
    if (!(style.color == current.color)) c.color = style.color;
    if (style.line != current.line) c.line = style.line;
    if (style.lineWidth != current.lineWidth) c.lineWidth = style.lineWidth;
    if (!(style.fill == current.fill)) c.fill = style.fill;
    applyStyles();
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::chooseColor(std::size_t row) {
    if (row >= names_.size()) return;
    const std::string name = names_[row];
    const auto first = std::find_if(regions_.begin(), regions_.end(), [&](const fv::Region& r) { return r.name == name; });
    if (first == regions_.end()) return;
    const fv::Rgba c = first->style.color;
    const QColor color = QColorDialog::getColor(QColor(c.r, c.g, c.b), this,
                                                tr("Colour of %1").arg(QString::fromStdString(name)));
    if (!color.isValid()) return;
    if (first->source == fv::kRoiSource) {
        emit roiColorRequested(QString::fromStdString(name), color);
        return;
    }
    chosenStyle_[name].color = fv::Rgba{static_cast<std::uint8_t>(color.red()), static_cast<std::uint8_t>(color.green()),
                                        static_cast<std::uint8_t>(color.blue()), 255};
    applyStyles();
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::resetStyle(const std::string& name) {
    chosenStyle_.erase(name);
    applyStyles();
    rebuild();
    emit regionsChanged(regions_);
}

void RegionList::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    // The row under the pointer (the event comes from the viewport).
    std::vector<fv::Region> rowRegions;
    QString rowName;
    std::size_t row = names_.size();
    if (QTreeWidgetItem* item = itemAt(event->pos())) {
        row = static_cast<std::size_t>(indexOfTopLevelItem(item));
        if (row < names_.size()) {
            rowName = QString::fromStdString(names_[row]);
            for (const fv::Region& r : regions_)
                if (r.name == names_[row] && r.source != fv::kRoiSource && r.isRoiShape()) rowRegions.push_back(r);
        }
    }
    if (!rowName.isEmpty()) {
        // Unrotated rectangles, circles and ellipses can be ROIs; only rectangles trim.
        bool rectangles = true, isRoi = false;
        for (const fv::Region& r : regions_) {
            if (r.name != names_[row]) continue;
            rectangles = rectangles && r.isAxisRectangle();
            isRoi = isRoi || r.source == fv::kRoiSource;
        }
        const QString text = rowRegions.size() > 1 ? tr("Convert “%1” to %2 ROIs").arg(rowName).arg(rowRegions.size())
                                                   : tr("Convert “%1” to ROI").arg(rowName);
        QAction* convert = menu.addAction(text, this, [this, rowRegions] { emit convertToRoisRequested(rowRegions); });
        convert->setEnabled(!rowRegions.empty());
        if (rowRegions.empty())
            convert->setToolTip(isRoi ? tr("Already an ROI")
                                      : tr("Only an unrotated rectangle, a circle or an ellipse can be an ROI"));
        menu.addAction(tr("Colour…"), this, [this, row] { chooseColor(row); });
        const std::string name = rowName.toStdString();
        const auto first =
            std::find_if(regions_.begin(), regions_.end(), [&](const fv::Region& r) { return r.name == name; });
        if (first != regions_.end()) {
            const fv::RegionStyle current = first->style;
            addRegionStyleMenus(
                menu, current, [this, row, current](const fv::RegionStyle& s) { chooseStyle(row, current, s); }, this);
        }
        if (chosenStyle_.count(name))
            menu.addAction(tr("Default Style"), this, [this, name] { resetStyle(name); })
                ->setToolTip(tr("Back to the region's own colour, line and no fill"));
        menu.addSeparator();
        // Trimming: regions drawn in another frame (dashed) do not say which
        // pixels to keep, and layer outlines go round what is shown already.
        const bool outlines = first != regions_.end() && first->source == fv::kLayerOutlinesSource;
        bool inFrame = false;
        for (const fv::Region& r : regions_)
            if (r.name == names_[row] && !r.style.dashed) inFrame = true;
        const auto has = [this, name](fv::TrimMode mode) {
            return std::find(trims_.begin(), trims_.end(), fv::Trim{mode, name}) != trims_.end();
        };
        QAction* only = menu.addAction(tr("Show Only “%1”").arg(rowName), this,
                                       [this, rowName] { emit trimRequested(rowName, fv::TrimMode::ShowOnly); });
        only->setCheckable(true);
        only->setChecked(has(fv::TrimMode::ShowOnly));
        only->setToolTip(tr("Crop the image (each layer of a mosaic) to this region, e.g. DATASEC: no prescan or overscan"));
        QAction* cut = menu.addAction(tr("Trim Off “%1”").arg(rowName), this,
                                      [this, rowName] { emit trimRequested(rowName, fv::TrimMode::Remove); });
        cut->setCheckable(true);
        cut->setChecked(has(fv::TrimMode::Remove));
        cut->setToolTip(tr("Cut this region off the edge of the image (each layer of a mosaic), e.g. BIASSEC"));
        if (outlines) {
            only->setVisible(false);
            cut->setVisible(false);
        } else if (!inFrame) {
            for (QAction* a : {only, cut}) {
                a->setEnabled(false);
                a->setToolTip(tr("This region is in another frame (e.g. the detector's), not this image's pixels"));
            }
        } else if (!rectangles) {
            for (QAction* a : {only, cut}) {
                a->setEnabled(false);
                a->setToolTip(tr("Only an unrotated rectangle can trim the image"));
            }
        }
        menu.addSeparator();
    }
    if (!trims_.empty()) {
        menu.addAction(tr("Undo Trimming"), this, [this] { emit trimsResetRequested(); })
            ->setToolTip(tr("Undo all Show Only and Trim Off steps: show each layer as it was"));
        menu.addSeparator();
    }
    menu.setToolTipsVisible(true);
    menu.addAction(tr("Show all"), this, [this] { setAllVisible(true); })->setEnabled(!regions_.empty());
    menu.addAction(tr("Hide all"), this, [this] { setAllVisible(false); })->setEnabled(!regions_.empty());
    menu.exec(event->globalPos());
}

} // namespace fv::ui
