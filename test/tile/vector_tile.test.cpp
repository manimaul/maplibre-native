#include <mln/test/util.hpp>
#include <mln/test/fake_file_source.hpp>
#include <mln/tile/vector_mvt_tile.hpp>
#include <mln/tile/vector_mvt_tile_data.hpp>
#include <mln/tile/tile_loader_impl.hpp>
#include <mln/storage/resource_options.hpp>

#include <mln/util/io.hpp>
#include <mln/util/run_loop.hpp>
#include <mln/map/transform.hpp>
#include <mln/style/style.hpp>
#include <mln/style/layers/symbol_layer.hpp>
#include <mln/style/layers/circle_layer.hpp>
#include <mln/style/layers/circle_layer_impl.hpp>
#include <mln/style/layers/circle_layer_properties.hpp>
#include <mln/renderer/tile_parameters.hpp>
#include <mln/renderer/buckets/symbol_bucket.hpp>
#include <mln/renderer/query.hpp>
#include <mln/geometry/feature_index.hpp>
#include <mln/annotation/annotation_manager.hpp>
#include <mln/renderer/image_manager.hpp>
#include <mln/test/vector_tile_test.hpp>
#include <mln/text/glyph_manager.hpp>

#include <memory>
#include "mln/tile/vector_mlt_tile_data.hpp"

using namespace mln;

TEST(VectorTile, setError) {
    VectorTileTest test;
    VectorMVTTile tile(OverscaledTileID(0, 0, 0), "source", test.tileParameters, test.tileset);
    tile.setError(std::make_exception_ptr(std::runtime_error("test")));
    EXPECT_FALSE(tile.isRenderable());
    EXPECT_TRUE(tile.isLoaded());
    EXPECT_TRUE(tile.isComplete());
}

TEST(VectorTile, onError) {
    VectorTileTest test;
    VectorMVTTile tile(OverscaledTileID(0, 0, 0), "source", test.tileParameters, test.tileset);
    tile.onError(std::make_exception_ptr(std::runtime_error("test")), 0);

    EXPECT_FALSE(tile.isRenderable());
    EXPECT_TRUE(tile.isLoaded());
    EXPECT_TRUE(tile.isComplete());
}

namespace {

// A geometry tile parses, and so completes, only once it has layers.
void setOneLayer(VectorTileTest& test, VectorMVTTile& tile) {
    style::CircleLayer layer("circle", "source");
    Immutable<style::LayerProperties> layerProperties = makeMutable<style::CircleLayerProperties>(
        staticImmutableCast<style::CircleLayer::Impl>(layer.baseImpl));
    tile.setLayers({layerProperties}, test.tileParameters.globalState);
}

} // namespace

TEST(VectorTile, MissingDataRendersBlankByDefault) {
    VectorTileTest test;
    VectorMVTTile tile(OverscaledTileID(0, 0, 0), "source", test.tileParameters, test.tileset);
    setOneLayer(test, tile);

    // `available = false` signals a genuinely missing (not merely empty)
    // tile resource, e.g. a sparse-tileset gap.
    tile.setData(nullptr, /*available=*/false);
    while (!tile.isComplete()) {
        test.loop.runOnce();
    }

    // Oversampling of missing tiles is disabled by default, so this preserves
    // the historical behavior of always rendering a blank tile.
    EXPECT_TRUE(tile.isRenderable());
}

TEST(VectorTile, MissingDataIsUnavailableWhenOversamplingEnabled) {
    VectorTileTest test;
    VectorMVTTile tile(OverscaledTileID(0, 0, 0), "source", test.tileParameters, test.tileset);
    setOneLayer(test, tile);

    tile.setUpdateParameters(
        {.minimumUpdateInterval = Duration::zero(), .isVolatile = false, .oversampleMissingTiles = true});
    tile.setData(nullptr, /*available=*/false);
    while (!tile.isComplete()) {
        test.loop.runOnce();
    }

    // With oversampling enabled, a missing tile becomes non-renderable so the
    // renderer can substitute a real, coarser ancestor tile instead.
    EXPECT_FALSE(tile.isRenderable());
}

