package org.slashengine.services;

import android.app.Activity;

public interface PurchasesBackend {
    String name();

    void start(Activity activity, Reports reports);

    default void setConsent(String analytics, String personalizedAds) {}

    void fetchProducts(String catalogJson);

    void purchase(String product, String type);

    void finish(String product, String type, String transaction, String receipt);

    void restore();
}
