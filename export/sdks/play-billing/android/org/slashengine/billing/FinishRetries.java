package org.slashengine.billing;

/**
 * Retry policy for finishing Google Play Billing purchases (consume/acknowledge) with bounded
 * exponential backoff. Plain Java with no Android, Play Billing or org.json dependencies so it can
 * be tested directly on a JVM.
 */
public final class FinishRetries {
    /** Response code values from BillingClient.BillingResponseCode (Play Billing 8). */
    static final int kOk = 0;

    static final int kServiceDisconnected = -1;
    static final int kServiceUnavailable = 2;
    static final int kError = 6;
    static final int kNetworkError = 12;

    /** Maximum retries after the initial attempt (four attempts in total). */
    public static final int kMaxFinishRetries = 3;

    private static final long[] kRetryDelaysMs = {1000L, 2000L, 4000L};

    /** Schedules delayed retry work on the caller's thread. */
    public interface Scheduler {
        void postDelayed(Runnable work, long delayMs);
    }

    /** Receives the Billing response code and message for one attempt. */
    public interface Done {
        void onResult(int responseCode, String error);
    }

    /** Runs one consume or acknowledge attempt and reports its result to done. */
    public interface Attempt {
        void run(Done done);
    }

    /** Called when finish fails with a non-retryable code or after retries are exhausted. */
    public interface Failure {
        void onFailed(String error);
    }

    private FinishRetries() {}

    /** Whether Google Play Billing may succeed on retry for this response code. */
    public static boolean isRetryable(int responseCode) {
        return responseCode == kServiceDisconnected
                || responseCode == kServiceUnavailable
                || responseCode == kError
                || responseCode == kNetworkError;
    }

    /** Runs attempt and retries transient failures with 1s, 2s and 4s delays. */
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
