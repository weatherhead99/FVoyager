#pragma once

#include "fv/core/Metadata.h"
#include "fv/ui/export.h"

#include <QTableWidget>

namespace fv::ui {

/// Read-only table of metadata records (FITS header cards): key, value,
/// comment.
class FV_UI_EXPORT MetadataTable : public QTableWidget {
    Q_OBJECT

public:
    explicit MetadataTable(QWidget* parent = nullptr);

    void setMetadata(const fv::Metadata& metadata);
};

} // namespace fv::ui
