// fv::ui::HduList: a tree when entries nest (HDF5 groups), a flat list for
// FITS; the displayed entry found at any depth. Offscreen.

#include "testing.h"
#include "fv/ui/HduList.h"

#include <QApplication>

using fv::io::ImageFileEntry;
using fv::io::EntryKind;

namespace {

ImageFileEntry entry(int index, std::string name, int parent, bool image) {
    ImageFileEntry e;
    e.index = index;
    e.extName = std::move(name);
    e.parent = parent;
    e.kind = image ? EntryKind::Image : EntryKind::Other;
    e.kindName = image ? "dataset" : "group";
    if (image) e.axes = {3, 2};
    return e;
}

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    using namespace fv::test;

    run("nested entries make a tree", [] {
        fv::ui::HduList list;
        list.setHdus({entry(0, "/", -1, false), entry(1, "/exposure", 0, false), entry(2, "/exposure/ccd5", 1, true),
                      entry(3, "/flat", 0, true)});
        FV_CHECK(list.rootIsDecorated());
        FV_CHECK(list.topLevelItemCount() == 1);
        QTreeWidgetItem* root = list.topLevelItem(0);
        FV_CHECK(root && root->text(1) == "/" && root->childCount() == 2);
        if (!root || root->childCount() < 2) return;
        FV_CHECK(root->child(0)->text(1) == "exposure" && root->child(1)->text(1) == "flat");
        QTreeWidgetItem* ccd = root->child(0)->child(0);
        FV_CHECK(ccd && ccd->text(1) == "ccd5" && root->child(0)->isExpanded());
        // The displayed entry, deep in the tree, is current and bold.
        list.setDisplayedHdu(2);
        FV_CHECK(list.currentItem() == ccd && ccd->font(1).bold());
        // Stepping goes by index, skipping groups.
        FV_CHECK(list.nextImageHdu(2, 1) == 3 && list.nextImageHdu(3, 1) == 2);
    });

    run("FITS stays flat", [] {
        fv::ui::HduList list;
        list.setHdus({entry(0, "", -1, false), entry(1, "AMPA", -1, true), entry(2, "AMPB", -1, true)});
        FV_CHECK(!list.rootIsDecorated() && list.topLevelItemCount() == 3);
        FV_CHECK(list.topLevelItem(1)->text(1) == "AMPA");
    });

    return fv::test::report();
}
