package org.slashengine.services;

import android.app.Activity;

public interface GamesBackend {
    String name();

    void start(Activity activity, Reports reports);

    default void setConsent(String analytics, String personalizedAds) {}

    void signIn(boolean interactive);

    void loadAchievements(String achievementsJson);

    void unlock(String achievement, String id);

    void setSteps(String achievement, String id, int steps, int total);

    void submitScore(String leaderboard, String id, long score);

    void loadScores(String leaderboard, String id, String time, String collection, int count);

    void showAchievements();

    void showLeaderboards(String leaderboard, String id);
}
