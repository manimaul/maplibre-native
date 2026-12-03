#include <mln/storage/tile_data_transform.hpp>

#include <mln/util/logging.hpp>

#include <exception>
#include <memory>
#include <mutex>
#include <utility>

namespace mln {

namespace {

struct Transform {
    std::string prefix;
    TileDataTransform::Callback callback;
};

std::mutex& transformMutex() {
    static std::mutex mutex;
    return mutex;
}

// The transform in effect, or null. Replaced whole, under `transformMutex`, so that `apply` can
// call the callback without holding the lock.
std::shared_ptr<const Transform>& currentTransform() {
    static std::shared_ptr<const Transform> transform;
    return transform;
}

} // namespace

void TileDataTransform::set(std::string prefix, Callback callback) {
    std::shared_ptr<const Transform> next;
    if (callback) {
        next = std::make_shared<const Transform>(Transform{std::move(prefix), std::move(callback)});
    }
    const std::scoped_lock lock(transformMutex());
    currentTransform().swap(next);
}

std::optional<std::string> TileDataTransform::apply(std::string blob) {
    std::shared_ptr<const Transform> transform;
    {
        const std::scoped_lock lock(transformMutex());
        transform = currentTransform();
    }
    if (!transform || !blob.starts_with(transform->prefix)) {
        return blob;
    }
    try {
        return transform->callback(blob);
    } catch (const std::exception& e) {
        Log::Error(Event::Database, std::string("Tile data transform threw: ") + e.what());
    } catch (...) {
        Log::Error(Event::Database, "Tile data transform threw");
    }
    return std::nullopt;
}

} // namespace mln
