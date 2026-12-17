// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the bundle's stage selection without a GPU, firmware or app shaders.
#import <Metal/Metal.h>
#include <cassert>

@interface TestFunction : NSObject
@property(nonatomic, copy) NSString *name;
@end
@implementation TestFunction
@end

struct RgfxStageReflection { unsigned mask; };
static bool RgfxPipelineOptionsReflect(MTLPipelineOption options) { return options != 0; }
static int RgfxVertexDescriptorBuffers(MTLVertexDescriptor *) { return 0; }
static void logOnce(NSString *, NSString *) {}

static bool RgfxStageReflectionOf(id<MTLFunction> function, NSString *kind, int,
                                  RgfxStageReflection &stage, NSString **why) {
    // Leave a partial answer even on failure. It must not reach the maker.
    stage.mask = [kind isEqualToString:@"vertexBuffer"] ? 1 : 2;
    if ([function.name isEqualToString:@"valid"]) return true;
    *why = @"unreadable";
    return false;
}

static id RgfxRenderPipelineReflectionMake(const RgfxStageReflection *vertex,
                                          const RgfxStageReflection *fragment,
                                          const RgfxStageReflection *, const RgfxStageReflection *,
                                          NSString **) {
    assert(vertex || fragment);
    return @((vertex ? vertex->mask : 0) | (fragment ? fragment->mask : 0));
}

#include "render-reflection.inc"

int main() {
    @autoreleasepool {
        TestFunction *good = [TestFunction new], *bad = [TestFunction new];
        good.name = @"valid";
        bad.name = @"unreadable";
        auto reflect = [](TestFunction *v, TestFunction *f, bool enabled = true) -> unsigned {
            NSNumber *result = RgfxRenderPipelineReflectionOf((id<MTLFunction>)v, nil, (id<MTLFunction>)f,
                enabled ? MTLPipelineOptionBufferTypeInfo : MTLPipelineOptionNone);
            return result.unsignedIntValue;
        };
        assert(reflect(good, good) == 3);
        assert(reflect(bad, good) == 2);
        assert(reflect(good, bad) == 1);
        assert(reflect(bad, bad) == 0);
        assert(reflect(good, nil) == 1);
        assert(reflect(bad, nil) == 0);
        assert(reflect(nil, good) == 0);
        assert(reflect(good, good, false) == 0);
    }
}
