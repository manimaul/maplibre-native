#include <mln/storage/mbtiles_file_source.hpp>
#include <mln/storage/resource.hpp>
#include <mln/storage/resource_options.hpp>
#include <mln/storage/tile_data_transform.hpp>
#include <mln/util/compression.hpp>
#include <mln/util/run_loop.hpp>

#include <atomic>
#include <filesystem>
#include <stdexcept>

#include <gtest/gtest.h>

using namespace mln;

namespace {

// The first bytes of every tile in the fixture, which holds PNG tiles.
const std::string pngPrefix = "\x89PNG";

// The transform is process-wide: each test that sets one removes it on the way out.
struct TransformGuard {
    TransformGuard(std::string prefix, TileDataTransform::Callback callback) {
        TileDataTransform::set(std::move(prefix), std::move(callback));
    }
    ~TransformGuard() { TileDataTransform::set({}, {}); }
};

// The response of the MBTiles file source for tile 0/0/0 of the fixture.
Response requestFixtureTile() {
    util::RunLoop loop;
    MBTilesFileSource mbtiles(ResourceOptions::Default(), ClientOptions());

    const auto path = std::filesystem::current_path() / "test/fixtures/storage/mbtiles/geography-class-png.mbtiles";
    Response response;
    std::unique_ptr<AsyncRequest> req = mbtiles.request(
        Resource::tile("mbtiles://" + path.string() + "?file={z}/{x}/{y}.png", 1.0, 0, 0, 0, Tileset::Scheme::XYZ),
        [&](Response res) {
            req.reset();
            response = res;
            loop.stop();
        });
    loop.run();
    return response;
}

} // namespace

TEST(TileDataTransform, WithoutATransformABlobIsItself) {
    EXPECT_EQ(std::optional<std::string>("MXT1 blob"), TileDataTransform::apply("MXT1 blob"));
}

TEST(TileDataTransform, OnlyABlobWithThePrefixReachesTheCallback) {
    std::atomic<int> calls{0};
    const TransformGuard guard("MXT1", [&](const std::string& blob) {
        ++calls;
        return std::optional<std::string>("opened " + blob);
    });

    EXPECT_EQ(std::optional<std::string>("opened MXT1 blob"), TileDataTransform::apply("MXT1 blob"));
    EXPECT_EQ(1, calls);

    EXPECT_EQ(std::optional<std::string>("MXT2 blob"), TileDataTransform::apply("MXT2 blob"));
    EXPECT_EQ(std::optional<std::string>("MXT"), TileDataTransform::apply("MXT"));
    EXPECT_EQ(std::optional<std::string>(""), TileDataTransform::apply(""));
    EXPECT_EQ(1, calls);
}

TEST(TileDataTransform, AnEmptyPrefixMatchesEveryBlob) {
    const TransformGuard guard("", [](const std::string&) { return std::optional<std::string>("replaced"); });

    EXPECT_EQ(std::optional<std::string>("replaced"), TileDataTransform::apply("anything"));
    EXPECT_EQ(std::optional<std::string>("replaced"), TileDataTransform::apply(""));
}

TEST(TileDataTransform, ACallbackThatReturnsNothingOrThrowsGivesNothing) {
    {
        const TransformGuard guard("MXT1", [](const std::string&) { return std::optional<std::string>(); });
        EXPECT_EQ(std::nullopt, TileDataTransform::apply("MXT1 blob"));
    }
    {
        const TransformGuard guard(
            "MXT1", [](const std::string&) -> std::optional<std::string> { throw std::runtime_error("no key"); });
        EXPECT_EQ(std::nullopt, TileDataTransform::apply("MXT1 blob"));
    }
}

TEST(TileDataTransform, AnEmptyCallbackRemovesTheTransform) {
    TileDataTransform::set("MXT1", [](const std::string&) { return std::optional<std::string>("replaced"); });
    TileDataTransform::set("MXT1", {});

    EXPECT_EQ(std::optional<std::string>("MXT1 blob"), TileDataTransform::apply("MXT1 blob"));
}

TEST(TileDataTransform, SettingATransformReplacesTheOneBefore) {
    TileDataTransform::set("MXT1", [](const std::string&) { return std::optional<std::string>("first"); });
    const TransformGuard guard("MXT2", [](const std::string&) { return std::optional<std::string>("second"); });

    EXPECT_EQ(std::optional<std::string>("MXT1 blob"), TileDataTransform::apply("MXT1 blob"));
    EXPECT_EQ(std::optional<std::string>("second"), TileDataTransform::apply("MXT2 blob"));
}

TEST(TileDataTransform, MBTilesTileWithThePrefixIsReplaced) {
    std::atomic<int> calls{0};
    std::string seen;
    const TransformGuard guard(pngPrefix, [&](const std::string& blob) {
        ++calls;
        seen = blob;
        return std::optional<std::string>("replaced");
    });

    const Response res = requestFixtureTile();

    EXPECT_EQ(nullptr, res.error);
    EXPECT_FALSE(res.noContent);
    ASSERT_TRUE(res.data.get());
    EXPECT_EQ("replaced", *res.data);
    EXPECT_TRUE(res.etag);
    EXPECT_EQ(1, calls);
    EXPECT_TRUE(seen.starts_with(pngPrefix));
}

// The callback's blob stands where the stored blob stood, so a compressed one is decompressed.
TEST(TileDataTransform, MBTilesReplacementIsDecompressed) {
    const TransformGuard guard(
        pngPrefix, [](const std::string&) { return std::optional<std::string>(util::compress("tile body")); });

    const Response res = requestFixtureTile();

    EXPECT_EQ(nullptr, res.error);
    ASSERT_TRUE(res.data.get());
    EXPECT_EQ("tile body", *res.data);
}

TEST(TileDataTransform, MBTilesTileWithoutThePrefixIsUntouched) {
    const Response plain = requestFixtureTile();
    ASSERT_TRUE(plain.data.get());
    ASSERT_TRUE(plain.data->starts_with(pngPrefix));

    std::atomic<int> calls{0};
    const TransformGuard guard("MXT1", [&](const std::string&) {
        ++calls;
        return std::optional<std::string>("replaced");
    });

    const Response res = requestFixtureTile();

    EXPECT_EQ(nullptr, res.error);
    EXPECT_FALSE(res.noContent);
    ASSERT_TRUE(res.data.get());
    EXPECT_EQ(*plain.data, *res.data);
    EXPECT_EQ(0, calls);
}

// A tile the callback does not provide is a tile with no row: `NotFound`, no data, and no etag
// for a later request to be answered "not modified" from.
TEST(TileDataTransform, MBTilesTileTheCallbackDoesNotProvideIsNotFound) {
    const TransformGuard guard(pngPrefix, [](const std::string&) { return std::optional<std::string>(); });

    const Response res = requestFixtureTile();

    ASSERT_NE(nullptr, res.error);
    EXPECT_EQ(Response::Error::Reason::NotFound, res.error->reason);
    EXPECT_FALSE(res.data.get());
    EXPECT_TRUE(res.noContent);
    EXPECT_FALSE(res.etag);
}
