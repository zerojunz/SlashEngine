package org.slashengine.services;

import android.app.Activity;

public interface AnalyticsBackend {
    String name();

    default void start(Activity activity, Reports reports) {}

    default void setConsent(String analytics, String personalizedAds) {}

    void logEvent(String name, String paramsJson);

    default void setUserProperty(String name, String value) {}

    default void setUserId(String id) {}

    default void flush() {}
}
