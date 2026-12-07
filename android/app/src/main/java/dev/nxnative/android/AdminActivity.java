package dev.nxnative.android;

import android.app.Activity;
import android.os.Bundle;
import android.text.InputType;
import android.view.KeyEvent;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

/**
 * Settings › Updates › Admin panel: the switches for the in-app updater (ForkUpdater in the test app, Updater in the release app) and for the opt-in upload of the
 * game's run logs to a GitHub repository (LogUpload): send automatically (off by default), only on Wi-Fi (on by default), the log repository, the GitHub token
 * (masked, kept in the app's private no-backup storage, cleared with Clear), Send last log now, and the last upload's result. In the launcher's process.
 */
public final class AdminActivity extends Activity {
    private TextView statusLine;
    private Ui.Setting repoRow, tokenRow;

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        FrameLayout frame = new FrameLayout(this);
        frame.setBackgroundColor(Ui.col(this, R.color.bn_bg));
        setContentView(frame);
        PadFocus.watch(getWindow());
        LinearLayout content = Ui.page(this, frame, 640);   // the same gutter, width and header as the launcher's pages
        content.addView(Ui.header(this, Ui.back(this, v -> finish()), "Admin panel", null));

        // ---- Updates ----
        Ui.add(content, Ui.section(this, "Updates"), 16);
        LinearLayout upd = Ui.add(content, Ui.listCard(this), 8);
        if (ForkUpdater.enabled()) {
            upd.addView(new Ui.Setting(this, "🛰️", "Check for updates automatically", null)
                    .toggle(this, ForkUpdater.autoCheck(this), (b, on) -> ForkUpdater.autoCheck(this, on))
                    .says("At Home's start, at most every 6 h: a newer build on " + ForkUpdater.repo(this) + " is offered, downloaded and installed in place",
                            "Only when you tap Check for updates now")
                    .view);
            upd.addView(new Ui.Setting(this, "🔁", "Check for updates now", v -> ForkUpdater.checkNow(this)).chevron(this)
                    .value("This build: " + BuildConfig.NX_COMMIT + " (" + BuildConfig.NX_BRANCH + ") · " + ForkUpdater.assetName()).view);
        } else {
            Ui.Setting auto = new Ui.Setting(this, "🛰️", "Check for updates automatically", null).toggle(this, true, null)
                    .value("The release app checks for a newer release at every start");
            auto.toggle.setEnabled(false);
            upd.addView(auto.view);
            upd.addView(new Ui.Setting(this, "🔁", "Check for updates now", v -> Updater.checkNow(this)).chevron(this)
                    .value("This version: " + Updater.version(this)).view);
        }

        // ---- Gameplay logs ----
        Ui.add(content, Ui.section(this, "Gameplay logs"), Ui.SECTION_GAP);
        LinearLayout logs = Ui.add(content, Ui.listCard(this), 8);
        logs.addView(new Ui.Setting(this, "📤", "Send gameplay logs automatically", null)
                .toggle(this, LogUpload.enabled(this), (b, on) -> LogUpload.enabled(this, on))
                .says("When a game ends, its log (gzipped) and a short summary go to the log repository, for debugging and performance work",
                        "Off: no log leaves the phone unless you tap Send last log now")
                .view);
        logs.addView(new Ui.Setting(this, "📶", "Only on Wi-Fi", null)
                .toggle(this, LogUpload.wifiOnly(this), (b, on) -> LogUpload.wifiOnly(this, on))
                .says("Automatic uploads wait for Wi-Fi (Send last log now uses any network)", "Automatic uploads use mobile data too")
                .view);
        repoRow = new Ui.Setting(this, "📦", "Log repository", v -> editRepo()).chevron(this);
        repoRow.value(LogUpload.repo(this));
        logs.addView(repoRow.view);
        tokenRow = new Ui.Setting(this, "🔑", "GitHub token", v -> editToken()).chevron(this);
        tokenRow.note("fine-grained token with Contents read/write on the log repository only");
        showToken();
        logs.addView(tokenRow.view);
        logs.addView(new Ui.Setting(this, "🧹", "Clear token", v -> clearToken()).value("Removes the stored token from this phone").view);

