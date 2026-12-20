package org.slashengine.billing;

public final class FinishRetries {
    static final int kOk = 0;

    static final int kServiceDisconnected = -1;
    static final int kServiceUnavailable = 2;
    static final int kError = 6;
    static final int kNetworkError = 12;

    public static final int kMaxFinishRetries = 3;

    private static final long[] kRetryDelaysMs = {1000L, 2000L, 4000L};

    public interface Scheduler {
        void postDelayed(Runnable work, long delayMs);
    }

    public interface Done {
        void onResult(int responseCode, String error);
    }

    public interface Attempt {
        void run(Done done);
    }

    public interface Failure {
        void onFailed(String error);
    }

    private FinishRetries() {}

    public static boolean isRetryable(int responseCode) {
        return responseCode == kServiceDisconnected
                || responseCode == kServiceUnavailable
                || responseCode == kError
                || responseCode == kNetworkError;
    }

    public static void run(Scheduler scheduler, Attempt attempt, Failure onFailure) {
        runAttempt(scheduler, attempt, onFailure, 0);
    }

    private static void runAttempt(
            Scheduler scheduler, Attempt attempt, Failure onFailure, int retriesDone) {
        attempt.run(
                (responseCode, error) -> {
                    if (responseCode == kOk) {
                        return;
                    }
                    if (isRetryable(responseCode) && retriesDone < kMaxFinishRetries) {
                        long delayMs = kRetryDelaysMs[retriesDone];
                        scheduler.postDelayed(
                                () -> runAttempt(scheduler, attempt, onFailure, retriesDone + 1),
                                delayMs);
                        return;
                    }
                    onFailure.onFailed(error);
                });
    }
}
