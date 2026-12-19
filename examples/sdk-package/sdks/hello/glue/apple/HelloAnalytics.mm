
#import "slash/services/apple.h"

@interface HelloAnalytics : NSObject <SlashAnalyticsBackend>
@end

@implementation HelloAnalytics

- (NSString*)name {
    return @"hello_objc";
}

- (void)logEvent:(NSString*)name parameters:(NSDictionary<NSString*, id>*)parameters {
    NSLog(@"hello analytics event %@ %@", name, parameters);
}

@end
