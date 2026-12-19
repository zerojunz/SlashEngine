import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Queue;
import org.slashengine.billing.FinishRetries;

/**
 * Standalone Java 11 test harness for FinishRetries. Compiled and run directly with javac/java
 * (no Gradle, JUnit, Android or Play Billing dependencies).
 */
public final class PlayBillingFinishTest {
    private static final int OK = 0;
    private static final int SERVICE_DISCONNECTED = -1;
    private static final int SERVICE_UNAVAILABLE = 2;
    private static final int BILLING_UNAVAILABLE = 3;
    private static final int DEVELOPER_ERROR = 5;
    private static final int ERROR = 6;
    private static final int NETWORK_ERROR = 12;

    private static final class RecordingScheduler implements FinishRetries.Scheduler {
        final List<Long> delays = new ArrayList<>();
        final Queue<Runnable> pending = new ArrayDeque<>();

        @Override
        public void postDelayed(Runnable work, long delayMs) {
            delays.add(delayMs);
            pending.add(work);
        }

        void drain() {
            while (!pending.isEmpty()) {
                pending.remove().run();
            }
        }
    }

    private static void check(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static void checkEquals(Object actual, Object expected, String message) {
        if (actual == null ? expected != null : !actual.equals(expected)) {
            throw new AssertionError(message + ": expected " + expected + ", got " + actual);
        }
    }

    private static void testOkOnFirstTry() {
        RecordingScheduler scheduler = new RecordingScheduler();
        int[] attempts = {0};
        List<String> failures = new ArrayList<>();
        FinishRetries.run(
                scheduler,
                done -> {
                    ++attempts[0];
                    done.onResult(OK, "");
                },
                failures::add);
        scheduler.drain();
        checkEquals(attempts[0], 1, "ok first try attempts");
        checkEquals(scheduler.delays, List.of(), "ok first try delays");
        checkEquals(failures, List.of(), "ok first try failures");
    }

    private static void testConsumableRetriesThenOk() {
        RecordingScheduler scheduler = new RecordingScheduler();
        int[] codes = {SERVICE_UNAVAILABLE, SERVICE_UNAVAILABLE, OK};
        int[] attempts = {0};
        List<String> failures = new ArrayList<>();
        FinishRetries.run(
                scheduler,
                done -> {
                    int code = codes[attempts[0]++];
                    done.onResult(code, code == OK ? "" : "Google Play Billing answered " + code);
                },
                failures::add);
        scheduler.drain();
        checkEquals(attempts[0], 3, "consumable consumeAsync calls");
        checkEquals(
                scheduler.delays, Arrays.asList(1000L, 2000L), "consumable retry delays");
        checkEquals(failures.size(), 0, "consumable finishFailed calls");
    }

    private static void testNonConsumableExhaustsRetriesAndRestoresToken() {
        RecordingScheduler scheduler = new RecordingScheduler();
        Map<String, String> purchases = new HashMap<>();
        purchases.put("tok-1", "pro");
        String removed = purchases.remove("tok-1");
        int[] attempts = {0};
        List<String> failures = new ArrayList<>();
        FinishRetries.run(
                scheduler,
                done -> {
                    ++attempts[0];
                    done.onResult(NETWORK_ERROR, "Google Play Billing answered " + NETWORK_ERROR);
                },
                error -> {
                    if (removed != null) {
                        purchases.put("tok-1", removed);
                    }
                    failures.add(error);
                });
        scheduler.drain();
        checkEquals(attempts[0], FinishRetries.kMaxFinishRetries + 1, "non-consumable attempts");
        checkEquals(
                scheduler.delays,
                Arrays.asList(1000L, 2000L, 4000L),
                "non-consumable retry delays");
        checkEquals(failures.size(), 1, "non-consumable finishFailed calls");
        checkEquals(failures.get(0), "Google Play Billing answered 12", "non-consumable error");
        checkEquals(purchases.get("tok-1"), "pro", "non-consumable token restored");
    }

    private static void testSubscriptionDeveloperErrorFailsImmediately() {
        RecordingScheduler scheduler = new RecordingScheduler();
        int[] attempts = {0};
        List<String> failures = new ArrayList<>();
        FinishRetries.run(
                scheduler,
                done -> {
                    ++attempts[0];
                    done.onResult(
                            DEVELOPER_ERROR, "Google Play Billing answered " + DEVELOPER_ERROR);
                },
                failures::add);
        scheduler.drain();
        checkEquals(attempts[0], 1, "subscription acknowledgePurchase calls");
        checkEquals(scheduler.delays, List.of(), "subscription retry delays");
        checkEquals(failures.size(), 1, "subscription finishFailed calls");
        checkEquals(failures.get(0), "Google Play Billing answered 5", "subscription error");
    }

    private static void testWhenReadyFailureIsNotRetried() {
        RecordingScheduler scheduler = new RecordingScheduler();
        String lastError = "Billing service unavailable on device";
        int[] attempts = {0};
        List<String> failures = new ArrayList<>();
        FinishRetries.run(
                scheduler,
                done -> {
                    ++attempts[0];
                    done.onResult(BILLING_UNAVAILABLE, lastError);
                },
                failures::add);
        scheduler.drain();
        checkEquals(attempts[0], 1, "whenReady failure attempts");
        checkEquals(scheduler.delays, List.of(), "whenReady failure delays");
        checkEquals(failures.size(), 1, "whenReady finishFailed calls");
        checkEquals(failures.get(0), lastError, "whenReady lastError");
    }

    private static void testDisconnectedAndErrorAreRetryable() {
        RecordingScheduler scheduler = new RecordingScheduler();
        int[] codes = {SERVICE_DISCONNECTED, ERROR, OK};
        int[] attempts = {0};
        List<String> failures = new ArrayList<>();
        FinishRetries.run(
                scheduler,
                done -> {
                    int code = codes[attempts[0]++];
                    done.onResult(code, code == OK ? "" : "Google Play Billing answered " + code);
                },
                failures::add);
        scheduler.drain();
        checkEquals(attempts[0], 3, "disconnected/error attempts");
        checkEquals(
                scheduler.delays, Arrays.asList(1000L, 2000L), "disconnected/error delays");
        checkEquals(failures, List.of(), "disconnected/error failures");
    }

    public static void main(String[] args) {
        testOkOnFirstTry();
        testConsumableRetriesThenOk();
        testNonConsumableExhaustsRetriesAndRestoresToken();
        testSubscriptionDeveloperErrorFailsImmediately();
        testWhenReadyFailureIsNotRetried();
        testDisconnectedAndErrorAreRetryable();
        check(FinishRetries.isRetryable(SERVICE_DISCONNECTED), "SERVICE_DISCONNECTED retryable");
        check(FinishRetries.isRetryable(SERVICE_UNAVAILABLE), "SERVICE_UNAVAILABLE retryable");
        check(FinishRetries.isRetryable(ERROR), "ERROR retryable");
        check(FinishRetries.isRetryable(NETWORK_ERROR), "NETWORK_ERROR retryable");
        check(!FinishRetries.isRetryable(OK), "OK not retryable");
        check(!FinishRetries.isRetryable(BILLING_UNAVAILABLE), "BILLING_UNAVAILABLE not retryable");
        check(!FinishRetries.isRetryable(DEVELOPER_ERROR), "DEVELOPER_ERROR not retryable");
        System.out.println("PlayBillingFinishTest: OK");
    }
}
