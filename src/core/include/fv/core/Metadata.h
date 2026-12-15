#pragma once

#include "fv/core/export.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

/// One metadata entry: a FITS header card, an HDF5 attribute, or a value sent
/// over the API. COMMENT/HISTORY-style records have an empty value and carry
/// their text in `comment`.
struct MetadataRecord {
    std::string key;
    std::string value;     ///< Unquoted value text ('' un-escaped for FITS strings)
    std::string comment;
};

/// Ordered list of metadata records. Order is preserved because it matters
/// for FITS headers (COMMENT/HISTORY, CONTINUE).
class FV_CORE_EXPORT Metadata {
public:
    void append(MetadataRecord record);

    const std::vector<MetadataRecord>& records() const { return records_; }
    std::size_t size() const { return records_.size(); }
    bool empty() const { return records_.empty(); }

    /// First record with this key (exact match), or nullptr.
    const MetadataRecord* find(std::string_view key) const;

    std::optional<std::string> value(std::string_view key) const;

    /// Value parsed as a number (locale independent; accepts the FITS 'D'
    /// exponent). nullopt if absent or not numeric.
    std::optional<double> number(std::string_view key) const;

private:
    std::vector<MetadataRecord> records_;
};

} // namespace fv