        LinearLayout box = Ui.add(content, Ui.card(this), Ui.GAP);
        Ui.add(box, Ui.button(this, "Send last log now", Ui.Kind.TONAL, v -> sendNow()), 0);
        Ui.add(box, Ui.small(this, "Last upload"), 12);
        statusLine = Ui.add(box, Ui.body(this, ""), 2);
        showStatus(LogUpload.status(this));
        Ui.add(content, Ui.small(this, "Logs go to logs/" + LogUpload.device() + "/ in the log repository. The token is stored only in this app's private storage, "
                + "is sent only to api.github.com and is never written to a log."), Ui.GAP);
    }

    @Override protected void onResume() {
        super.onResume();
        LogUpload.listen(this::showStatus);
        showStatus(LogUpload.status(this));
        Updater.resume(this);   // back from "Install unknown apps" with an update download waiting
    }

    @Override protected void onPause() {
        super.onPause();
        LogUpload.listen(null);
    }

    @Override public boolean onKeyDown(int keyCode, KeyEvent e) {
        if (PadFocus.isBack(keyCode)) { finish(); return true; }
        return super.onKeyDown(keyCode, e);
    }

    private void showStatus(String s) {
        if (statusLine != null) statusLine.setText(s == null || s.isEmpty() ? "Nothing sent yet" : hint(s));
    }

    /** A failure's line with what to do next */
    private static String hint(String s) {
        if (s.contains("HTTP 401")) return s + "\nFix: make a new token and set it under GitHub token.";
        if (s.contains("HTTP 404")) return s + "\nFix: check Log repository (owner/name) and that the token has access to it.";
        if (s.contains("HTTP 413")) return s + "\nThe log is too large to send; a shorter run's log goes.";
        return s;
    }

    private void showToken() {
        tokenRow.value(LogUpload.hasToken(this) ? "Set (••••••••, hidden)" : "Not set: automatic uploads need one");
    }

    private void editRepo() {
        EditText field = new EditText(this);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        field.setSingleLine(true);
        field.setText(LogUpload.repo(this));
        field.setHint(LogUpload.DEFAULT_REPO);
        new PadFocus.Builder(this).setTitle("Log repository (owner/name)").setView(field)
                .setPositiveButton(android.R.string.ok, (d, w) -> repoRow.value(LogUpload.repo(this, field.getText().toString())))
                .setNeutralButton("Default", (d, w) -> repoRow.value(LogUpload.repo(this, "")))
                .setNegativeButton("Cancel", null).show();
    }

    private void editToken() {
        EditText field = new EditText(this);
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_PASSWORD | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        field.setSingleLine(true);
        field.setHint(LogUpload.hasToken(this) ? "A token is set: paste a new one to replace it" : "github_pat_…");
        new PadFocus.Builder(this).setTitle("GitHub token").setMessage("fine-grained token with Contents read/write on the log repository only").setView(field)
                .setPositiveButton("Save", (d, w) -> {
                    String t = field.getText().toString();
                    if (t.trim().isEmpty()) return;
                    if (!LogUpload.token(this, t)) Toast.makeText(this, "Not saved: that does not look like a GitHub token", Toast.LENGTH_LONG).show();
                    showToken();
                })
                .setNeutralButton("Clear", (d, w) -> clearToken())
                .setNegativeButton("Cancel", null).show();
    }

    private void clearToken() {
        LogUpload.token(this, "");
        showToken();
        Toast.makeText(this, "Token cleared", Toast.LENGTH_SHORT).show();
    }

    private void sendNow() {
        if (!LogUpload.hasToken(this)) { showStatus("No GitHub token set: add one under GitHub token"); return; }
        showStatus("Sending the last log…");
        LogUpload.sendLastNow(this);
    }
}
