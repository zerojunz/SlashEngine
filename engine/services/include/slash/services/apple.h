#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

@interface SlashServiceReports : NSObject
- (void)adLoaded:(NSString*)placement;
- (void)adFailed:(NSString*)placement error:(NSString*)error;
- (void)adShown:(NSString*)placement;
- (void)adRewarded:(NSString*)placement type:(nullable NSString*)type amount:(double)amount;
- (void)adClosed:(NSString*)placement;
- (void)products:(NSArray<NSDictionary<NSString*, id>*>*)products;
- (void)productsFailed:(NSString*)error;
- (void)purchase:(NSString*)product
     transaction:(nullable NSString*)transaction
           state:(NSString*)state
         receipt:(nullable NSString*)receipt
           error:(nullable NSString*)error;
- (void)restoreFinished:(nullable NSString*)error;
- (void)signedIn:(NSString*)playerID name:(NSString*)name;
- (void)signInFailed:(NSString*)error;
- (void)achievements:(NSArray<NSDictionary<NSString*, id>*>*)progress;
- (void)achievementFailed:(nullable NSString*)achievement error:(NSString*)error;
- (void)scoreSubmitted:(NSString*)leaderboard score:(int64_t)score;
- (void)scoreFailed:(NSString*)leaderboard error:(NSString*)error;
- (void)scores:(NSString*)leaderboard
       entries:(NSArray<NSDictionary<NSString*, id>*>*)entries
        player:(nullable NSDictionary<NSString*, id>*)player
         total:(int64_t)total;
- (void)scoresFailed:(NSString*)leaderboard error:(NSString*)error;
- (void)gamesUIClosed;
@end

@protocol SlashAdsBackend <NSObject>
- (NSString*)name;
- (void)startWithReports:(SlashServiceReports*)reports;
- (void)load:(NSString*)placement format:(NSString*)format unitID:(NSString*)unitID;
- (void)show:(NSString*)placement format:(NSString*)format unitID:(NSString*)unitID;
- (void)hide:(NSString*)placement format:(NSString*)format unitID:(NSString*)unitID;
@optional
- (void)showBanner:(NSString*)placement unitID:(NSString*)unitID position:(NSString*)position;
- (void)moveBanner:(NSString*)placement unitID:(NSString*)unitID position:(NSString*)position;
- (void)setConsentAnalytics:(NSString*)analytics personalizedAds:(NSString*)personalizedAds;
- (void)poll;
@end

@protocol SlashAnalyticsBackend <NSObject>
- (NSString*)name;
- (void)logEvent:(NSString*)name parameters:(NSDictionary<NSString*, id>*)parameters;
@optional
- (void)startWithReports:(SlashServiceReports*)reports;
- (void)setConsentAnalytics:(NSString*)analytics personalizedAds:(NSString*)personalizedAds;
- (void)setUserProperty:(NSString*)name value:(NSString*)value;
- (void)setUserID:(NSString*)userID;
- (void)flush;
- (void)poll;
@end

@protocol SlashPurchasesBackend <NSObject>
- (NSString*)name;
- (void)startWithReports:(SlashServiceReports*)reports;
- (void)fetchProducts:(NSArray<NSDictionary<NSString*, NSString*>*>*)catalog;
- (void)purchase:(NSString*)product type:(NSString*)type;
- (void)finish:(NSString*)product
           type:(NSString*)type
    transaction:(NSString*)transaction
        receipt:(NSString*)receipt;
- (void)restore;
@optional
- (void)setConsentAnalytics:(NSString*)analytics personalizedAds:(NSString*)personalizedAds;
- (void)poll;
@end

@protocol SlashGamesBackend <NSObject>
- (NSString*)name;
- (void)startWithReports:(SlashServiceReports*)reports;
- (void)signIn:(BOOL)interactive;
- (void)loadAchievements:(NSArray<NSDictionary<NSString*, id>*>*)achievements;
- (void)unlock:(NSString*)achievement achievementID:(NSString*)achievementID;
- (void)setSteps:(int)steps
               of:(int)total
      achievement:(NSString*)achievement
    achievementID:(NSString*)achievementID;
- (void)submitScore:(int64_t)score
        leaderboard:(NSString*)leaderboard
      leaderboardID:(NSString*)leaderboardID;
- (void)loadScores:(NSString*)leaderboard
     leaderboardID:(NSString*)leaderboardID
              time:(NSString*)time
        collection:(NSString*)collection
             count:(int)count;
- (void)showAchievements;
- (void)showLeaderboard:(nullable NSString*)leaderboard
          leaderboardID:(nullable NSString*)leaderboardID;
@optional
- (void)setConsentAnalytics:(NSString*)analytics personalizedAds:(NSString*)personalizedAds;
- (void)poll;
@end

NS_ASSUME_NONNULL_END
