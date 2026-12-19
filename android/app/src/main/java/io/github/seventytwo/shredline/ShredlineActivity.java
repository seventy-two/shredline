// Shredline's activity: SDL's, plus what the native side asks of Java
// (downloads, a content:// file's name) and files opened from other apps.
package io.github.seventytwo.shredline;

import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;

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
        if (uri != null) synchronized (ShredlineActivity.class) { opened = uri.toString(); }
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
