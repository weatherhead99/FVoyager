#pragma once

#include "fv/core/export.h"
#include "fv/core/io/ImageFile.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>

namespace fv::io {

/// A bounded set of open image files, shared by everything that reads them
/// (docs/DESIGN.md, milestone 7): a file opened once stays open for the next
/// reader, so a gzipped FITS file is decompressed once, not on every HDU
/// switch. Least recently used files are closed beyond a count and a memory
/// budget (what a compressed file holds decompressed). A file changed on
/// disk since it was opened (size or modification time) is opened afresh.
///
/// One reader at a time per file: a Lease holds the file's lock, as the
/// readers (cfitsio, HDF5) are not thread-safe on one handle. Different
/// files can be read on different threads at once. A thread may take a
/// second lease on a file it already holds.
class FV_CORE_EXPORT FileCache {
    struct Entry;

public:
    /// Exclusive use of an open file while it lives.
    class FV_CORE_EXPORT Lease {
    public:
        Lease() = default;
        Lease(Lease&&) noexcept;
        Lease& operator=(Lease&&) noexcept;
        ~Lease();

        ImageFile& operator*() const { return *file_; }
        ImageFile* operator->() const { return file_; }
        ImageFile* get() const { return file_; }
        explicit operator bool() const { return file_ != nullptr; }

    private:
        friend class FileCache;
        std::shared_ptr<Entry> entry_;
        std::unique_lock<std::recursive_mutex> lock_;
        ImageFile* file_ = nullptr;
    };

    /// The cache everything in the process shares.
    static FileCache& shared();

    FileCache();
    ~FileCache();
    FileCache(const FileCache&) = delete;
    FileCache& operator=(const FileCache&) = delete;

    /// Opens `path` (io::openImageFile), or hands out the open file; throws
    /// what openImageFile throws. Blocks while another thread holds it.
    Lease open(const std::string& path);

    /// Closes `path` once nobody holds it (and forgets it now).
    void forget(const std::string& path);
    void clear();

    /// At most `files` open files and about `bytes` held decompressed in
    /// memory (defaults: 16 files, 1 GiB).
    void setLimits(std::size_t files, std::size_t bytes);
    std::size_t openFiles() const;
    std::size_t heldBytes() const;
    /// How many opens were served without opening the file (for tests).
    std::uint64_t hits() const;

    /// What an open file holds in memory: the uncompressed size of a
    /// gzip-compressed FITS file's HDUs (cfitsio decompresses it whole),
    /// else 0 (data is read from disk as it is asked for).
    static std::size_t estimatedBytes(const ImageFile& file);

private:
    void trim();   // with mutex_ held

    mutable std::mutex mutex_;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::io
