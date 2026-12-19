package org.slashengine.services;

import android.app.Activity;

public interface AdsBackend {
    String name();

    void start(Activity activity, Reports reports);

    default void setConsent(String analytics, String personalizedAds) {}

    void load(String placement, String format, String unitId);

    void show(String placement, String format, String unitId);

    void hide(String placement, String format, String unitId);

    default void showBanner(String placement, String unitId, String position) {
        show(placement, "banner", unitId);
    }

    default void moveBanner(String placement, String unitId, String position) {
        hide(placement, "banner", unitId);
        showBanner(placement, unitId, position);
    }
}