TEST(VectorTile, EmptyDataStaysRenderableWhenOversamplingEnabled) {
    VectorTileTest test;
    VectorMVTTile tile(OverscaledTileID(0, 0, 0), "source", test.tileParameters, test.tileset);
    setOneLayer(test, tile);

    tile.setUpdateParameters(
        {.minimumUpdateInterval = Duration::zero(), .isVolatile = false, .oversampleMissingTiles = true});
    // `available` defaults to true: a tile that is present but legitimately
    // empty must still render blank even when oversampling is enabled.
    tile.setData(nullptr);
    while (!tile.isComplete()) {
        test.loop.runOnce();
    }

    EXPECT_TRUE(tile.isRenderable());
}

TEST(VectorTile, Issue8542) {
    VectorTileTest test;
    VectorMVTTile tile(OverscaledTileID(0, 0, 0), "source", test.tileParameters, test.tileset);

    // Query before data is set
    std::vector<Feature> result;
    tile.querySourceFeatures(result, {{{"layer"}}, {}}, nullptr);
}

TEST(VectorTileData, ParseResults) {
    VectorMVTTileData data(std::make_shared<std::string>(util::read_file("test/fixtures/map/issue12432/0-0-0.mvt")));

    std::vector<std::string> layerNames = data.layerNames();
    ASSERT_EQ(layerNames.size(), 2u);
    ASSERT_EQ(layerNames.at(0), "admin");
    ASSERT_EQ(layerNames.at(1), "water");

    ASSERT_FALSE(data.getLayer("invalid"));

    std::unique_ptr<GeometryTileLayer> layer = data.getLayer("admin");
    ASSERT_EQ(layer->getName(), "admin");
    ASSERT_EQ(layer->featureCount(), 17154u);

    ASSERT_THROW(layer->getFeature(17154u), std::out_of_range);

    std::unique_ptr<GeometryTileFeature> feature = layer->getFeature(0u);
    ASSERT_EQ(feature->getType(), mln::FeatureType::LineString);
    ASSERT_TRUE(feature->getID().is<uint64_t>());
    ASSERT_EQ(feature->getID().get<uint64_t>(), 1u);

    const std::unordered_map<std::string, Value>& properties = feature->getProperties();
    ASSERT_EQ(properties.size(), 3u);
    ASSERT_EQ(properties.at("disputed"), *feature->getValue("disputed"));

    ASSERT_EQ(feature->getValue("invalid"), std::nullopt);
}

TEST(VectorTileData, MLTParseResults) {
    struct SubCase {
        bool useFastPFOR;
        bool fastPFOREnabled;
    };
    for (const auto& testCase : std::vector{
             SubCase{.useFastPFOR = false, .fastPFOREnabled = false},
             SubCase{.useFastPFOR = false, .fastPFOREnabled = true},
             SubCase{.useFastPFOR = true, .fastPFOREnabled = true},
             SubCase{.useFastPFOR = true, .fastPFOREnabled = false},
         }) {
        const auto path = "test/fixtures/map/issue12432/0-0-0" +
                          std::string(testCase.useFastPFOR ? "-fastpfor.mlt" : ".mlt");
        VectorMLTTileData data(std::make_shared<std::string>(util::read_file(path)), testCase.fastPFOREnabled);

        std::vector<std::string> layerNames = data.layerNames();

        if (!testCase.fastPFOREnabled && testCase.useFastPFOR) {
            // If fast PFOR is not enabled, the fast PFOR tile should fail to parse
            ASSERT_EQ(layerNames.size(), 0u);
            continue;
        }

        // MLT layers are presented in the order they're encountered, not sorted alphabetically like MVT layers
        ASSERT_EQ(layerNames.size(), 2u);
        ASSERT_EQ(layerNames.at(0), "water");
        ASSERT_EQ(layerNames.at(1), "admin");

        ASSERT_FALSE(data.getLayer("invalid"));

        std::unique_ptr<GeometryTileLayer> layer = data.getLayer("admin");
        ASSERT_EQ(layer->getName(), "admin");
        ASSERT_EQ(layer->featureCount(), 17154u);

        std::unique_ptr<GeometryTileFeature> feature = layer->getFeature(0u);
        ASSERT_EQ(feature->getType(), mln::FeatureType::LineString);
        ASSERT_TRUE(feature->getID().is<uint64_t>());
        ASSERT_EQ(feature->getID().get<uint64_t>(), 1u);

        const std::unordered_map<std::string, Value>& properties = feature->getProperties();
        ASSERT_EQ(properties.size(), 3u);
        ASSERT_EQ(properties.at("disputed"), *feature->getValue("disputed"));

        ASSERT_EQ(feature->getValue("invalid"), std::nullopt);
    }
}
