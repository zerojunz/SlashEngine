package com.example.hello;

import android.util.Log;
import org.slashengine.services.AnalyticsBackend;

public final class HelloAnalytics implements AnalyticsBackend {
    @Override
    public String name() {
        return "hello_java";
    }

    @Override
    public void logEvent(String name, String paramsJson) {
        Log.i("hello", "analytics event " + name + " " + paramsJson);
    }
}
