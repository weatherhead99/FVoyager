#include "fv/core/io/FileCache.h"

#include <algorithm>
#include <cctype>
#include <list>
#include <system_error>
#include <unordered_map>

namespace fv::io {

namespace fs = std::filesystem;

struct FileCache::Entry {
    std::recursive_mutex lock;          // one reader at a time
    std::unique_ptr<ImageFile> file;    // guarded by `lock`
    std::string path;
    std::uintmax_t size = 0;
    fs::file_time_type modified{};
    std::size_t bytes = 0;
};

struct FileCache::Impl {
    std::list<std::shared_ptr<Entry>> lru;   // most recent first
    std::unordered_map<std::string, std::list<std::shared_ptr<Entry>>::iterator> byPath;
    std::size_t maxFiles = 16;
    std::size_t maxBytes = std::size_t(1) << 30;
    std::size_t bytes = 0;
    std::uint64_t hits = 0;
};

namespace {
struct Stamp {
    std::uintmax_t size = 0;
    fs::file_time_type modified{};
    bool ok = false;
};

Stamp stampOf(const std::string& path) {
    Stamp s;
    std::error_code a, b;
    s.size = fs::file_size(fs::path(path), a);
    s.modified = fs::last_write_time(fs::path(path), b);
    s.ok = !a && !b;
    return s;
}

bool gzipped(const std::string& path) {
    if (path.size() < 3) return false;
    std::string tail = path.substr(path.size() - 3);
    std::transform(tail.begin(), tail.end(), tail.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return tail == ".gz";
}
} // namespace

FileCache::Lease::Lease(Lease&& o) noexcept = default;
FileCache::Lease& FileCache::Lease::operator=(Lease&& o) noexcept {
    if (this != &o) {
        lock_ = std::unique_lock<std::recursive_mutex>();   // release ours before taking theirs
        entry_.reset();
        entry_ = std::move(o.entry_);
        lock_ = std::move(o.lock_);
        file_ = o.file_;
        o.file_ = nullptr;
    }
    return *this;
}
FileCache::Lease::~Lease() {
    lock_ = std::unique_lock<std::recursive_mutex>();   // unlock before the entry may go
}

FileCache& FileCache::shared() {
    static FileCache* cache = new FileCache;   // never destroyed: readers may run at exit
    return *cache;
}

FileCache::FileCache() : impl_(std::make_unique<Impl>()) {}
FileCache::~FileCache() = default;

std::size_t FileCache::estimatedBytes(const ImageFile& file) {
    if (!gzipped(file.path())) return 0;
    std::size_t total = 0;
    for (const ImageFileEntry& e : file.hdus()) {
        if (e.axes.empty()) continue;
        std::size_t n = std::size_t(std::max(1, std::abs(e.bitpix)) / 8);
        for (long long a : e.axes) n *= static_cast<std::size_t>(std::max(0LL, a));
        total += n;
    }
    return total;
}

FileCache::Lease FileCache::open(const std::string& path) {
    const Stamp stamp = stampOf(path);
    std::shared_ptr<Entry> entry;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        const auto it = impl_->byPath.find(path);
        if (it != impl_->byPath.end()) {
            entry = *it->second;
            impl_->lru.splice(impl_->lru.begin(), impl_->lru, it->second);   // most recent
            if (stamp.ok && (entry->size != stamp.size || entry->modified != stamp.modified)) {
                // Changed on disk: a new entry; readers of the old one finish with it.
                impl_->bytes -= entry->bytes;
                impl_->lru.erase(impl_->byPath[path]);
                impl_->byPath.erase(path);
                entry.reset();
            } else {
                ++impl_->hits;
            }
        }
        if (!entry) {
            entry = std::make_shared<Entry>();
            entry->path = path;
            entry->size = stamp.size;
            entry->modified = stamp.modified;
            impl_->lru.push_front(entry);
            impl_->byPath[path] = impl_->lru.begin();
        }
    }
    Lease lease;
    lease.entry_ = entry;
    lease.lock_ = std::unique_lock<std::recursive_mutex>(entry->lock);
    if (!entry->file) {
        try {
            entry->file = openImageFile(path);
        } catch (...) {
            lease.lock_ = std::unique_lock<std::recursive_mutex>();
            std::lock_guard<std::mutex> guard(mutex_);
            const auto it = impl_->byPath.find(path);
            if (it != impl_->byPath.end() && *it->second == entry) {
                impl_->lru.erase(it->second);
                impl_->byPath.erase(it);
            }
            throw;
        }
        const std::size_t bytes = estimatedBytes(*entry->file);
        std::lock_guard<std::mutex> guard(mutex_);
        entry->bytes = bytes;
        if (impl_->byPath.count(path) && *impl_->byPath[path] == entry) impl_->bytes += bytes;
        trim();
    }
    lease.file_ = entry->file.get();
    return lease;
}

void FileCache::trim() {
    // Oldest first, skipping files someone holds (they go once released and
    // the cache trims again); the newest always stays.
    auto it = impl_->lru.end();
    while ((impl_->lru.size() > impl_->maxFiles || impl_->bytes > impl_->maxBytes) && it != impl_->lru.begin()) {
        --it;
        if (it == impl_->lru.begin()) break;
        const std::shared_ptr<Entry>& e = *it;
        std::unique_lock<std::recursive_mutex> held(e->lock, std::try_to_lock);
        if (!held) continue;   // in use
        held.unlock();
        impl_->bytes -= e->bytes;
        impl_->byPath.erase(e->path);
        it = impl_->lru.erase(it);   // the entry closes when the last lease ends
    }
}

void FileCache::forget(const std::string& path) {
    std::lock_guard<std::mutex> guard(mutex_);
    const auto it = impl_->byPath.find(path);
    if (it == impl_->byPath.end()) return;
    impl_->bytes -= (*it->second)->bytes;
    impl_->lru.erase(it->second);
    impl_->byPath.erase(it);
}

void FileCache::clear() {
    std::lock_guard<std::mutex> guard(mutex_);
    impl_->lru.clear();
    impl_->byPath.clear();
    impl_->bytes = 0;
}

void FileCache::setLimits(std::size_t files, std::size_t bytes) {
    std::lock_guard<std::mutex> guard(mutex_);
    impl_->maxFiles = std::max<std::size_t>(1, files);
    impl_->maxBytes = bytes;
    trim();
}

std::size_t FileCache::openFiles() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return impl_->lru.size();
}

std::size_t FileCache::heldBytes() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return impl_->bytes;
}

std::uint64_t FileCache::hits() const {
    std::lock_guard<std::mutex> guard(mutex_);
    return impl_->hits;
}

} // namespace fv::io
