package org.slashengine.services;

public final class Reports {
    private final long handle;

    Reports(long handle) {
        this.handle = handle;
    }

    public void adLoaded(String placement) {
        report(handle, "ad_loaded", placement, null, 0.0);
    }

    public void adFailed(String placement, String error) {
        report(handle, "ad_failed", placement, error, 0.0);
    }

    public void adShown(String placement) {
        report(handle, "ad_shown", placement, null, 0.0);
    }

    public void adRewarded(String placement, String type, double amount) {
        report(handle, "ad_rewarded", placement, type, amount);
    }

    public void adRewarded(String placement) {
        report(handle, "ad_rewarded", placement, null, 0.0);
    }

    public void adClosed(String placement) {
        report(handle, "ad_closed", placement, null, 0.0);
    }

    public void products(String productsJson) {
        report(handle, "products", null, productsJson, 0.0);
    }

    public void productsFailed(String error) {
        report(handle, "products_failed", null, error, 0.0);
    }

    public void purchase(
            String product, String transaction, String state, String receipt, String error) {
        String json =
                "{\"product\":"
                        + quoted(product)
                        + ",\"transaction\":"
                        + quoted(transaction)
                        + ",\"state\":"
                        + quoted(state)
                        + ",\"receipt\":"
                        + quoted(receipt)
                        + ",\"error\":"
                        + quoted(error)
                        + "}";
        report(handle, "purchase", null, json, 0.0);
    }

    public void finishFailed(String product, String transaction, String error) {
        String json =
                "{\"transaction\":" + quoted(transaction) + ",\"error\":" + quoted(error) + "}";
        report(handle, "finish_failed", product, json, 0.0);
    }

    public void restoreFinished() {
        report(handle, "restore_finished", null, null, 0.0);
    }

    public void restoreFinished(String error) {
        report(handle, "restore_finished", null, error, 0.0);
    }

    public void signedIn(String player, String name) {
        report(handle, "signed_in", player, name, 0.0);
    }

    public void signInFailed(String error) {
        report(handle, "sign_in_failed", null, error, 0.0);
    }

    public void achievements(String progressJson) {
        report(handle, "achievements", null, progressJson, 0.0);
    }

    public void achievementFailed(String achievement, String error) {
        report(handle, "achievement_failed", achievement, error, 0.0);
    }

    public void scoreSubmitted(String leaderboard, long score) {
        report(handle, "score_submitted", leaderboard, Long.toString(score), 0.0);
    }

    public void scoreFailed(String leaderboard, String error) {
        report(handle, "score_failed", leaderboard, error, 0.0);
    }

    public void scores(String leaderboard, String scoresJson) {
        report(handle, "scores", leaderboard, scoresJson, 0.0);
    }

    public void scoresFailed(String leaderboard, String error) {
        report(handle, "scores_failed", leaderboard, error, 0.0);
    }

    public void gamesUiClosed() {
        report(handle, "games_ui_closed", null, null, 0.0);
    }

    private static String quoted(String text) {
        if (text == null) {
            return "\"\"";
        }
        StringBuilder out = new StringBuilder("\"");
        for (int i = 0; i < text.length(); ++i) {
            char c = text.charAt(i);
            if (c == '"' || c == '\\') {
                out.append('\\').append(c);
            } else if (c < 0x20) {
                out.append(String.format("\\u%04x", (int) c));
            } else {
                out.append(c);
            }
        }
        return out.append('"').toString();
    }

    private static native void report(
            long handle, String kind, String placement, String text, double amount);
}
