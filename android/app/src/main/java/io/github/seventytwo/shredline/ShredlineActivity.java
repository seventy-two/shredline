// Shredline's activity: SDL's, plus what the native side asks of Java
// (downloads, a content:// file's name) and files opened from other apps.
package io.github.seventytwo.shredline;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.database.Cursor;
import android.media.AudioAttributes;
import android.media.AudioFocusRequest;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.view.View;
import android.view.WindowInsets;

import org.libsdl.app.SDLActivity;

import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;

public class ShredlineActivity extends SDLActivity {
    private static ShredlineActivity self;
    // A file another app asked to open, until the native side takes it.
    private static String opened;

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "main"};
    }

    @Override
    protected void onCreate(Bundle state) {
        self = this;
        // SDL would pass on an opened file's path, which for a content://
        // file means nothing: it's kept for takeOpened instead.
        keepOpened(getIntent());
        setIntent(new Intent(Intent.ACTION_MAIN));
        super.onCreate(state);
        // Without this, typing on a hardware keyboard puts Android's focus
        // highlight, a grey wash, over the whole of the app's surface.
        if (mSurface != null) mSurface.setDefaultFocusHighlightEnabled(false);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        keepOpened(intent);
        super.onNewIntent(new Intent(Intent.ACTION_MAIN));
    }

    private static void keepOpened(Intent intent) {
        if (intent == null) return;
        String action = intent.getAction();
        Uri uri = null;
        if (Intent.ACTION_VIEW.equals(action)) uri = intent.getData();
        else if (Intent.ACTION_SEND.equals(action)) uri = intent.getParcelableExtra(Intent.EXTRA_STREAM);
        if (uri != null) {
            synchronized (ShredlineActivity.class) { opened = uri.toString(); }
            // (Not before the native side's loaded.)
            if (self != null && mSurface != null) {
                try { nativeWake(); } catch (UnsatisfiedLinkError e) { /* taken at start instead */ }
            }
        }
    }

    /** nativeWake wakes the native main loop, to take an opened file. */
    private static native void nativeWake();

    /** nativeFocusLost tells the native side another app took the sound (a call): it stops playing. */
    private static native void nativeFocusLost();

    /** toBack leaves the app (Back at its top), keeping it as it is. */
    public static void toBack() {
        self.runOnUiThread(() -> self.moveTaskToBack(true));
    }

    /** keyboardHeight is how much of the window the on-screen keyboard covers, in pixels. */
    public static int keyboardHeight() {
        if (Build.VERSION.SDK_INT < 30 || mSurface == null) return 0;
        WindowInsets in = mSurface.getRootWindowInsets();
        return in == null ? 0 : in.getInsets(WindowInsets.Type.ime()).bottom;
    }

    /**
     * cutout is how far in from one edge (0 left, 1 top, 2 right, 3 bottom)
     * the camera cutout reaches, in pixels: what the app keeps clear of. (Not
     * the system bars: they're hidden while it's full screen.)
     */
    public static int cutout(int side) {
        if (mSurface == null) return 0;
        WindowInsets in = mSurface.getRootWindowInsets();
        android.view.DisplayCutout c = in == null ? null : in.getDisplayCutout();
        if (c == null) return 0;
        switch (side) {
            case 0: return c.getSafeInsetLeft();
            case 1: return c.getSafeInsetTop();
            case 2: return c.getSafeInsetRight();
            default: return c.getSafeInsetBottom();
        }
    }

    /** fontScale is the system's text size, against the usual (1). */
    public static float fontScale() {
        return self.getResources().getConfiguration().fontScale;
    }

    /** memoryMB is the device's memory, in MB. */
    public static int memoryMB() {
        ActivityManager am = (ActivityManager) self.getSystemService(Context.ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        return (int) (mi.totalMem / (1024 * 1024));
    }

    private static AudioFocusRequest focus;

    /**
     * playing takes the sound while the song plays, as a music player does
     * (other players stop, a call stops it), and gives it back after.
     */
    public static void playing(boolean on) {
        AudioManager am = (AudioManager) self.getSystemService(Context.AUDIO_SERVICE);
        if (on && focus == null) {
            focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build())
                .setOnAudioFocusChangeListener(change -> {
                    if (change == AudioManager.AUDIOFOCUS_LOSS || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) nativeFocusLost();
                })
                .build();
            am.requestAudioFocus(focus);
        } else if (!on && focus != null) {
            am.abandonAudioFocusRequest(focus);
            focus = null;
        }
    }

    /** takeOpened is the file another app asked to open, once; null if none. */
    public static String takeOpened() {
        synchronized (ShredlineActivity.class) {
            String o = opened;
            opened = null;
            return o;
        }
    }

    /** displayName is a content:// file's name, as the app that has it gives it. */
    public static String displayName(String uri) {
        try (Cursor c = self.getContentResolver().query(Uri.parse(uri), new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception e) {
            // no name: the caller makes one up
        }
        String last = Uri.parse(uri).getLastPathSegment();
        return last != null ? last.substring(last.lastIndexOf('/') + 1) : "";
    }

    /** nativeProgress tells the native side how far download id has got (0 to 1). */
    private static native void nativeProgress(long id, double done);

    /**
     * fetch downloads url into the file at path, following redirects,
     * telling nativeProgress as it goes: the HTTP status, or 0 if it
     * couldn't connect. Runs on the caller's (native) thread.
     */
    public static int fetch(String url, String path, long id) {
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(20000);
            c.setReadTimeout(60000);
            c.setInstanceFollowRedirects(true);
            c.setRequestProperty("User-Agent", "Shredline (Android)");
            int status = c.getResponseCode();
            if (status != 200) return status;
            long total = c.getContentLengthLong(), got = 0;
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(path)) {
                byte[] buf = new byte[65536];
                long lastTold = 0;
                for (int n; (n = in.read(buf)) > 0; ) {
                    out.write(buf, 0, n);
                    got += n;
                    if (total > 0 && got - lastTold > 256 * 1024) {
                        lastTold = got;
                        nativeProgress(id, (double) got / total);
                    }
                }
            }
            return 200;
        } catch (Exception e) {
            return 0;
        } finally {
            if (c != null) c.disconnect();
        }
    }
}
