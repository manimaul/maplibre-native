package org.maplibre.android.testapp.storage

import android.database.sqlite.SQLiteDatabase
import android.graphics.RectF
import androidx.test.internal.runner.junit4.AndroidJUnit4ClassRunner
import androidx.test.rule.ActivityTestRule
import org.junit.After
import org.junit.Assert
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.maplibre.android.AppCenter
import org.maplibre.android.maps.MapLibreMap
import org.maplibre.android.maps.Style
import org.maplibre.android.storage.FileSource
import org.maplibre.android.testapp.activity.espresso.EspressoTestActivity
import java.io.File
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference

/**
 * [FileSource.setTileDataTransform] against a map that reads its one vector tile from an MBTiles
 * file written by the test. The stored tile is not a vector tile: the map draws the tile's polygon
 * only when the callback's replacement arrives intact.
 */
@RunWith(AndroidJUnit4ClassRunner::class)
class TileDataTransformTest : AppCenter() {

    @get:Rule
    val rule = ActivityTestRule(EspressoTestActivity::class.java)

    private lateinit var fileSource: FileSource
    private lateinit var mbtiles: File
    private val map = AtomicReference<MapLibreMap>()

    @Before
    fun setup() {
        fileSource = FileSource.getInstance(rule.activity)
        mbtiles = File(rule.activity.cacheDir, "tile_data_transform_test.mbtiles")
        mbtiles.delete()
        SQLiteDatabase.openOrCreateDatabase(mbtiles, null).use { db ->
            db.execSQL("CREATE TABLE metadata (name TEXT, value TEXT)")
            db.execSQL(
                "CREATE TABLE tiles (zoom_level INTEGER, tile_column INTEGER, tile_row INTEGER, tile_data BLOB)"
            )
            db.execSQL("INSERT INTO tiles VALUES (0, 0, 0, ?)", arrayOf<Any>(STORED_TILE))
        }
    }

    @After
    fun cleanup() {
        fileSource.setTileDataTransform(null, null)
        mbtiles.delete()
    }

    @Test
    fun aStoredTileWithThePrefixIsPassedToTheCallbackAndReplaced() {
        val seen = AtomicReference<ByteArray>()
        val calls = loadMap { blob ->
            seen.compareAndSet(null, blob)
            VECTOR_TILE
        }

        Assert.assertTrue("the replacement tile's polygon is drawn", awaitDrawn())
        Assert.assertTrue("the callback is called", calls.get() > 0)
        Assert.assertArrayEquals("the callback is given the blob as stored", STORED_TILE, seen.get())
    }

    @Test
    fun aTileTheCallbackDoesNotProvideIsMissing() {
        val calls = loadMap { null }

        Thread.sleep(SETTLE_MS)
        Assert.assertTrue("the callback is called", calls.get() > 0)
        Assert.assertEquals("nothing is drawn", 0, drawnFeatures())
    }

    @Test
    fun aCallbackThatThrowsIsReadAsMissing() {
        val calls = loadMap { throw IllegalStateException("no key") }

        Thread.sleep(SETTLE_MS)
        Assert.assertTrue("the callback is called", calls.get() > 0)
        Assert.assertEquals("nothing is drawn", 0, drawnFeatures())
    }

    @Test
    fun aStoredTileWithoutThePrefixIsLeftAlone() {
        val calls = loadMap(prefix = "MXT2".toByteArray()) { VECTOR_TILE }

        Thread.sleep(SETTLE_MS)
        Assert.assertEquals("the callback is not called", 0, calls.get())
        Assert.assertEquals("the stored tile is not a vector tile, so nothing is drawn", 0, drawnFeatures())
    }

    /**
     * Sets [transform] for [prefix], shows the test's MBTiles file as a vector source with one fill
     * layer, and waits for the style to load.
     *
     * @return how many times the transform has been called, which goes on counting.
     */
    private fun loadMap(prefix: ByteArray = PREFIX, transform: (ByteArray) -> ByteArray?): AtomicInteger {
        val calls = AtomicInteger()
        val styleLoaded = CountDownLatch(1)

        rule.runOnUiThread {
            fileSource.setTileDataTransform(
                prefix,
                FileSource.TileDataTransformCallback { blob ->
                    calls.incrementAndGet()
                    transform(blob)
                }
            )
            rule.activity.mapView.getMapAsync { loaded ->
                map.set(loaded)
                loaded.setStyle(Style.Builder().fromJson(styleJson())) { styleLoaded.countDown() }
            }
        }

        Assert.assertTrue("the style loads", styleLoaded.await(TIMEOUT_MS, TimeUnit.MILLISECONDS))
        return calls
    }

    /** How many features of the test layer the map has rendered anywhere in its view. */
    private fun drawnFeatures(): Int {
        var count = 0
        rule.runOnUiThread {
            val view = rule.activity.mapView
            count = map.get()
                .queryRenderedFeatures(RectF(0f, 0f, view.width.toFloat(), view.height.toFloat()), LAYER)
                .size
        }
        return count
    }

    private fun awaitDrawn(): Boolean {
        val deadline = System.currentTimeMillis() + TIMEOUT_MS
        while (System.currentTimeMillis() < deadline) {
            if (drawnFeatures() > 0) return true
            Thread.sleep(100)
        }
        return false
    }

    private fun styleJson() = """
        {
          "version": 8,
          "sources": {
            "tiles": {
              "type": "vector",
              "tiles": ["mbtiles://${mbtiles.absolutePath}?file={z}/{x}/{y}.pbf"],
              "minzoom": 0,
              "maxzoom": 0
            }
          },
          "layers": [
            {"id": "$LAYER", "type": "fill", "source": "tiles", "source-layer": "SEALED",
             "paint": {"fill-color": "#ff0000"}}
          ]
        }
    """.trimIndent()

    private companion object {
        const val TIMEOUT_MS = 30_000L
        const val SETTLE_MS = 3_000L
        const val LAYER = "sealed"

        val PREFIX = "MXT1".toByteArray()

        /** The prefix and bytes that a conversion through text would not survive. */
        val STORED_TILE = PREFIX + byteArrayOf(0, -1, 0x7f, -128, 10, 13, 0, -64, -128)

        /** A vector tile holding one layer, `SEALED`, with one polygon that covers the tile. */
        val VECTOR_TILE = hex("1a2178020a065345414c454412121803220e0900001a804000008040ff3f000f288020")

        fun hex(digits: String): ByteArray =
            ByteArray(digits.length / 2) { digits.substring(it * 2, it * 2 + 2).toInt(16).toByte() }
    }
}
