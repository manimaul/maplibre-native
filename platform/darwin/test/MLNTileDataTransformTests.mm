#import <MapLibre.h>
#import <XCTest/XCTest.h>

#include <mln/storage/tile_data_transform.hpp>

#include <optional>
#include <string>

/// A transform that answers every blob with `result`, or raises when `raises` is set.
@interface MLNTestTileDataTransform : NSObject <MLNTileDataTransform>
@property (atomic) NSUInteger calls;
@property (atomic, nullable) NSData *lastBlob;
@property (atomic, nullable) NSData *result;
@property (atomic) BOOL raises;
@end

@implementation MLNTestTileDataTransform

- (nullable NSData *)transformTileData:(NSData *)blob {
  self.calls += 1;
  self.lastBlob = blob;
  if (self.raises) {
    [NSException raise:NSInternalInconsistencyException format:@"no key"];
  }
  return self.result;
}

@end

/// `-[MLNOfflineStorage setTileDataTransform:forPrefix:]`, observed through the core hook the
/// MBTiles file source calls for each stored tile blob.
@interface MLNTileDataTransformTests : XCTestCase
@end

@implementation MLNTileDataTransformTests

- (void)tearDown {
  [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:nil forPrefix:nil];
  [super tearDown];
}

- (NSData *)prefix {
  return [@"MXT1" dataUsingEncoding:NSUTF8StringEncoding];
}

- (void)testBlobWithThePrefixIsPassedToTheTransformAndReplaced {
  MLNTestTileDataTransform *transform = [[MLNTestTileDataTransform alloc] init];
  // Bytes that a conversion through text would not survive.
  const std::string replacement("\x1f\x8b\x00\xff\x80", 5);
  transform.result = [NSData dataWithBytes:replacement.data() length:replacement.size()];
  [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:transform forPrefix:[self prefix]];

  const std::string stored("MXT1\x00\xff\x7f\x80", 8);
  const auto result = mln::TileDataTransform::apply(stored);

  XCTAssertTrue(result.has_value());
  XCTAssertTrue(*result == replacement);
  XCTAssertEqual(transform.calls, 1UL);
  XCTAssertEqualObjects(transform.lastBlob, [NSData dataWithBytes:stored.data()
                                                           length:stored.size()]);
}

- (void)testBlobWithoutThePrefixIsLeftAlone {
  MLNTestTileDataTransform *transform = [[MLNTestTileDataTransform alloc] init];
  transform.result = [NSData data];
  [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:transform forPrefix:[self prefix]];

  const auto result = mln::TileDataTransform::apply("MXT2 blob");

  XCTAssertTrue(result.has_value());
  XCTAssertTrue(*result == "MXT2 blob");
  XCTAssertEqual(transform.calls, 0UL);
}

- (void)testNilPrefixMatchesEveryBlob {
  MLNTestTileDataTransform *transform = [[MLNTestTileDataTransform alloc] init];
  transform.result = [@"replaced" dataUsingEncoding:NSUTF8StringEncoding];
  [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:transform forPrefix:nil];

  const auto result = mln::TileDataTransform::apply("anything");

  XCTAssertTrue(result.has_value());
  XCTAssertTrue(*result == "replaced");
}

- (void)testTransformThatReturnsNilOrRaisesGivesNothing {
  MLNTestTileDataTransform *transform = [[MLNTestTileDataTransform alloc] init];
  [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:transform forPrefix:[self prefix]];

  XCTAssertFalse(mln::TileDataTransform::apply("MXT1 blob").has_value());

  transform.raises = YES;
  XCTAssertFalse(mln::TileDataTransform::apply("MXT1 blob").has_value());
  XCTAssertEqual(transform.calls, 2UL);
}

- (void)testTransformIsRetainedUntilRemoved {
  __weak MLNTestTileDataTransform *weakTransform;
  @autoreleasepool {
    MLNTestTileDataTransform *transform = [[MLNTestTileDataTransform alloc] init];
    transform.result = [@"replaced" dataUsingEncoding:NSUTF8StringEncoding];
    weakTransform = transform;
    [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:transform
                                                         forPrefix:[self prefix]];
  }

  XCTAssertNotNil(weakTransform);
  const auto replaced = mln::TileDataTransform::apply("MXT1 blob");
  XCTAssertTrue(replaced.has_value());
  XCTAssertTrue(*replaced == "replaced");

  @autoreleasepool {
    [[MLNOfflineStorage sharedOfflineStorage] setTileDataTransform:nil forPrefix:nil];
  }

  XCTAssertNil(weakTransform);
  const auto untouched = mln::TileDataTransform::apply("MXT1 blob");
  XCTAssertTrue(untouched.has_value());
  XCTAssertTrue(*untouched == "MXT1 blob");
}

@end
