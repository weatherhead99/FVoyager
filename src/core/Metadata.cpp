#include "fv/core/Metadata.h"

#include <algorithm>
#include <charconv>

namespace fv {

void Metadata::append(MetadataRecord record) {
    records_.push_back(std::move(record));
}

const MetadataRecord* Metadata::find(std::string_view key) const {
    auto it = std::find_if(records_.begin(), records_.end(),
                           [key](const MetadataRecord& r) { return r.key == key; });
    return it == records_.end() ? nullptr : &*it;
}

std::optional<std::string> Metadata::value(std::string_view key) const {
    if (const MetadataRecord* r = find(key)) return r->value;
    return std::nullopt;
}

std::optional<double> Metadata::number(std::string_view key) const {
    const MetadataRecord* r = find(key);
    if (!r) return std::nullopt;

    std::string text = r->value;
    // Trim, and accept Fortran-style 'D' exponents (1.0D+03).
    const auto first = text.find_first_not_of(' ');
    if (first == std::string::npos) return std::nullopt;
    const auto last = text.find_last_not_of(' ');
    text = text.substr(first, last - first + 1);
    std::replace(text.begin(), text.end(), 'D', 'E');
    std::replace(text.begin(), text.end(), 'd', 'e');
    if (!text.empty() && text.front() == '+') text.erase(0, 1);   // from_chars rejects '+'

    double result = 0.0;
    const char* begin = text.data();
    const char* end = begin + text.size();
    auto [ptr, ec] = std::from_chars(begin, end, result);
    if (ec != std::errc{} || ptr != end) return std::nullopt;
    return result;
}

} // namespace fv
