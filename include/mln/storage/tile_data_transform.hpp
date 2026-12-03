#pragma once

#include <functional>
#include <optional>
#include <string>

namespace mln {

/// A process-wide hook on the tile blobs `MBTilesFileSource` reads from an MBTiles file.
///
/// It lets an application store tiles in a form the library does not read, such as encrypted
/// tiles, and convert each one as it is read. A stored blob that begins with the registered
/// prefix is passed to the callback before it is decompressed, and the blob the callback
/// returns takes its place: it may itself be compressed. Blobs that do not begin with the prefix
/// never reach the callback, so one MBTiles file can hold transformed and ordinary tiles.
///
/// A tile the callback returns nothing for is answered as a tile with no row in the file is,
/// with `Response::Error::Reason::NotFound`. A source with `oversampleMissingTiles` then draws a
/// coarser ancestor in its place.
class TileDataTransform {
public:
    /// Returns the blob to use in place of `blob`, or nothing when the tile cannot be provided.
    ///
    /// Called on the MBTiles file source's thread, one blob at a time. It must not wait on the
    /// thread that called `set`, and it should not throw: an exception is logged and read as
    /// nothing.
    using Callback = std::function<std::optional<std::string>(const std::string& blob)>;

    /// Passes every stored blob that begins with `prefix` through `callback`, replacing any
    /// transform set earlier. An empty `prefix` matches every blob. An empty `callback` removes
    /// the transform.
    ///
    /// Safe from any thread. A call to the replaced callback that is already running finishes.
    static void set(std::string prefix, Callback callback);

    /// `blob` after the transform: `blob` itself when no transform is set or `blob` does not
    /// begin with its prefix, and nothing when the callback returned nothing or threw.
    static std::optional<std::string> apply(std::string blob);
};

} // namespace mln
